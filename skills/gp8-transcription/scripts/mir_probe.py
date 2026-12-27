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
from collections import OrderedDict
import hashlib
import json
import math
import sys
import tempfile
from pathlib import Path
from typing import Any

import librosa
import numpy as np
import soundfile as sf


def _load_slice(
    audio_path: Path,
    t_start: float,
    t_end: float,
    target_sr: int = 22050,
    *,
    allow_empty: bool = False,
) -> tuple[np.ndarray, np.ndarray, int]:
    """Load stereo (or mono duplicated) slice [t_start, t_end] and mono mix."""
    info = sf.info(str(audio_path))
    sr_orig = info.samplerate
    start_frame = max(0, int(round(t_start * sr_orig)))
    stop_frame = min(info.frames, int(round(t_end * sr_orig)))
    if stop_frame <= start_frame:
        if allow_empty:
            empty_mono = np.zeros(0, dtype=np.float32)
            empty_stereo = np.zeros((2, 0), dtype=np.float32)
            return empty_mono, empty_stereo, target_sr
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


def _dump_json(obj: Any, pretty: bool = False) -> str:
    if pretty:
        return json.dumps(obj, ensure_ascii=False, indent=2)
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def _extract_fcpe_f0(
    mono: np.ndarray,
    sr: int,
    bar_from: int,
    bar_dur: float,
    device: str,
    fcpe_model: Any = None,
) -> list[dict[str, Any]]:
    """Extract 10ms F0 pitch contours and summarize continuous pitch/bend per active segment."""
    import torch

    audio_16k = librosa.resample(mono, orig_sr=sr, target_sr=16000) if sr != 16000 else mono
    audio_t = torch.from_numpy(audio_16k).float().unsqueeze(0).unsqueeze(-1).to(device)
    model = fcpe_model
    if model is None:
        import torchfcpe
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
    mono: np.ndarray,
    sr: int,
    bar_from: int,
    bar_dur: float,
    bp_model: Any = None,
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
            model_or_model_path=bp_model if bp_model is not None else ICASSP_2022_MODEL_PATH,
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


def probe_one(
    audio_path: Path,
    *,
    role: str,
    bpm: float,
    bar_from: int,
    bar_to: int,
    beats_per_bar: float = 4.0,
    offset: float = 0.0,
    use_f0: bool = False,
    no_basic_pitch: bool = False,
    device: str | None = None,
    bp_model: Any = None,
    fcpe_model: Any = None,
) -> dict[str, Any]:
    bar_dur = (60.0 / bpm) * beats_per_bar
    t_start = offset + (bar_from - 1) * bar_dur
    t_end = offset + bar_to * bar_dur
    dev = device or "cpu"
    if device is None and use_f0:
        import torch
        dev = "cuda" if torch.cuda.is_available() else "cpu"

    mono, stereo, sr = _load_slice(audio_path, t_start, t_end, target_sr=22050)
    result: dict[str, Any] = {
        "schema": "gp8-mir-probe-1.0",
        "audio": audio_path.name,
        "role": role,
        "bpm": bpm,
        "offset_sec": offset,
        "bar_range": [bar_from, bar_to],
        "slice_sec": [round(t_start, 3), round(t_end, 3)],
        "device": dev,
        "grid_features": _extract_grid_features(mono, stereo, sr, bar_from, bar_to, bar_dur),
    }
    if not no_basic_pitch:
        result["basic_pitch_notes"] = _extract_basic_pitch(mono, sr, bar_from, bar_dur, bp_model=bp_model)
    if use_f0:
        result["fcpe_f0_contours"] = _extract_fcpe_f0(mono, sr, bar_from, bar_dur, dev, fcpe_model=fcpe_model)
    return result


def cmd_probe(args: argparse.Namespace) -> int:
    audio_path = Path(args.audio)
    if not audio_path.exists():
        print(f"ERROR: audio not found: {audio_path}", file=sys.stderr)
        return 2

    result = probe_one(
        audio_path,
        role=args.role,
        bpm=args.bpm,
        bar_from=args.bar_from,
        bar_to=args.bar_to,
        beats_per_bar=args.beats_per_bar,
        offset=args.offset,
        use_f0=args.f0,
        no_basic_pitch=args.no_basic_pitch,
    )

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(_dump_json(result, pretty=getattr(args, "pretty", False)), encoding="utf-8")

    bp_n = len(result.get("basic_pitch_notes", []))
    f0_n = len(result.get("fcpe_f0_contours", []))
    print(
        f"OK | role={args.role} | bars={args.bar_from}-{args.bar_to} | device={result['device']} "
        f"| bp_notes={bp_n} | f0_contours={f0_n} | out={out_path}"
    )
    return 0


def cmd_probe_batch(args: argparse.Namespace) -> int:
    """Run multiple probe jobs in one Python process, loading Basic Pitch and FCPE models once."""
    spec = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    jobs = spec if isinstance(spec, list) else spec.get("jobs", [])
    need_bp = any(not bool(j.get("no_basic_pitch", False)) for j in jobs)
    need_f0 = any(bool(j.get("f0", False)) for j in jobs)

    bp_model = None
    if need_bp:
        from basic_pitch import ICASSP_2022_MODEL_PATH
        from basic_pitch.inference import Model
        bp_model = Model(ICASSP_2022_MODEL_PATH)

    device = "cpu"
    fcpe_model = None
    if need_f0:
        import torch
        import torchfcpe
        device = "cuda" if torch.cuda.is_available() else "cpu"
        fcpe_model = torchfcpe.spawn_bundled_infer_model(device=device)

    pretty = bool(getattr(args, "pretty", False))
    results: list[dict[str, Any]] = []
    for idx, job in enumerate(jobs):
        ap = Path(job["audio"])
        if not ap.exists():
            print(f"ERROR: audio not found for job {idx}: {ap}", file=sys.stderr)
            return 2
        res = probe_one(
            ap,
            role=str(job.get("role", "generic")),
            bpm=float(job["bpm"]),
            bar_from=int(job["bar_from"]),
            bar_to=int(job["bar_to"]),
            beats_per_bar=float(job.get("beats_per_bar", 4.0)),
            offset=float(job.get("offset", 0.0)),
            use_f0=bool(job.get("f0", False)),
            no_basic_pitch=bool(job.get("no_basic_pitch", False)),
            device=device,
            bp_model=bp_model,
            fcpe_model=fcpe_model,
        )
        out_str = job.get("out")
        if out_str:
            op = Path(out_str)
            op.parent.mkdir(parents=True, exist_ok=True)
            op.write_text(_dump_json(res, pretty=pretty), encoding="utf-8")
        results.append({
            "id": job.get("id", f"probe_{idx + 1}"),
            "audio": ap.name,
            "role": res["role"],
            "bar_range": res["bar_range"],
            "bp_notes": len(res.get("basic_pitch_notes", [])),
            "f0_contours": len(res.get("fcpe_f0_contours", [])),
            "out": out_str or "",
        })

    summary = {
        "schema": "gp8-mir-probe-batch-1.0",
        "device": device,
        "jobs": len(results),
        "models_reused": {"basic_pitch": bp_model is not None, "fcpe": fcpe_model is not None},
        "results": results,
    }
    if args.out:
        op = Path(args.out)
        op.parent.mkdir(parents=True, exist_ok=True)
        op.write_text(_dump_json(summary, pretty=pretty), encoding="utf-8")
    print(f"OK | probe_batch_jobs={len(results)} | device={device}")
    return 0


class _BoundedCqtCache:
    """Bounded LRU cache for per-bar CQT magnitudes keyed by PCM digest."""

    def __init__(self, max_bytes: int = 128 * 1024 * 1024) -> None:
        self.max_bytes = max(0, int(max_bytes))
        self._store: OrderedDict[tuple[bytes, int], np.ndarray] = OrderedDict()
        self._bytes = 0
        self.hits = 0
        self.misses = 0

    def get_cqt(self, seg: np.ndarray, sr: int) -> np.ndarray:
        if self.max_bytes <= 0:
            self.misses += 1
            return np.abs(librosa.cqt(seg, sr=sr, n_bins=72, bins_per_octave=12))
        seg_c = np.ascontiguousarray(seg, dtype=np.float32)
        key = (hashlib.blake2b(seg_c.tobytes(), digest_size=16).digest(), sr)
        hit = self._store.get(key)
        if hit is not None:
            self._store.move_to_end(key)
            self.hits += 1
            return hit
        self.misses += 1
        arr = np.abs(librosa.cqt(seg_c, sr=sr, n_bins=72, bins_per_octave=12))
        nbytes = int(arr.nbytes)
        if nbytes <= self.max_bytes:
            while self._bytes + nbytes > self.max_bytes and self._store:
                _, evicted = self._store.popitem(last=False)
                self._bytes -= int(evicted.nbytes)
            self._store[key] = arr
            self._bytes += nbytes
        return arr


def compare_pair(
    ref_path: Path,
    gp_path: Path,
    *,
    bpm: float,
    bar_from: int,
    bar_to: int,
    beats_per_bar: float = 4.0,
    offset: float = 0.0,
    gp_offset: float = 0.0,
    gp_full_song: bool = False,
    threshold: float = 0.72,
    active_rms: float = 1e-4,
    min_bar_coverage: float = 0.5,
    cqt_cache: _BoundedCqtCache | None = None,
) -> dict[str, Any]:
    """Compare GP8 WAV vs reference stem per bar with missing/extra/truncation detection."""
    bar_dur = (60.0 / bpm) * beats_per_bar
    t_start = offset + (bar_from - 1) * bar_dur
    t_end = offset + bar_to * bar_dur
    target_sr = 22050

    ref_mono, _, sr = _load_slice(ref_path, t_start, t_end, target_sr=target_sr, allow_empty=True)
    gp_t0 = gp_offset + (bar_from - 1) * bar_dur if gp_full_song else 0.0
    gp_t1 = gp_t0 + (t_end - t_start)
    gp_mono, _, _ = _load_slice(gp_path, gp_t0, gp_t1, target_sr=target_sr, allow_empty=True)

    expected_samples = max(1, int(round((bar_to - bar_from + 1) * bar_dur * sr)))
    ref_coverage = round(min(1.0, len(ref_mono) / expected_samples), 4)
    gp_coverage = round(min(1.0, len(gp_mono) / expected_samples), 4)

    bars: list[dict[str, Any]] = []
    flagged: list[dict[str, Any]] = []
    missing_bars: list[int] = []
    extra_bars: list[int] = []
    truncated_bars: list[int] = []
    active_sims: list[float] = []
    ref_active_count = 0
    gp_active_count = 0

    for idx, bar_num in enumerate(range(bar_from, bar_to + 1)):
        i0 = int(round(idx * bar_dur * sr))
        i1 = int(round((idx + 1) * bar_dur * sr))
        bar_len = max(1, i1 - i0)
        min_required = max(2048, int(round(bar_len * min_bar_coverage)))

        r_seg = ref_mono[i0:min(len(ref_mono), i1)] if i0 < len(ref_mono) else np.zeros(0, dtype=np.float32)
        g_seg = gp_mono[i0:min(len(gp_mono), i1)] if i0 < len(gp_mono) else np.zeros(0, dtype=np.float32)

        r_cov = round(min(1.0, len(r_seg) / bar_len), 4)
        g_cov = round(min(1.0, len(g_seg) / bar_len), 4)
        r_rms = float(np.sqrt(np.mean(r_seg * r_seg) + 1e-12)) if len(r_seg) > 0 else 0.0
        g_rms = float(np.sqrt(np.mean(g_seg * g_seg) + 1e-12)) if len(g_seg) > 0 else 0.0
        ref_active = len(r_seg) >= 2048 and r_rms > active_rms
        gp_active = len(g_seg) >= 2048 and g_rms > active_rms

        if ref_active:
            ref_active_count += 1
        if gp_active:
            gp_active_count += 1

        if len(g_seg) < min_required:
            status = "truncated_in_gp"
            sim = 0.0
            active = True
            truncated_bars.append(bar_num)
        elif len(r_seg) < min_required:
            status = "truncated_in_ref"
            sim = 0.0
            active = True
            truncated_bars.append(bar_num)
        elif not ref_active and not gp_active:
            status = "both_silent"
            sim = 1.0
            active = False
        elif ref_active and not gp_active:
            status = "missing_in_gp"
            sim = 0.0
            active = True
            missing_bars.append(bar_num)
        elif not ref_active and gp_active:
            status = "extra_in_gp"
            sim = 0.0
            active = True
            extra_bars.append(bar_num)
        else:
            m_len = min(len(r_seg), len(g_seg))
            r_cmp = r_seg[:m_len]
            g_cmp = g_seg[:m_len]
            if cqt_cache is not None:
                c1 = cqt_cache.get_cqt(r_cmp, sr)
                c2 = cqt_cache.get_cqt(g_cmp, sr)
            else:
                c1 = np.abs(librosa.cqt(r_cmp, sr=sr, n_bins=72, bins_per_octave=12))
                c2 = np.abs(librosa.cqt(g_cmp, sr=sr, n_bins=72, bins_per_octave=12))
            m = min(c1.shape[1], c2.shape[1])
            v1, v2 = c1[:, :m].flatten(), c2[:, :m].flatten()
            sim = float(np.dot(v1, v2) / (np.linalg.norm(v1) * np.linalg.norm(v2) + 1e-9))
            active = True
            status = "low_cqt" if sim < threshold else "ok"

        entry = {
            "bar": bar_num,
            "cqt_sim": round(sim, 4),
            "active": active,
            "status": status,
            "ref_rms": round(r_rms, 6),
            "gp_rms": round(g_rms, 6),
            "ref_cov": r_cov,
            "gp_cov": g_cov,
        }
        bars.append(entry)
        if active:
            active_sims.append(sim)
            if status != "ok":
                flagged.append(entry)

    active_mean = round(float(np.mean(active_sims)), 4) if active_sims else 0.0
    active_p10 = round(float(np.percentile(active_sims, 10)), 4) if active_sims else 0.0

    return {
        "schema": "gp8-wav-residual-1.2",
        "ref": ref_path.name,
        "gp_wav": gp_path.name,
        "bar_range": [bar_from, bar_to],
        "threshold": threshold,
        "active_rms": active_rms,
        "ref_coverage": ref_coverage,
        "gp_coverage": gp_coverage,
        "ref_active_bars": ref_active_count,
        "gp_active_bars": gp_active_count,
        "active_bars": len(active_sims),
        "active_mean_cqt": active_mean,
        "active_p10_cqt": active_p10,
        "missing_bars": missing_bars,
        "extra_bars": extra_bars,
        "truncated_bars": truncated_bars,
        "passed": len(flagged) == 0,
        "flagged_bars": flagged,
        "all_bars": bars,
    }


def cmd_compare(args: argparse.Namespace) -> int:
    """Layer C: Compare GP8 exported WAV against reference stem per bar via CQT cosine similarity."""
    out = compare_pair(
        Path(args.ref),
        Path(args.gp_wav),
        bpm=args.bpm,
        bar_from=args.bar_from,
        bar_to=args.bar_to,
        beats_per_bar=args.beats_per_bar,
        offset=args.offset,
        gp_offset=args.gp_offset,
        gp_full_song=args.gp_full_song,
        threshold=args.threshold,
        active_rms=args.active_rms,
    )
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(_dump_json(out, pretty=getattr(args, "pretty", False)), encoding="utf-8")
    print(
        f"OK | compared={len(out['all_bars'])} bars (active={out['active_bars']}, "
        f"mean={out['active_mean_cqt']}, p10={out['active_p10_cqt']}) "
        f"| flagged={len(out['flagged_bars'])} "
        f"(missing={len(out['missing_bars'])}, extra={len(out['extra_bars'])}, trunc={len(out['truncated_bars'])}) "
        f"| out={out_path}"
    )
    return 0


def cmd_compare_batch(args: argparse.Namespace) -> int:
    """Run multiple compare jobs in a single Python process with a bounded CQT cache."""
    spec = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    jobs = spec if isinstance(spec, list) else spec.get("jobs", [])
    cache = _BoundedCqtCache(max_bytes=int(args.cache_mb * 1024 * 1024))
    results: list[dict[str, Any]] = []
    for job in jobs:
        res = compare_pair(
            Path(job["ref"]),
            Path(job["gp_wav"]),
            bpm=float(job["bpm"]),
            bar_from=int(job["bar_from"]),
            bar_to=int(job["bar_to"]),
            beats_per_bar=float(job.get("beats_per_bar", 4.0)),
            offset=float(job.get("offset", 0.0)),
            gp_offset=float(job.get("gp_offset", 0.0)),
            gp_full_song=bool(job.get("gp_full_song", False)),
            threshold=float(job.get("threshold", 0.72)),
            active_rms=float(job.get("active_rms", 1e-4)),
            cqt_cache=cache,
        )
        if job.get("out"):
            op = Path(job["out"])
            op.parent.mkdir(parents=True, exist_ok=True)
            op.write_text(_dump_json(res, pretty=getattr(args, "pretty", False)), encoding="utf-8")
        results.append({
            "id": job.get("id", Path(job["gp_wav"]).stem),
            "passed": res["passed"],
            "active_bars": res["active_bars"],
            "active_mean_cqt": res["active_mean_cqt"],
            "active_p10_cqt": res["active_p10_cqt"],
            "flagged": len(res["flagged_bars"]),
            "missing": len(res["missing_bars"]),
            "extra": len(res["extra_bars"]),
            "truncated": len(res["truncated_bars"]),
            "gp_coverage": res["gp_coverage"],
        })

    summary = {
        "schema": "gp8-wav-residual-batch-1.0",
        "jobs": len(results),
        "all_passed": all(r["passed"] for r in results),
        "cache_hits": cache.hits,
        "cache_misses": cache.misses,
        "results": results,
    }
    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(_dump_json(summary, pretty=getattr(args, "pretty", False)), encoding="utf-8")
    print(
        f"OK | batch_jobs={len(results)} | all_passed={summary['all_passed']} "
        f"| cache_hits={cache.hits}/{cache.hits + cache.misses}"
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
    p1.add_argument("--pretty", action="store_true", help="Pretty-print JSON output (default compact)")
    p1.set_defaults(func=cmd_probe)

    p1b = sub.add_parser("probe-batch", help="Batch acoustic probe in one process (reuses Basic Pitch & FCPE models)")
    p1b.add_argument("--manifest", required=True, help="JSON file containing list of probe jobs or {jobs:[...]}")
    p1b.add_argument("--out", default="", help="Optional summary JSON output path")
    p1b.add_argument("--pretty", action="store_true", help="Pretty-print JSON output (default compact)")
    p1b.set_defaults(func=cmd_probe_batch)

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
    p2.add_argument("--active-rms", type=float, default=1e-4, help="RMS threshold to classify a bar as active")
    p2.add_argument("--out", required=True)
    p2.add_argument("--pretty", action="store_true", help="Pretty-print JSON output (default compact)")
    p2.set_defaults(func=cmd_compare)

    p3 = sub.add_parser("compare-batch", help="Batch per-bar CQT residual comparison with bounded CQT cache")
    p3.add_argument("--manifest", required=True, help="JSON file containing list of compare jobs or {jobs:[...]}")
    p3.add_argument("--cache-mb", type=float, default=128.0, help="Bounded CQT cache size in MiB")
    p3.add_argument("--out", default="", help="Optional summary JSON output path")
    p3.add_argument("--pretty", action="store_true", help="Pretty-print JSON output (default compact)")
    p3.set_defaults(func=cmd_compare_batch)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
