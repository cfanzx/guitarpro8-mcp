#!/usr/bin/env python3
"""
GP8 Transcription Multi-Layer Acoustic Probe (Optional GPU/CPU helper).

Requires optional MIR dependencies (see requirements-mir.txt). Uses CUDA when
available and falls back to CPU automatically.

Produces compact, structured three-layer evidence for LLM auditing without
losing continuous audio details to plain MIDI conversion:

  1. Candidate notes (Layer A): Basic Pitch polyphonic notes + pitch bends
  2. Continuous acoustic features (Layer B):
     - 10ms F0 trajectory via torchfcpe (for vocals, bass, guitar)
     - 16th-note grid RMS, onset strength, spectral centroid (PM/dead/harmonic),
       decay ratio (let-ring vs staccato), and Mid-Side ratio (bleed detection)
  3. Residual verification (Layer C, `compare` subcommand):
     - Per-bar CQT cosine similarity between GP8 exported WAV and reference stem,
       including active-bar summary statistics.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import tempfile
from pathlib import Path
from typing import Any

import librosa
import numpy as np
import soundfile as sf
import torch


def _load_slice(
    audio_path: Path, t_start: float, t_end: float, target_sr: int = 22050
) -> tuple[np.ndarray, np.ndarray, int]:
    """Load stereo (or mono duplicated) slice [t_start, t_end] and mono mix."""
    info = sf.info(str(audio_path))
    sr_orig = info.samplerate
    start_frame = max(0, int(round(t_start * sr_orig)))
    stop_frame = min(info.frames, int(round(t_end * sr_orig)))
    if stop_frame <= start_frame:
        raise ValueError(f"Empty slice [{t_start:.3f}, {t_end:.3f}] for {audio_path.name}")

    data, sr = sf.read(
        str(audio_path), start=start_frame, stop=stop_frame, dtype="float32", always_2d=True
    )
    if data.shape[1] >= 2:
        stereo = data[:, :2].T
    else:
        stereo = np.vstack([data[:, 0], data[:, 0]])

    mono = stereo.mean(axis=0)
    if sr != target_sr:
        mono = librosa.resample(mono, orig_sr=sr, target_sr=target_sr)
        l_rs = librosa.resample(stereo[0], orig_sr=sr, target_sr=target_sr)
        r_rs = librosa.resample(stereo[1], orig_sr=sr, target_sr=target_sr)
        stereo = np.vstack([l_rs, r_rs])
        sr = target_sr
    return mono, stereo, sr


def _extract_grid_features(
    mono: np.ndarray,
    stereo: np.ndarray,
    sr: int,
    bar_from: int,
    bar_to: int,
    bar_dur: float,
) -> list[dict[str, Any]]:
    """Compute per-bar, per-16th-slot physical acoustic features."""
    slot_dur = bar_dur / 16.0
    mid = 0.5 * (stereo[0] + stereo[1])
    side = 0.5 * (stereo[0] - stereo[1])

    hop = 256
    onset_env = librosa.onset.onset_strength(y=mono, sr=sr, hop_length=hop)
    centroid = librosa.feature.spectral_centroid(y=mono, sr=sr, hop_length=hop)[0]

    bars_out: list[dict[str, Any]] = []
    for idx, bar_num in enumerate(range(bar_from, bar_to + 1)):
        b_t0 = idx * bar_dur
        slots = []
        bar_rms_vals = []
        for s in range(16):
            st0 = b_t0 + s * slot_dur
            st1 = st0 + slot_dur
            i0 = int(round(st0 * sr))
            i1 = min(len(mono), int(round(st1 * sr)))
            if i1 <= i0:
                continue
            seg = mono[i0:i1]
            rms = float(np.sqrt(np.mean(seg * seg) + 1e-12))
            db = round(20.0 * math.log10(rms + 1e-12), 1)
            bar_rms_vals.append(rms)

            m_rms = float(np.sqrt(np.mean(mid[i0:i1] ** 2) + 1e-12))
            s_rms = float(np.sqrt(np.mean(side[i0:i1] ** 2) + 1e-12))
            ms_db = round(20.0 * math.log10((m_rms + 1e-9) / (s_rms + 1e-9)), 1)

            half = (i1 - i0) // 2
            if half > 8:
                e1 = float(np.mean(seg[:half] ** 2) + 1e-12)
                e2 = float(np.mean(seg[half:] ** 2) + 1e-12)
                decay = round(e2 / e1, 2)
            else:
                decay = 0.0

            f0 = int(round(st0 * sr / hop))
            f1 = max(f0 + 1, min(len(onset_env), int(round(st1 * sr / hop))))
            ons = round(float(np.max(onset_env[f0:f1])) if f1 > f0 else 0.0, 2)
            cent = round(float(np.mean(centroid[f0:f1])) if f1 > f0 else 0.0, 0)

            if db > -50.0 or ons > 1.5:
                slots.append({
                    "s": s,
                    "db": db,
                    "ons": ons,
                    "cent": int(cent),
                    "decay": decay,
                    "ms_db": ms_db,
                })
        bars_out.append({
            "bar": bar_num,
            "rms_db": round(20.0 * math.log10(float(np.mean(bar_rms_vals)) + 1e-12), 1) if bar_rms_vals else -99.0,
            "active_slots": slots,
        })
    return bars_out


def _extract_fcpe_f0(
    mono: np.ndarray, sr: int, bar_from: int, bar_dur: float, device: str
) -> list[dict[str, Any]]:
    """Extract 10ms F0 pitch contours and summarize continuous pitch/bend per active segment."""
    import torchfcpe

    audio_16k = librosa.resample(mono, orig_sr=sr, target_sr=16000) if sr != 16000 else mono
    audio_t = torch.from_numpy(audio_16k).float().unsqueeze(0).unsqueeze(-1).to(device)
    model = torchfcpe.spawn_bundled_infer_model(device=device)
    with torch.no_grad():
        f0 = model.infer(
            audio_t,
            sr=16000,
            decoder_mode="local_argmax",
            threshold=0.006,
            f0_min=35,
            f0_max=1600,
            interp_uv=False,
        )
    f0_np = f0.squeeze().detach().cpu().numpy()
    hop_sec = 0.01

    events: list[dict[str, Any]] = []
    n = len(f0_np)
    i = 0
    while i < n:
        if f0_np[i] <= 0:
            i += 1
            continue
        j = i
        while j < n and f0_np[j] > 0:
            j += 1
        if j - i >= 3:
            hz_seg = f0_np[i:j]
            midi_seg = 69.0 + 12.0 * np.log2(hz_seg / 440.0)
            t0 = i * hop_sec
            t1 = j * hop_sec
            bar_pos = bar_from + t0 / bar_dur
            med_midi = float(np.median(midi_seg))
            bend_span = float(np.max(midi_seg) - np.min(midi_seg))
            delta_end = float(midi_seg[-1] - midi_seg[0])
            events.append({
                "bar": int(bar_pos),
                "slot": round((bar_pos - int(bar_pos)) * 16.0, 2),
                "dur_slots": round((t1 - t0) / (bar_dur / 16.0), 2),
                "midi_med": round(med_midi, 2),
                "midi_min": round(float(np.min(midi_seg)), 2),
                "midi_max": round(float(np.max(midi_seg)), 2),
                "bend_span": round(bend_span, 2),
                "slide_delta": round(delta_end, 2),
            })
        i = j
    return events


def _extract_basic_pitch(
    mono: np.ndarray, sr: int, bar_from: int, bar_dur: float
) -> list[dict[str, Any]]:
    """Run Spotify Basic Pitch (ONNX) on slice and map note events to bar/slot grid."""
    from basic_pitch import ICASSP_2022_MODEL_PATH
    from basic_pitch.inference import predict

    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
        tmp_wav = Path(tf.name)
    try:
        sf.write(str(tmp_wav), mono, sr)
        _, _, note_events = predict(
            str(tmp_wav),
            model_or_model_path=ICASSP_2022_MODEL_PATH,
            onset_threshold=0.5,
            frame_threshold=0.3,
            minimum_note_length=40.0,
        )
    finally:
        tmp_wav.unlink(missing_ok=True)

    slot_dur = bar_dur / 16.0
    out: list[dict[str, Any]] = []
    for start_t, end_t, pitch_midi, amp, pitch_bends in note_events:
        bar_pos = bar_from + start_t / bar_dur
        bends = [int(b) for b in pitch_bends] if pitch_bends is not None else []
        bend_max = max((abs(b) for b in bends), default=0)
        out.append({
            "bar": int(bar_pos),
            "slot": round((bar_pos - int(bar_pos)) * 16.0, 2),
            "dur_slots": round((end_t - start_t) / slot_dur, 2),
            "midi": int(pitch_midi),
            "conf": round(float(amp), 3),
            "bend_peak": bend_max,
        })
    out.sort(key=lambda x: (x["bar"], x["slot"], x["midi"]))
    return out


def cmd_probe(args: argparse.Namespace) -> int:
    audio_path = Path(args.audio)
    if not audio_path.exists():
        print(f"ERROR: audio not found: {audio_path}", file=sys.stderr)
        return 2

    bar_dur = (60.0 / args.bpm) * args.beats_per_bar
    t_start = args.offset + (args.bar_from - 1) * bar_dur
    t_end = args.offset + args.bar_to * bar_dur
    device = "cuda" if torch.cuda.is_available() else "cpu"

    mono, stereo, sr = _load_slice(audio_path, t_start, t_end, target_sr=22050)
    result: dict[str, Any] = {
        "schema": "gp8-mir-probe-1.0",
        "audio": audio_path.name,
        "role": args.role,
        "bpm": args.bpm,
        "offset_sec": args.offset,
        "bar_range": [args.bar_from, args.bar_to],
        "slice_sec": [round(t_start, 3), round(t_end, 3)],
        "device": device,
        "grid_features": _extract_grid_features(mono, stereo, sr, args.bar_from, args.bar_to, bar_dur),
    }

    if not args.no_basic_pitch:
        result["basic_pitch_notes"] = _extract_basic_pitch(mono, sr, args.bar_from, bar_dur)
    if args.f0:
        result["fcpe_f0_contours"] = _extract_fcpe_f0(mono, sr, args.bar_from, bar_dur, device)

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")

    bp_n = len(result.get("basic_pitch_notes", []))
    f0_n = len(result.get("fcpe_f0_contours", []))
    print(
        f"OK | role={args.role} | bars={args.bar_from}-{args.bar_to} | device={device} "
        f"| bp_notes={bp_n} | f0_contours={f0_n} | out={out_path}"
    )
    return 0


def cmd_compare(args: argparse.Namespace) -> int:
    """Layer C: Compare GP8 exported WAV against reference stem per bar via CQT cosine similarity."""
    ref_path = Path(args.ref)
    gp_path = Path(args.gp_wav)
    bar_dur = (60.0 / args.bpm) * args.beats_per_bar
    t_start = args.offset + (args.bar_from - 1) * bar_dur
    t_end = args.offset + args.bar_to * bar_dur

    ref_mono, _, sr = _load_slice(ref_path, t_start, t_end, target_sr=22050)
    gp_t0 = args.gp_offset + (args.bar_from - 1) * bar_dur if args.gp_full_song else 0.0
    gp_t1 = gp_t0 + (t_end - t_start)
    gp_mono, _, _ = _load_slice(gp_path, gp_t0, gp_t1, target_sr=22050)

    n = min(len(ref_mono), len(gp_mono))
    ref_mono, gp_mono = ref_mono[:n], gp_mono[:n]

    bars = []
    flagged = []
    active_sims = []
    for idx, bar_num in enumerate(range(args.bar_from, args.bar_to + 1)):
        i0 = int(round(idx * bar_dur * sr))
        i1 = min(n, int(round((idx + 1) * bar_dur * sr)))
        if i1 - i0 < 2048:
            continue
        r_seg = ref_mono[i0:i1]
        g_seg = gp_mono[i0:i1]
        g_rms = float(np.sqrt(np.mean(g_seg * g_seg) + 1e-12))
        active = g_rms > 1e-4
        c1 = np.abs(librosa.cqt(r_seg, sr=sr, n_bins=72, bins_per_octave=12))
        c2 = np.abs(librosa.cqt(g_seg, sr=sr, n_bins=72, bins_per_octave=12))
        m = min(c1.shape[1], c2.shape[1])
        v1, v2 = c1[:, :m].flatten(), c2[:, :m].flatten()
        sim = float(np.dot(v1, v2) / (np.linalg.norm(v1) * np.linalg.norm(v2) + 1e-9))
        entry = {"bar": bar_num, "cqt_sim": round(sim, 4), "active": active}
        bars.append(entry)
        if active:
            active_sims.append(sim)
            if sim < args.threshold:
                flagged.append(entry)

    active_mean = round(float(np.mean(active_sims)), 4) if active_sims else 0.0
    active_p10 = round(float(np.percentile(active_sims, 10)), 4) if active_sims else 0.0

    out = {
        "schema": "gp8-wav-residual-1.1",
        "ref": ref_path.name,
        "gp_wav": gp_path.name,
        "bar_range": [args.bar_from, args.bar_to],
        "threshold": args.threshold,
        "active_bars": len(active_sims),
        "active_mean_cqt": active_mean,
        "active_p10_cqt": active_p10,
        "flagged_bars": flagged,
        "all_bars": bars,
    }
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(out, ensure_ascii=False, indent=2), encoding="utf-8")
    print(
        f"OK | compared={len(bars)} bars (active={len(active_sims)}, mean={active_mean}, p10={active_p10}) "
        f"| flagged(<{args.threshold})={len(flagged)} | out={out_path}"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="GP8 MIR three-layer acoustic probe.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p1 = sub.add_parser("probe", help="Extract Basic Pitch notes + FCPE F0 + grid acoustic features")
    p1.add_argument("--audio", required=True)
    p1.add_argument("--role", default="generic", help="vox|bass|drums|guitar|piano|other")
    p1.add_argument("--bpm", type=float, required=True)
    p1.add_argument("--beats-per-bar", type=float, default=4.0)
    p1.add_argument("--offset", type=float, default=0.0, help="Bar 1 beat 0 offset in seconds")
    p1.add_argument("--bar-from", type=int, required=True)
    p1.add_argument("--bar-to", type=int, required=True)
    p1.add_argument("--f0", action="store_true", help="Enable torchfcpe 10ms F0 contour extraction")
    p1.add_argument("--no-basic-pitch", action="store_true", help="Skip Basic Pitch (e.g. for drums)")
    p1.add_argument("--out", required=True)
    p1.set_defaults(func=cmd_probe)

    p2 = sub.add_parser("compare", help="Per-bar CQT residual comparison between GP8 WAV and ref stem")
    p2.add_argument("--ref", required=True)
    p2.add_argument("--gp-wav", required=True)
    p2.add_argument("--bpm", type=float, required=True)
    p2.add_argument("--beats-per-bar", type=float, default=4.0)
    p2.add_argument("--offset", type=float, default=0.0)
    p2.add_argument("--gp-offset", type=float, default=0.0)
    p2.add_argument("--gp-full-song", action="store_true", help="Set if gp-wav starts at Bar 1 instead of bar-from")
    p2.add_argument("--bar-from", type=int, required=True)
    p2.add_argument("--bar-to", type=int, required=True)
    p2.add_argument("--threshold", type=float, default=0.72)
    p2.add_argument("--out", required=True)
    p2.set_defaults(func=cmd_compare)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
