#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Track B (12 promoted planned capabilities) live acceptance test on isolated GP8.

Exercises harmonic (natural & artificial), tremolo_picking, trill, whammy,
dead_slapped (confirm gate + confirmed write), and all 7 pattern ops
(pick_stroke_pattern, pick_stroke_default_pattern, arpeggio_pattern, brush_pattern,
golpe_pattern, wah_pattern, bass_attack_pattern) on a fresh working copy of
baseline-before-freetext.gp.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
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
            "clientInfo": {"name": "gp8-track-b-live", "version": "1.0"},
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
        print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f" :: {detail}" if detail else ""))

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

    def read_bar(track: int, bar: int):
        return c.call("gp8_read_bars", {
            "track_ids": [track], "bar_from": bar, "bar_to": bar, "document_id": doc_id,
        })

    try:
        err, op = c.call("gp8_open", {"path": str(sample)})
        if err or not op.get("ok"):
            check("open_sample", False, str(op))
            return 1
        doc_id = op["documentId"]
        pid = op.get("pid")
        sm = refresh_rev()
        orig_bars = int(sm["globalBarCount"])
        g_tr = 0  # Clean Guitar Mid (stringed 6)
        b_tr = 5  # Electric Bass (stringed 4)
        new_bar = orig_bars + 1

        # Add 2 clean bars
        err_ab, abr = apply(
            "tb-add-bars",
            {"tracks": "all", "bar_from": 1, "bar_to": orig_bars, "staffs": "all", "voices": "all"},
            [],
            structure_ops=[{"op": "add_bars", "index": orig_bars, "count": 2}],
            undo_policy="two_phase",
        )
        if err_ab or not abr.get("ok"):
            check("setup_add_bars", False, str(abr))
            return 1
        rev = abr["new_revision"]

        # Setup 4 quarter beats on guitar bar new_bar and 2 quarter beats on bass bar new_bar
        err_sg, sgr = apply(
            "tb-setup-guitar",
            {"tracks": [g_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
            [
                {"op": "add_note", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "stringNumber": 3, "fret": 12},
                {"op": "add_note", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "stringNumber": 3, "fret": 5},
                {"op": "add_note", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 2, "stringNumber": 3, "fret": 5},
                {"op": "add_note", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 3, "stringNumber": 3, "fret": 7},
            ],
            structure_ops=[
                {"op": "create_beat", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": i, "rhythm": "quarter"}
                for i in range(4)
            ],
            undo_policy="two_phase",
        )
        if err_sg or not sgr.get("ok"):
            check("setup_guitar_bar", False, str(sgr))
            return 1
        rev = sgr["new_revision"]
        scope_g = {"tracks": [g_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]}

        # 1. Harmonic (natural)
        err_h1, h1 = apply("tb-harm-nat", scope_g, [
            {"op": "harmonic", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 0, "note": 0, "mode": "natural", "fret": 12}
        ])
        check("harmonic_natural", (not err_h1) and h1.get("ok") is True,
              f"err={h1.get('error')} code={h1.get('code')} detail={h1.get('detail')}")
        refresh_rev()

        # 2. Harmonic (artificial)
        err_h2, h2 = apply("tb-harm-art", scope_g, [
            {"op": "harmonic", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 1, "note": 0, "mode": "artificial", "fret": 12}
        ])
        check("harmonic_artificial", (not err_h2) and h2.get("ok") is True,
              f"err={h2.get('error')} code={h2.get('code')} detail={h2.get('detail')}")
        refresh_rev()

        # 3. Tremolo picking
        err_trm, trm = apply("tb-tremolo", scope_g, [
            {"op": "tremolo_picking", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 2, "mode": "32nd"}
        ])
        trm_detail = f"err={trm.get('error')} code={trm.get('code')} detail={trm.get('detail')}"
        if not err_trm and trm.get("ok"):
            _, rbt = read_bar(g_tr, new_bar)
            bt = find_beat(rbt, g_tr, new_bar, 1, 2) or {}
            trm_detail = f"hasTremolo={bt.get('hasTremolo')} {bt.get('tremoloNum')}/{bt.get('tremoloDen')}"
        check("tremolo_picking_32nd", (not err_trm) and trm.get("ok") is True, trm_detail)
        refresh_rev()

        # 4. Trill
        err_tl, tl = apply("tb-trill", scope_g, [
            {"op": "trill", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 3, "note": 0, "fret": 9, "speed": 16}
        ])
        tl_detail = f"err={tl.get('error')} code={tl.get('code')} detail={tl.get('detail')}"
        if not err_tl and tl.get("ok"):
            _, rbl = read_bar(g_tr, new_bar)
            bl = (find_beat(rbl, g_tr, new_bar, 1, 3) or {}).get("notes", [{}])[0]
            tl_detail = f"isTrilled={bl.get('isTrilled')} valid={bl.get('isTrillValid')} fret={bl.get('trillFret')} midi={bl.get('trillMidi')}"
        check("trill_fret9", (not err_tl) and tl.get("ok") is True, tl_detail)
        refresh_rev()

        # 5. Whammy (dive)
        err_wh, wh = apply("tb-whammy", scope_g, [
            {"op": "whammy", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 2, "mode": "dive", "semitones": -2}
        ])
        wh_detail = f"err={wh.get('error')} code={wh.get('code')} detail={wh.get('detail')}"
        if not err_wh and wh.get("ok"):
            _, rbw = read_bar(g_tr, new_bar)
            bw = find_beat(rbw, g_tr, new_bar, 1, 2) or {}
            wh_detail = f"hasWhammy={bw.get('hasWhammyBar')} type={bw.get('whammyBarType')} vals={bw.get('whammyValues')}"
        check("whammy_dive", (not err_wh) and wh.get("ok") is True, wh_detail)
        refresh_rev()

        # 6. Dead slapped danger gate (must reject without confirm_clear_notes)
        err_ds0, ds0 = apply("tb-deadslap-gate", scope_g, [
            {"op": "dead_slapped", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 3, "enabled": True}
        ])
        check("dead_slapped_confirm_gate",
              err_ds0 and ds0.get("code") == "dead_slapped_requires_confirm",
              f"code={ds0.get('code')}")
        refresh_rev()

        # 7. Dead slapped confirmed
        err_ds1, ds1 = apply("tb-deadslap-ok", scope_g, [
            {"op": "dead_slapped", "track": g_tr, "staff": 1, "bar": new_bar, "voice": 1,
             "beat": 3, "enabled": True, "confirm_clear_notes": True}
        ])
        check("dead_slapped_confirmed", (not err_ds1) and ds1.get("ok") is True,
              f"err={ds1.get('error')} code={ds1.get('code')} detail={ds1.get('detail')}")
        refresh_rev()

        # 8. Pattern ops (6 on guitar bar new_bar beat 0..1)
        for pid_op, payload in [
            ("pick_stroke_pattern", {"op": "pick_stroke_pattern", "pattern": ["down", "up"]}),
            ("pick_stroke_default_pattern", {"op": "pick_stroke_default_pattern", "mode": "alternate", "beat_count": 2}),
            ("arpeggio_pattern", {"op": "arpeggio_pattern", "pattern": ["up", "down"]}),
            ("brush_pattern", {"op": "brush_pattern", "pattern": ["down", "up"]}),
            ("golpe_pattern", {"op": "golpe_pattern", "pattern": ["thumb", "finger"]}),
            ("wah_pattern", {"op": "wah_pattern", "pattern": ["closed", "opened"]}),
        ]:
            ed = dict(payload, track=g_tr, staff=1, bar=new_bar, voice=1, beat=0)
            ep, rp = apply(f"tb-{pid_op}", scope_g, [ed])
            check(f"pattern_{pid_op}", (not ep) and rp.get("ok") is True,
                  f"err={rp.get('error')} code={rp.get('code')} detail={rp.get('detail')}")
            refresh_rev()

        # 9. Bass attack pattern on bass track
        err_sb, sbr = apply(
            "tb-setup-bass",
            {"tracks": [b_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]},
            [
                {"op": "add_note", "track": b_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "stringNumber": 4, "fret": 0},
                {"op": "add_note", "track": b_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "stringNumber": 4, "fret": 3},
            ],
            structure_ops=[
                {"op": "create_beat", "track": b_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 0, "rhythm": "quarter"},
                {"op": "create_beat", "track": b_tr, "staff": 1, "bar": new_bar, "voice": 1, "beat": 1, "rhythm": "quarter"},
            ],
            undo_policy="two_phase",
        )
        if err_sb or not sbr.get("ok"):
            check("setup_bass_bar", False, str(sbr))
        else:
            rev = sbr["new_revision"]
            scope_b = {"tracks": [b_tr], "bar_from": new_bar, "bar_to": new_bar, "staffs": [1], "voices": [1]}
            eb, rb = apply("tb-bass-attack-pat", scope_b, [
                {"op": "bass_attack_pattern", "track": b_tr, "staff": 1, "bar": new_bar, "voice": 1,
                 "beat": 0, "pattern": ["slap", "pop"]},
            ])
            check("pattern_bass_attack_pattern", (not eb) and rb.get("ok") is True,
                  f"err={rb.get('error')} code={rb.get('code')} detail={rb.get('detail')}")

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
