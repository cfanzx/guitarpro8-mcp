#!/usr/bin/env python3
"""
Compact Audit Slice Builder for Guitar Pro 8 MCP (Python stdlib only).

Combines:
  1. Exact 0-based beat index (bi) tables parsed directly from a `.gp` archive's
     `Content/score.gpif` XML (preserving rest beats so patch indexes match GP8).
  2. Windowed acoustic evidence sliced from one or more `mir_probe.py` JSON files
     (`grid_features` nested `active_slots`, `basic_pitch_notes`, `fcpe_f0_contours`).

Produces a compact JSON packet (<100 KB) suitable for LLM track auditors.
"""

from __future__ import annotations

import argparse
import json
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from typing import Any


def _track_staff_count(track_el: ET.Element) -> int:
    staves = track_el.findall("./Staves/Staff")
    return len(staves) if staves else 1


def _extract_gp_bars(gp_path: Path, track_idx: int, bar_from: int, bar_to: int, staff_no: int = 1) -> dict[str, Any]:
    with zipfile.ZipFile(gp_path, "r") as zf:
        xml_bytes = zf.read("Content/score.gpif")
    root = ET.fromstring(xml_bytes)

    tracks = root.findall("./Tracks/Track")
    if track_idx < 0 or track_idx >= len(tracks):
        raise ValueError(f"track {track_idx} out of range (0..{len(tracks) - 1})")
    track_el = tracks[track_idx]
    track_name = (track_el.findtext("Name") or "").strip()
    staff_count = _track_staff_count(track_el)
    if staff_no < 1 or staff_no > staff_count:
        raise ValueError(f"staff {staff_no} out of range for track {track_idx} (1..{staff_count})")
    # Multi-staff (Grand Staff) offset: MasterBar/Bars lists one Bar ID per staff in track order.
    staff_slot_idx = sum(_track_staff_count(t) for t in tracks[:track_idx]) + (staff_no - 1)

    bars_by_id = {b.attrib["id"]: b for b in root.findall("./Bars/Bar")}
    voices_by_id = {v.attrib["id"]: v for v in root.findall("./Voices/Voice")}
    beats_by_id = {b.attrib["id"]: b for b in root.findall("./Beats/Beat")}
    notes_by_id = {n.attrib["id"]: n for n in root.findall("./Notes/Note")}
    rhythms_by_id = {r.attrib["id"]: r for r in root.findall("./Rhythms/Rhythm")}

    master_bars = root.findall("./MasterBars/MasterBar")
    out_bars: list[dict[str, Any]] = []

    for bar_num in range(bar_from, min(bar_to, len(master_bars)) + 1):
        mb = master_bars[bar_num - 1]
        bar_ids = (mb.findtext("Bars") or "").split()
        slot_idx = staff_slot_idx if staff_slot_idx < len(bar_ids) else track_idx
        if slot_idx >= len(bar_ids):
            continue
        bar_el = bars_by_id.get(bar_ids[slot_idx])
        if bar_el is None:
            continue
        voice_ids = [vid for vid in (bar_el.findtext("Voices") or "").split() if vid != "-1"]
        voices_out: list[dict[str, Any]] = []
        for v_idx, vid in enumerate(voice_ids, start=1):
            v_el = voices_by_id.get(vid)
            if v_el is None:
                continue
            beat_ids = [bid for bid in (v_el.findtext("Beats") or "").split() if bid != "-1"]
            beats_out: list[dict[str, Any]] = []
            for bi, bid in enumerate(beat_ids):
                b_el = beats_by_id.get(bid)
                if b_el is None:
                    continue
                rref = b_el.find("Rhythm")
                r_el = rhythms_by_id.get(rref.attrib["ref"]) if rref is not None and "ref" in rref.attrib else None
                rhythm_val = (r_el.findtext("NoteValue") or "") if r_el is not None else ""
                dots = int(r_el.find("AugmentationDot").attrib.get("count", "0")) if (r_el is not None and r_el.find("AugmentationDot") is not None) else 0
                dyn = (b_el.findtext("Dynamic") or "").strip()
                note_ids = [nid for nid in (b_el.findtext("Notes") or "").split() if nid != "-1"]
                notes_out: list[dict[str, Any]] = []
                for nid in note_ids:
                    n_el = notes_by_id.get(nid)
                    if n_el is None:
                        continue
                    props: dict[str, Any] = {}
                    for prop in n_el.findall("./Properties/Property"):
                        pname = prop.attrib.get("name", "")
                        if pname in ("Fret", "String", "Midi"):
                            val = prop.findtext("Fret") or prop.findtext("String") or prop.findtext("Number")
                            if val is not None and val.lstrip("-").isdigit():
                                props[pname.lower()] = int(val)
                    tie = n_el.find("Tie")
                    if tie is not None:
                        t_orig = tie.attrib.get("origin") == "true"
                        t_dest = tie.attrib.get("destination") == "true"
                        if t_orig and t_dest:
                            props["tie"] = "both"
                        elif t_orig:
                            props["tie"] = "origin"
                        elif t_dest:
                            props["tie"] = "dest"
                    notes_out.append(props)
                beat_entry: dict[str, Any] = {
                    "bi": bi,
                    "rhythm": rhythm_val,
                }
                if dots:
                    beat_entry["dots"] = dots
                if dyn:
                    beat_entry["dyn"] = dyn
                if notes_out:
                    beat_entry["notes"] = notes_out
                else:
                    beat_entry["rest"] = True
                beats_out.append(beat_entry)
            voices_out.append({"voice": v_idx, "beats": beats_out})
        out_bars.append({"bar": bar_num, "voices": voices_out})

    out_score: dict[str, Any] = {"track": track_idx, "name": track_name, "bars": out_bars}
    if staff_count > 1 or staff_no > 1:
        out_score["staff"] = staff_no
        out_score["staff_count"] = staff_count
    return out_score


def _slice_probe(probe_path: Path, bar_from: int, bar_to: int) -> dict[str, Any]:
    raw = json.loads(probe_path.read_text(encoding="utf-8"))
    grid_sliced = [
        b for b in raw.get("grid_features", [])
        if isinstance(b, dict) and bar_from <= b.get("bar", -1) <= bar_to
    ]
    bp_sliced = [
        n for n in raw.get("basic_pitch_notes", [])
        if isinstance(n, dict) and bar_from <= n.get("bar", -1) <= bar_to
    ]
    f0_sliced = [
        e for e in raw.get("fcpe_f0_contours", [])
        if isinstance(e, dict) and bar_from <= e.get("bar", -1) <= bar_to
    ]
    return {
        "source": probe_path.name,
        "role": raw.get("role"),
        "grid_features": grid_sliced,
        "basic_pitch_notes": bp_sliced,
        "fcpe_f0_contours": f0_sliced,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Build compact audit slice from .gp XML and mir_probe JSON.")
    parser.add_argument("--gp", required=True, help="Path to working copy .gp file")
    parser.add_argument("--track", type=int, required=True, help="0-based track index")
    parser.add_argument("--staff", type=int, default=1, help="1-based staff index within track (for multi-staff / Grand Staff)")
    parser.add_argument("--bar-from", type=int, required=True, help="1-based start bar (inclusive)")
    parser.add_argument("--bar-to", type=int, required=True, help="1-based end bar (inclusive)")
    parser.add_argument("--probe", action="append", default=[], help="Optional mir_probe.py JSON path (repeatable)")
    parser.add_argument("--out", required=True, help="Output compact slice JSON path")
    args = parser.parse_args()

    gp_path = Path(args.gp)
    if not gp_path.is_file():
        print(f"ERROR: gp file not found: {gp_path}", file=sys.stderr)
        return 2

    result: dict[str, Any] = {
        "schema": "gp8-audit-slice-1.0",
        "bar_range": [args.bar_from, args.bar_to],
        "score": _extract_gp_bars(gp_path, args.track, args.bar_from, args.bar_to, staff_no=args.staff),
        "probes": [],
    }
    for p_str in args.probe:
        p = Path(p_str)
        if not p.is_file():
            print(f"ERROR: probe file not found: {p}", file=sys.stderr)
            return 2
        result["probes"].append(_slice_probe(p, args.bar_from, args.bar_to))

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(result, ensure_ascii=False, separators=(",", ":"))
    out_path.write_text(text, encoding="utf-8")
    print(
        f"OK | track={args.track} | bars={args.bar_from}-{args.bar_to} "
        f"| probes={len(result['probes'])} | bytes={len(text.encode('utf-8'))} | out={out_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
