#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Track A (P0-1 through P0-6) live acceptance test on isolated GP8 instance.

Uses the repository's default root Gp8HandM25.dll via an isolated MCP server
(default 127.0.0.1:53133). Opens a working copy of baseline-before-freetext.gp
(or a user-specified sample) via gp8_open, exercises all 6 Track A fixes with
readback + undo/redo checks, and stops the managed GuitarPro instance on exit.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
M25_ROOT = HERE.parents[1]
DEFAULT_URL = "http://127.0.0.1:53133/mcp"
DEFAULT_SAMPLE = Path(os.environ.get("GP8_SAMPLE_PATH", ""))
STOP_SCRIPT = M25_ROOT / "stop-m25.ps1"


def sha256(p: Path):
    return hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None


def gp8_pids():
    try:
        out = subprocess.check_output(
            ["powershell", "-NoProfile", "-Command",
             "@(Get-Process GuitarPro -ErrorAction SilentlyContinue | ForEach-Object { $_.Id }) -join ','"],
            text=True, timeout=20)
        return [int(x) for x in out.strip().split(",") if x.strip().isdigit()]
    except Exception:
        return []


class McpClient:
    def __init__(self, url: str, timeout: float = 120.0):
        self.url = url
        self.timeout = timeout
        self._id = 0

    def post(self, msg, timeout=None):
        body = json.dumps(msg, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            self.url, data=body, method="POST",
            headers={"Content-Type": "application/json",
                     "Accept": "application/json, text/event-stream"})
        with urllib.request.urlopen(req, timeout=timeout or self.timeout) as resp:
            raw = resp.read()
        return json.loads(raw.decode("utf-8")) if raw else {}

    def rpc(self, method: str, params=None, timeout=None):
        self._id += 1
        msg = {"jsonrpc": "2.0", "id": self._id, "method": method}
        if params is not None:
            msg["params"] = params
        resp = self.post(msg, timeout=timeout)
        if "error" in resp:
            raise RuntimeError(f"JSON-RPC error: {resp['error']}")
        return resp.get("result")

    def initialize(self):
        self.rpc("initialize", {
            "protocolVersion": "2025-06-18",
            "capabilities": {},
            "clientInfo": {"name": "gp8-track-a-live", "version": "1.0"},
        })
        try:
            self.post({"jsonrpc": "2.0", "method": "notifications/initialized"})
        except Exception:
            pass

    def call(self, name: str, args=None):
        r = self.rpc("tools/call", {"name": name, "arguments": args or {}})
        content = r.get("content") or []
        text = content[0].get("text", "") if content else ""
        try:
            payload = json.loads(text) if text else {}
        except ValueError:
            payload = {"raw": text}
        return bool(r.get("isError")), payload


def find_beat(bars_payload: dict, track: int, bar: int, voice: int = 1, beat: int = 0):
    for row in bars_payload.get("bars", []):
        if row.get("track") == track and row.get("bar") == bar:
            for v in row.get("voices", []):
                if v.get("voice") == voice:
                    for b in v.get("beats", []):
                        if b.get("beat") == beat:
                            return b
    return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default=DEFAULT_URL)
    ap.add_argument("--sample", default=str(DEFAULT_SAMPLE))
    args = ap.parse_args()

    sample = Path(args.sample)
    sample_hash_before = sha256(sample)
    if gp8_pids():
        print("FAIL: GuitarPro already running:", gp8_pids())
        return 2

    c = McpClient(args.url)
    c.initialize()
    results = []

    def check(name: str, ok: bool, detail: str = ""):
        results.append((name, ok, detail))
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {name}" + (f" :: {detail}" if detail else ""))

    doc_id = None
    pid = None
    rev = None

    def refresh_rev():
        nonlocal rev
        err, sm = c.call("gp8_get_score_summary", {"document_id": doc_id})
        if err or not sm.get("ok"):
            raise RuntimeError(f"summary failed: {sm}")
        rev = sm["revision"]
        return sm

    def apply(rid: str, scope: dict, edits: list, structure_ops=None, undo_policy=None):
        body = {
            "document_id": doc_id,
            "expected_revision": rev,
            "request_id": rid,
            "target_scope": scope,
            "edits": edits,
        }
        if structure_ops:
            body["structure_ops"] = structure_ops
        if undo_policy:
            body["undo_policy"] = undo_policy
        return c.call("gp8_apply_edits", body)

    def read_bars(tracks, bar_from, bar_to):
        return c.call("gp8_read_bars", {
            "track_ids": tracks, "bar_from": bar_from, "bar_to": bar_to, "document_id": doc_id,
        })

    try:
        err, op = c.call("gp8_open", {"path": str(sample)})
        if err or not op.get("ok"):
            check("open_sample", False, str(op))
            return 1
        doc_id = op["documentId"]
        pid = op.get("pid")
        sm = refresh_rev()
        tracks = sm.get("tracks", [])
        check("open_sample", True, f"pid={pid} doc={doc_id} tracks={len(tracks)} bars={sm.get('globalBarCount')}")

        # Identify tracks: find a stringed guitar track, a drum track, and a pitched track (piano/vocal/guitar)
        guitar_tr = None
        drum_tr = None
        midi_tr = None
        for idx, t in enumerate(tracks):
            tname = (t.get("name") or "").lower()
            is_kit = bool(t.get("isPercussion") or t.get("percussion") or "drum" in tname or "perc" in tname)
            is_str = bool(t.get("stringed"))
            if is_kit and drum_tr is None:
                drum_tr = idx
            elif is_str and guitar_tr is None:
                guitar_tr = idx
            if not is_kit and not is_str and midi_tr is None:
                midi_tr = idx
        if midi_tr is None:
            midi_tr = guitar_tr
        print(f"Detected tracks: guitar={guitar_tr} drum={drum_tr} midi={midi_tr}")
        for idx, t in enumerate(tracks):
            print(f"  T{idx}: name={t.get('name')!r} stringed={t.get('stringed')} sc={t.get('stringCount')} type={t.get('instrumentType')}")

        # ---- P0-6a: gp8_get_score_summary(document_id) match and mismatch
        err_ok, sm_ok = c.call("gp8_get_score_summary", {"document_id": doc_id})
        err_bad, sm_bad = c.call("gp8_get_score_summary", {"document_id": "doc-wrong-id-xyz"})
        check("P0-6_score_summary_doc_id_match", (not err_ok) and sm_ok.get("ok") is True, str(sm_ok.get("documentId")))
        check("P0-6_score_summary_doc_id_mismatch", err_bad and sm_bad.get("error") == "document_id_mismatch", str(sm_bad))

        # ---- P0-6b: set_lyrics with bar_offset inside target_scope not starting at bar 1
        gbar = int(sm.get("globalBarCount") or 4)
        lbar = min(4, gbar)
        err_l, lr = apply(
            "ta-p06-lyrics",
            {"tracks": [guitar_tr], "bar_from": lbar, "bar_to": lbar},
            [{"op": "set_lyrics", "track": guitar_tr, "line": 0, "text": "TrackA test", "bar_offset": lbar}],
        )
        check("P0-6_set_lyrics_scoped_bar_offset", (not err_l) and lr.get("ok") is True,
              f"err={lr.get('error')} code={lr.get('code')} detail={lr.get('detail')}")
        if not err_l and lr.get("ok"):
            rev = lr["new_revision"]
            c.call("gp8_undo", {"document_id": doc_id, "steps": 1})
        refresh_rev()

        # ---- P0-1: add_midi multi-note chord on empty beat in ONE batch + duplicate_midi rejection
        # Find an empty or disposable beat on midi_tr in bar 1..gbar; we can use clear_beat first!
        tbar = min(2, gbar)
        # Try bar 1..gbar to find a track beat on midi_tr
        err_rb, rb = read_bars([midi_tr], 1, min(4, gbar))
        m_bar, m_beat = 1, 0
        for row in rb.get("bars", []):
            if row.get("track") == midi_tr:
                for v in row.get("voices", []):
                    if v.get("voice") == 1 and v.get("beats"):
                        m_bar = row["bar"]
                        m_beat = v["beats"][0]["beat"]
                        break
        # First clear the beat so we can add a 4-note chord cleanly
        err_m, mr = apply(
            "ta-p01-addmidi-chord",
            {"tracks": [midi_tr], "bar_from": m_bar, "bar_to": m_bar, "staffs": [1], "voices": [1]},
            [
                {"op": "clear_beat", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat},
                {"op": "add_midi", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat, "midi": 60},
                {"op": "add_midi", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat, "midi": 64},
                {"op": "add_midi", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat, "midi": 67},
                {"op": "add_midi", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat, "midi": 72},
            ],
        )
        ok_m = (not err_m) and mr.get("ok") is True and mr.get("undo_steps_added") == 1
        got_midis = []
        if ok_m:
            rev = mr["new_revision"]
            _, rbm = read_bars([midi_tr], m_bar, m_bar)
            bm = find_beat(rbm, midi_tr, m_bar, 1, m_beat) or {}
            got_midis = sorted(n.get("midi") for n in bm.get("notes", []))
            ok_m = got_midis == [60, 64, 67, 72]
        check("P0-1_add_midi_4note_batch", ok_m,
              f"midis={got_midis} undo_added={mr.get('undo_steps_added')} err={mr.get('error')} code={mr.get('code')} detail={mr.get('detail')}")

        # Duplicate midi must still be rejected
        err_dup, dup_r = apply(
            "ta-p01-dup-midi",
            {"tracks": [midi_tr], "bar_from": m_bar, "bar_to": m_bar, "staffs": [1], "voices": [1]},
            [
                {"op": "add_midi", "track": midi_tr, "staff": 1, "bar": m_bar, "voice": 1, "beat": m_beat, "midi": 60},
            ],
        )
        check("P0-1_duplicate_midi_rejected", err_dup and dup_r.get("code") == "duplicate_midi",
              f"err={dup_r.get('error')} code={dup_r.get('code')}")

        # ---- P0-5: undo_remaining / undo_low_warning present in apply_edits response
        check("P0-5_undo_remaining_fields",
              isinstance(mr.get("undo_remaining"), int) and isinstance(mr.get("undo_low_warning"), bool),
              f"undo_remaining={mr.get('undo_remaining')} undo_low_warning={mr.get('undo_low_warning')} max={mr.get('maximum_undo')}")

        # Undo P0-1 before next tests
        if ok_m:
            c.call("gp8_undo", {"document_id": doc_id, "steps": 1})
            refresh_rev()

        # ---- P0-2: multi-note chord tie in ONE batch + undo/redo
        # First add_bars (cannot be mixed with create_beat in same structure_ops), then populate beats.
        orig_bars = int(sm.get("globalBarCount"))
        new_bar = orig_bars + 1
        err_ab, abr = apply(
            "ta-setup-add-bar",
            {"tracks": "all", "bar_from": 1, "bar_to": orig_bars, "staffs": "all", "voices": "all"},
            [],
            structure_ops=[{"op": "add_bars", "index": orig_bars, "count": 2}],
            undo_policy="two_phase",
        )
        if err_ab or not abr.get("ok"):
            check("P0-2_setup_bar", False, str(abr))
            sr = abr
            err_s = err_ab
        else:
            rev = abr["new_revision"]
            err_s, sr = apply(
                "ta-setup-tie-bar",
                {"tracks": [guitar_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
                [
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "stringNumber": 5, "fret": 2},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "stringNumber": 6, "fret": 0},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "stringNumber": 5, "fret": 2},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "stringNumber": 6, "fret": 0},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2, "stringNumber": 4, "fret": 5},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 3, "stringNumber": 3, "fret": 7},
                ],
                structure_ops=[
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "rhythm": "quarter"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "rhythm": "quarter"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2, "rhythm": "quarter"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 3, "rhythm": "quarter"},
                ],
                undo_policy="two_phase",
            )
            if err_s or not sr.get("ok"):
                check("P0-2_setup_bar", False, str(sr))
        if not err_s and sr.get("ok"):
            rev = sr["new_revision"]
            _, rbt = read_bars([guitar_tr], new_bar, new_bar)
            b0 = find_beat(rbt, guitar_tr, new_bar, 1, 0)
            b1 = find_beat(rbt, guitar_tr, new_bar, 1, 1)
            # Build tie edits matching each note from b0 to b1
            tie_edits = []
            for ni, n0 in enumerate(b0["notes"]):
                match = [j for j, n1 in enumerate(b1["notes"]) if n1["midi"] == n0["midi"] and n1["stringIndex"] == n0["stringIndex"]]
                if match:
                    tie_edits.append({
                        "op": "tie", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1,
                        "beat": 0, "note": ni, "tied": True,
                        "to": {"bar": new_bar, "beat": 1, "note": match[0]},
                    })
            err_t, tr = apply(
                "ta-p02-chord-tie",
                {"tracks": [guitar_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
                tie_edits,
            )
            ok_t = (not err_t) and tr.get("ok") is True and tr.get("undo_steps_added") == 1
            if ok_t:
                rev = tr["new_revision"]
                _, rbt2 = read_bars([guitar_tr], new_bar, new_bar)
                b0a = find_beat(rbt2, guitar_tr, new_bar, 1, 0)
                b1a = find_beat(rbt2, guitar_tr, new_bar, 1, 1)
                ok_t = all(n.get("tieOrigin") for n in b0a["notes"]) and all(n.get("tieDestination") for n in b1a["notes"])
            check("P0-2_multi_note_tie_batch", ok_t,
                  f"undo={tr.get('undo_steps_added')} err={tr.get('error')} code={tr.get('code')} detail={tr.get('detail')}")
            if ok_t:
                c.call("gp8_undo", {"document_id": doc_id, "steps": 1})
                refresh_rev()
                _, rbu = read_bars([guitar_tr], new_bar, new_bar)
                b0u = find_beat(rbu, guitar_tr, new_bar, 1, 0)
                check("P0-2_multi_note_tie_undo", not any(n.get("tieOrigin") for n in b0u["notes"]))
                c.call("gp8_redo", {"document_id": doc_id, "steps": 1})
                refresh_rev()

            # ---- P0-3: standalone slide_in_from_below / slide_out_upwards without same-string neighbor
            err_sl, slr = apply(
                "ta-p03-slides",
                {"tracks": [guitar_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
                [
                    {"op": "slide", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1,
                     "beat": 2, "note": 0, "types": ["slide_in_from_below"]},
                    {"op": "slide", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1,
                     "beat": 3, "note": 0, "types": ["slide_out_upwards"]},
                ],
            )
            ok_sl = (not err_sl) and slr.get("ok") is True
            if ok_sl:
                rev = slr["new_revision"]
                _, rbs = read_bars([guitar_tr], new_bar, new_bar)
                s2 = find_beat(rbs, guitar_tr, new_bar, 1, 2)["notes"][0]
                s3 = find_beat(rbs, guitar_tr, new_bar, 1, 3)["notes"][0]
                ok_sl = (s2.get("slideFlags") == 16) and (s3.get("slideFlags") == 8)
            check("P0-3_standalone_slide_in_out", ok_sl,
                  f"err={slr.get('error')} code={slr.get('code')} detail={slr.get('detail')}")

            # shift_slide without same-string neighbor must STILL be rejected
            err_sh, shr = apply(
                "ta-p03-shift-reject",
                {"tracks": [guitar_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
                [
                    {"op": "slide", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1,
                     "beat": 2, "note": 0, "types": ["shift_slide"]},
                ],
            )
            check("P0-3_shift_slide_still_requires_next",
                  err_sh and shr.get("code") == "slide_requires_next_note",
                  f"code={shr.get('code')}")

            # ---- P0-5: clear_beat + add_note(dead=true) in ONE batch
            err_d, dr = apply(
                "ta-p05-clear-add-dead",
                {"tracks": [guitar_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
                [
                    {"op": "clear_beat", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2,
                     "stringNumber": 4, "fret": 5, "dead": True},
                    {"op": "add_note", "track": guitar_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2,
                     "stringNumber": 3, "fret": 5, "dead": True},
                ],
            )
            ok_d = (not err_d) and dr.get("ok") is True and dr.get("undo_steps_added") == 1
            if ok_d:
                rev = dr["new_revision"]
                _, rbd = read_bars([guitar_tr], new_bar, new_bar)
                bd = find_beat(rbd, guitar_tr, new_bar, 1, 2) or {}
                ok_d = len(bd.get("notes", [])) == 2 and all(n.get("dead") is True for n in bd["notes"])
            check("P0-5_clear_add_dead_batch", ok_d,
                  f"undo={dr.get('undo_steps_added')} err={dr.get('error')} code={dr.get('code')} detail={dr.get('detail')}")

            # ---- P0-6c: structure_ops + set_tuplet_group(preexisting) in ONE request
            tbar2 = new_bar + 1
            err_tup, tupr = apply(
                "ta-p06-struct-tuplet",
                {"tracks": [guitar_tr], "bar_from": tbar2, "bar_to": tbar2, "staffs": [1], "voices": [1]},
                [
                    {"op": "set_tuplet_group", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1,
                     "beat": 0, "beat_count": 3, "ratio": "3:2", "level": "primary", "compensation": "preexisting"},
                ],
                structure_ops=[
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 0, "rhythm": "eighth"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 1, "rhythm": "eighth"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 2, "rhythm": "eighth"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 3, "rhythm": "quarter"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 4, "rhythm": "quarter"},
                    {"op": "create_beat", "track": guitar_tr, "staff": 1, "bar": tbar2, "voice": 1, "beat": 5, "rhythm": "quarter"},
                ],
                undo_policy="two_phase",
            )
            ok_tup = (not err_tup) and tupr.get("ok") is True
            if ok_tup:
                rev = tupr["new_revision"]
            check("P0-6_struct_plus_tuplet", ok_tup,
                  f"err={tupr.get('error')} code={tupr.get('code')} detail={tupr.get('detail')}")

        # ---- P0-4: drum clear_beat, delete_drum, clear_beat + add_drum + set_dynamic
        if drum_tr is not None:
            dbar = new_bar
            err_ds, dsr = apply(
                "ta-p04-drum-setup",
                {"tracks": [drum_tr], "bar_from": dbar, "bar_to": dbar, "staffs": [1], "voices": [1]},
                [
                    {"op": "add_drum", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "midi": 36},
                    {"op": "add_drum", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "midi": 38},
                ],
                structure_ops=[
                    {"op": "create_beat", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "rhythm": "quarter"},
                ],
                undo_policy="two_phase",
            )
            if err_ds or not dsr.get("ok"):
                check("P0-4_drum_setup", False, str(dsr))
            else:
                rev = dsr["new_revision"]
                # Test delete_drum on note 0
                err_dd, ddr = apply(
                    "ta-p04-del-drum",
                    {"tracks": [drum_tr], "bar_from": dbar, "bar_to": dbar, "staffs": [1], "voices": [1]},
                    [{"op": "delete_drum", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "note": 0}],
                )
                ok_dd = (not err_dd) and ddr.get("ok") is True
                if ok_dd:
                    rev = ddr["new_revision"]
                    _, rbdr = read_bars([drum_tr], dbar, dbar)
                    bdr = find_beat(rbdr, drum_tr, dbar, 1, 0) or {}
                    ok_dd = len(bdr.get("notes", [])) == 1
                check("P0-4_delete_drum", ok_dd, f"err={ddr.get('error')} code={ddr.get('code')} detail={ddr.get('detail')}")

                # Test clear_beat + add_drum + set_dynamic in ONE batch
                err_cb, cbr = apply(
                    "ta-p04-clear-add-dyn",
                    {"tracks": [drum_tr], "bar_from": dbar, "bar_to": dbar, "staffs": [1], "voices": [1]},
                    [
                        {"op": "clear_beat", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0},
                        {"op": "add_drum", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "midi": 36},
                        {"op": "add_drum", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "midi": 42},
                        {"op": "set_dynamic", "track": drum_tr, "staff": 1, "bar": dbar, "voice": 1, "beat": 0, "dynamic": "f"},
                    ],
                )
                ok_cb = (not err_cb) and cbr.get("ok") is True and cbr.get("undo_steps_added") == 1
                if ok_cb:
                    rev = cbr["new_revision"]
                    _, rbcb = read_bars([drum_tr], dbar, dbar)
                    bcb = find_beat(rbcb, drum_tr, dbar, 1, 0) or {}
                    ok_cb = len(bcb.get("notes", [])) == 2 and bcb.get("dynamicRaw") == 10
                check("P0-4_clear_add_drum_set_dynamic_batch", ok_cb,
                      f"undo={cbr.get('undo_steps_added')} err={cbr.get('error')} code={cbr.get('code')} detail={cbr.get('detail')}")
        else:
            print("[SKIP] P0-4: no drum track found in sample")

    finally:
        if pid:
            subprocess.run(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(STOP_SCRIPT),
                 "-ProcessId", str(pid)],
                check=False,
            )
            time.sleep(1)

    sample_hash_after = sha256(sample)
    check("sample_unmodified", sample_hash_before == sample_hash_after)
    check("no_stray_gp8", not gp8_pids(), f"pids={gp8_pids()}")

    passed = sum(1 for _, ok, _ in results if ok)
    total = len(results)
    print(f"\nSUMMARY: {passed}/{total} passed")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
