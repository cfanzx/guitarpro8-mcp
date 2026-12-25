#!/usr/bin/env python3
"""
GP8 MCP v0.24.1+ Patch Compiler & Undo-Budget Batcher (Python stdlib only).

Reads one or more compact patch JSON files produced by transcription auditors,
validates ops against GP8 MCP (61 edit ops + 8 structure ops), folds compound
ops (e.g. add_note + dead_note -> add_note(dead=true)), sanitizes set_lyrics
fields, optionally checks stringed vs. non-stringed track constraints, isolates
cross-bar ties into dedicated Pass-2 batches, groups edits into tight
target_scope batches, and inserts save/restart checkpoints before hitting
Guitar Pro 8's 69-step Undo stack limit.
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

VALID_EDIT_OPS = {
    "set_fret", "set_note", "add_note", "delete_note", "replace_note",
    "set_rhythm", "set_dots", "add_drum", "add_midi", "bend", "slide",
    "hammer_on_pull_off", "palm_mute", "dead_note", "tie", "let_ring",
    "tapping_right", "tapping_left", "ornament", "vibrato", "pick_stroke",
    "golpe", "fadding", "wah", "slashed", "timer", "slap", "pop",
    "wide_vibrato", "beat_legato", "pick_scrape", "arpeggio", "brush",
    "rasgueado", "set_dynamic", "set_free_text", "grace_notes",
    "set_tuplet_group", "set_repeat", "set_alternate_endings", "set_direction",
    "set_accent", "set_triplet_feel", "set_tempo_automation", "set_lyrics",
    "set_chord", "unset_chord", "clear_beat", "delete_drum", "harmonic",
    "tremolo_picking", "dead_slapped", "trill", "whammy",
    "pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
    "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern",
}

VALID_STRUCTURE_OPS = {
    "create_beat", "remove_beat", "add_bars", "remove_bars",
    "set_tempo", "set_time_signature", "set_key_signature", "set_section",
}

SET_LYRICS_WHITELIST = {"op", "track", "line", "bar_offset", "text", "visible"}


def _note_key(op: dict[str, Any]) -> tuple[Any, ...]:
    string_val = op.get("string", op.get("stringNumber"))
    return (
        op.get("track"),
        op.get("staff", 1),
        op.get("bar"),
        op.get("voice", 1),
        op.get("beat"),
        string_val,
    )


def _is_cross_bar_tie(op: dict[str, Any]) -> bool:
    if op.get("op") != "tie":
        return False
    to = op.get("to")
    if isinstance(to, dict) and isinstance(to.get("bar"), int) and isinstance(op.get("bar"), int):
        return to["bar"] != op["bar"]
    return False


def _op_bar_span(op: dict[str, Any], default_bar: int) -> tuple[int, int]:
    bars = [default_bar]
    if isinstance(op.get("bar"), int):
        bars.append(op["bar"])
    to = op.get("to")
    if isinstance(to, dict) and isinstance(to.get("bar"), int):
        bars.append(to["bar"])
    if isinstance(op.get("bar_end"), int):
        bars.append(op["bar_end"])
    return min(bars), max(bars)


def fold_v024_ops(ops: list[dict[str, Any]]) -> tuple[list[dict[str, Any]], int]:
    """Fold add_note followed by dead_note on the same slot into add_note(dead=True)."""
    result: list[dict[str, Any]] = []
    folded = 0
    pending_add_idx: dict[tuple[Any, ...], int] = {}

    for raw in ops:
        op = dict(raw)
        name = op.get("op")
        if name == "add_note":
            idx = len(result)
            result.append(op)
            if op.get("string") is not None or op.get("stringNumber") is not None:
                pending_add_idx[_note_key(op)] = idx
        elif name == "dead_note" and op.get("enabled", True) is not False:
            key = _note_key(op)
            if key in pending_add_idx:
                result[pending_add_idx[key]]["dead"] = True
                folded += 1
                continue
            result.append(op)
        else:
            result.append(op)

    return result, folded


def _load_track_meta(path: Path | None) -> dict[int, dict[str, Any]]:
    if path is None:
        return {}
    raw = json.loads(path.read_text(encoding="utf-8"))
    tracks = raw.get("tracks", raw) if isinstance(raw, dict) else raw
    meta: dict[int, dict[str, Any]] = {}
    if isinstance(tracks, list):
        for idx, item in enumerate(tracks):
            if isinstance(item, dict):
                tid = item.get("index", item.get("track", idx))
                if isinstance(tid, int):
                    meta[tid] = item
    elif isinstance(tracks, dict):
        for k, v in tracks.items():
            if str(k).isdigit() and isinstance(v, dict):
                meta[int(k)] = v
    return meta


def validate_patch(
    patch: dict[str, Any],
    source: str,
    track_meta: dict[int, dict[str, Any]] | None = None,
) -> list[str]:
    errors: list[str] = []
    pid = patch.get("id", "<no-id>")
    track = patch.get("track")
    bar = patch.get("bar")
    if not isinstance(track, int) or track < 0:
        errors.append(f"{source} [{pid}]: invalid 'track' ({track!r}), must be int >= 0")
    if not isinstance(bar, int) or bar < 1:
        errors.append(f"{source} [{pid}]: invalid 'bar' ({bar!r}), must be int >= 1")

    ops = patch.get("ops") or []
    sops = patch.get("structure_ops") or []
    if not ops and not sops:
        errors.append(f"{source} [{pid}]: patch has neither 'ops' nor 'structure_ops'")

    tinfo = (track_meta or {}).get(track) if isinstance(track, int) else None
    is_non_stringed = False
    if isinstance(tinfo, dict):
        if tinfo.get("isStringed") is False or tinfo.get("stringed") is False:
            is_non_stringed = True

    for idx, op in enumerate(ops):
        name = op.get("op")
        if name not in VALID_EDIT_OPS:
            errors.append(f"{source} [{pid}] ops[{idx}]: unknown edit op {name!r}")
        if is_non_stringed and "stringNumber" in op:
            errors.append(
                f"{source} [{pid}] ops[{idx}]: track {track} is non-stringed; "
                "use 0-based 'string' instead of 'stringNumber'"
            )
    for idx, sop in enumerate(sops):
        name = sop.get("op")
        if name and name not in VALID_STRUCTURE_OPS:
            errors.append(f"{source} [{pid}] structure_ops[{idx}]: unknown structure op {name!r}")
    return errors


def compile_plan(
    input_paths: list[Path],
    bars_per_batch: int = 8,
    max_ops_per_batch: int = 40,
    undo_checkpoint: int = 45,
    track_meta_path: Path | None = None,
) -> dict[str, Any]:
    track_meta = _load_track_meta(track_meta_path)
    all_patches: list[dict[str, Any]] = []
    cross_bar_ties: list[dict[str, Any]] = []
    errors: list[str] = []

    for path in input_paths:
        data = json.loads(path.read_text(encoding="utf-8"))
        patches = data.get("patches", [])
        if not isinstance(patches, list):
            errors.append(f"{path}: 'patches' must be a list")
            continue
        for p in patches:
            errs = validate_patch(p, path.name, track_meta)
            errors.extend(errs)
            if not errs:
                norm_ops = []
                for op in p.get("ops") or []:
                    o = dict(op)
                    if o.get("op") == "set_lyrics":
                        o.setdefault("track", p["track"])
                        o = {k: v for k, v in o.items() if k in SET_LYRICS_WHITELIST}
                        norm_ops.append(o)
                    else:
                        o.setdefault("track", p["track"])
                        o.setdefault("bar", p["bar"])
                        if _is_cross_bar_tie(o):
                            cross_bar_ties.append({
                                "id": p.get("id", ""),
                                "track": p["track"],
                                "bar": o["bar"],
                                "reason": p.get("reason", ""),
                                "ops": [o],
                                "structure_ops": [],
                            })
                        else:
                            norm_ops.append(o)
                sops = list(p.get("structure_ops") or [])
                if norm_ops or sops:
                    all_patches.append({
                        "id": p.get("id", ""),
                        "track": p["track"],
                        "bar": p["bar"],
                        "reason": p.get("reason", ""),
                        "ops": norm_ops,
                        "structure_ops": sops,
                    })

    if errors:
        raise ValueError("Validation failed:\n  - " + "\n  - ".join(errors))

    by_track: dict[int, list[dict[str, Any]]] = defaultdict(list)
    for p in all_patches:
        by_track[p["track"]].append(p)
    for t in by_track:
        by_track[t].sort(key=lambda x: (x["bar"], x["id"]))

    raw_op_count = (
        sum(len(p["ops"]) + len(p["structure_ops"]) for p in all_patches)
        + len(cross_bar_ties)
    )
    total_folded = 0
    steps: list[dict[str, Any]] = []
    undo_used = 0
    checkpoint_count = 0
    batch_seq = 0

    def emit_batch(track: int, chunk: list[dict[str, Any]], pass_tag: str = "pass1") -> None:
        nonlocal total_folded, undo_used, checkpoint_count, batch_seq
        if not chunk:
            return
        merged_ops: list[dict[str, Any]] = []
        merged_sops: list[dict[str, Any]] = []
        patch_ids: list[str] = []
        b_min, b_max = None, None
        for p in chunk:
            if p["id"]:
                patch_ids.append(p["id"])
            for o in p["ops"]:
                lo, hi = _op_bar_span(o, p["bar"])
                b_min = lo if b_min is None else min(b_min, lo)
                b_max = hi if b_max is None else max(b_max, hi)
            if not p["ops"]:
                b_min = p["bar"] if b_min is None else min(b_min, p["bar"])
                b_max = p["bar"] if b_max is None else max(b_max, p["bar"])
            merged_ops.extend(p["ops"])
            merged_sops.extend(p["structure_ops"])

        folded_ops, fcnt = fold_v024_ops(merged_ops)
        total_folded += fcnt

        bar_from = b_min if b_min is not None else chunk[0]["bar"]
        bar_to = b_max if b_max is not None else chunk[-1]["bar"]

        if merged_sops:
            policy = "two_phase_waves"
            per_bar_sops: dict[int, int] = defaultdict(int)
            for sop in merged_sops:
                per_bar_sops[sop.get("bar", bar_from)] += 1
            est_undo = max(per_bar_sops.values(), default=1) + (1 if folded_ops else 0)
        else:
            policy = "single_macro"
            est_undo = 1

        if undo_used + est_undo > undo_checkpoint and undo_used > 0:
            checkpoint_count += 1
            steps.append({
                "action": "save_and_restart_gp8",
                "reason": f"undo_budget_checkpoint ({undo_used} >= {undo_checkpoint})",
            })
            undo_used = 0

        batch_seq += 1
        payload: dict[str, Any] = {
            "target_scope": {
                "tracks": [track],
                "bar_from": bar_from,
                "bar_to": bar_to,
            },
            "undo_policy": policy,
            "edits": folded_ops,
        }
        if merged_sops:
            payload["structure_ops"] = merged_sops

        steps.append({
            "action": "gp8_apply_edits",
            "batch_id": f"B{batch_seq:03d}",
            "pass": pass_tag,
            "track": track,
            "bar_range": [bar_from, bar_to],
            "patch_ids": patch_ids,
            "estimated_undo_steps": est_undo,
            "payload": payload,
        })
        undo_used += est_undo

    for track in sorted(by_track.keys()):
        patches = by_track[track]
        cur_chunk: list[dict[str, Any]] = []
        cur_ops = 0
        cur_has_struct = False
        cur_start_bar: int | None = None

        for p in patches:
            p_ops = len(p["ops"])
            p_has_struct = bool(p["structure_ops"])
            p_is_lyrics = any(o.get("op") == "set_lyrics" for o in p["ops"])
            cur_is_lyrics = any(
                o.get("op") == "set_lyrics" for cp in cur_chunk for o in cp["ops"]
            )

            need_flush = False
            if cur_chunk:
                if p_is_lyrics != cur_is_lyrics or p_has_struct != cur_has_struct:
                    need_flush = True
                elif cur_start_bar is not None and (p["bar"] - cur_start_bar) >= bars_per_batch:
                    need_flush = True
                elif cur_ops + p_ops > max_ops_per_batch:
                    need_flush = True

            if need_flush:
                emit_batch(track, cur_chunk, "pass1")
                cur_chunk = []
                cur_ops = 0
                cur_has_struct = False
                cur_start_bar = None

            if cur_start_bar is None:
                cur_start_bar = p["bar"]
            cur_chunk.append(p)
            cur_ops += p_ops
            cur_has_struct = cur_has_struct or p_has_struct

        emit_batch(track, cur_chunk, "pass1")

    # Emit isolated Pass-2 batches for cross-bar ties (one tie per batch to avoid mixed-op verification conflicts)
    cross_bar_ties.sort(key=lambda x: (x["track"], x["bar"], x["id"]))
    for tie_patch in cross_bar_ties:
        emit_batch(tie_patch["track"], [tie_patch], "pass2_cross_bar_tie")

    total_est_undo = sum(
        s.get("estimated_undo_steps", 0) for s in steps if s["action"] == "gp8_apply_edits"
    )
    all_tracks = sorted(set(by_track.keys()) | {t["track"] for t in cross_bar_ties})
    return {
        "schema_version": "gp8-patch-plan-1.1",
        "target_mcp_version": "0.24.1",
        "summary": {
            "input_files": [str(p) for p in input_paths],
            "total_patches": len(all_patches) + len(cross_bar_ties),
            "raw_ops": raw_op_count,
            "folded_dead_ops": total_folded,
            "isolated_cross_bar_ties": len(cross_bar_ties),
            "compiled_batches": batch_seq,
            "estimated_total_undo_steps": total_est_undo,
            "restart_checkpoints": checkpoint_count,
            "tracks": all_tracks,
        },
        "steps": steps,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile GP8 transcription patches into v0.24.1+ batches.")
    parser.add_argument("--inputs", nargs="+", required=True, help="Patch JSON file paths")
    parser.add_argument("--out", required=True, help="Output compiled plan JSON path")
    parser.add_argument("--bars-per-batch", type=int, default=8, help="Max bar span per batch (default: 8)")
    parser.add_argument("--max-ops-per-batch", type=int, default=40, help="Max edit ops per batch (default: 40)")
    parser.add_argument("--undo-checkpoint", type=int, default=45, help="Undo step budget before restart checkpoint (default: 45)")
    parser.add_argument("--track-meta", default=None, help="Optional JSON with track metadata (isStringed) for dry-run validation")
    args = parser.parse_args()

    input_paths = [Path(p) for p in args.inputs]
    for p in input_paths:
        if not p.exists():
            print(f"ERROR: input not found: {p}", file=sys.stderr)
            return 2

    tmeta = Path(args.track_meta) if args.track_meta else None
    if tmeta is not None and not tmeta.exists():
        print(f"ERROR: track-meta not found: {tmeta}", file=sys.stderr)
        return 2

    try:
        plan = compile_plan(
            input_paths=input_paths,
            bars_per_batch=args.bars_per_batch,
            max_ops_per_batch=args.max_ops_per_batch,
            undo_checkpoint=args.undo_checkpoint,
            track_meta_path=tmeta,
        )
    except ValueError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(plan, ensure_ascii=False, indent=2), encoding="utf-8")

    s = plan["summary"]
    print(
        f"OK | patches={s['total_patches']} | raw_ops={s['raw_ops']} "
        f"(folded={s['folded_dead_ops']}, cross_ties={s['isolated_cross_bar_ties']}) "
        f"-> batches={s['compiled_batches']} "
        f"| est_undo={s['estimated_total_undo_steps']} | restarts={s['restart_checkpoints']} "
        f"| out={out_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
