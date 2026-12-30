#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline unit tests for MCP Token Slimming 4-piece suite.

Covers:
  1. gp8_apply_edits response_mode='compact'|'full' (and failure passthrough)
  2. gp8_get_score_summary compact=True and gp8_read_bars fields + omit_defaults
  3. --compact-schema and --toolset core|full (tools/list slimming + tools/call passthrough)
  4. gp8_batch_runner.py compact default + automatic downgrade on older servers
"""
from __future__ import annotations

import copy
import json
import os
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
for _p in (
    os.path.join(ROOT, "mcp"),
    os.path.join(ROOT, "catalog"),
    os.path.join(ROOT, "skills", "gp8-transcription", "scripts"),
):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import gp8_mcp_server as S  # noqa: E402
import gp8_tool_schemas as SC  # noqa: E402
import gp8_batch_runner as BR  # noqa: E402
import patch_compiler as PC  # noqa: E402


def _tight_bytes(obj) -> int:
    return len(json.dumps(obj, ensure_ascii=False, separators=(",", ":")).encode("utf-8"))


def _parse_tool_result(rpc_resp: dict) -> tuple[dict, bool]:
    res = rpc_resp["result"]
    return json.loads(res["content"][0]["text"]), bool(res.get("isError"))


def _make_fat_apply_response(ok: bool = True) -> dict:
    if not ok:
        return {
            "ok": False,
            "cmd": "apply_edits",
            "error": "verification_failed",
            "detail": {"reason": "bar_duration_mismatch", "bar": 12},
            "rolled_back": True,
            "warnings": ["rollback_complete"],
        }
    return {
        "ok": True,
        "cmd": "apply_edits",
        "dll": "Gp8HandM25",
        "dllVersion": "m25-0.19.1",
        "documentId": "doc-1",
        "requestId": "req-1",
        "undoPolicy": "single_macro",
        "applied_count": 20,
        "noop_count": 0,
        "structure_applied": 0,
        "structure_ops_total": 0,
        "total_applied": 20,
        "before_revision": "rev3-aaa",
        "new_revision": "rev3-bbb",
        "revision_changed": True,
        "transaction_state": "committed",
        "undo_steps_added": 1,
        "undo_count": 5,
        "maximum_undo": 69,
        "undo_remaining": 64,
        "undo_low_warning": False,
        "redo_count": 0,
        "undo_available": True,
        "redo_available": False,
        "backup_id": "bk-1",
        "backup_level": "full_file",
        "backup_path": "D:/tmp/bk.gp",
        "backup_detail": {"size": 123456, "notes": "verbose" * 20},
        "cursor": {
            "captured": True,
            "restored": True,
            "matches_before": True,
            "effective_sound_matches": True,
            "before": {"track": 0, "bar": 1, "raw": "x" * 600},
            "after_writes": {"track": 0, "bar": 2, "raw": "y" * 600},
            "after_restore": {"track": 0, "bar": 1, "raw": "x" * 600},
        },
        "normalized_side_effects": {"filtered_empty_placeholder_beats_before": 0, "filtered_empty_placeholder_beats_after": 0},
        "before_after_diff": {
            "changeCount": 20,
            "totalChanges": 20,
            "truncated": False,
            "changes": [{"type": "note_field_changed", "bar": i, "old": 60, "new": 62, "pad": "z" * 200} for i in range(20)],
        },
        "readback": [{"bar": i, "beat": 0, "notes": [{"midi": 62, "pad": "r" * 200}]} for i in range(20)],
        "edit_results": [{"index": i, "op": "set_fret", "result": "ok", "pad": "e" * 150} for i in range(20)],
        "warnings": ["example_warning"],
    }


def _make_fat_summary_response(bar_count: int = 98) -> dict:
    master_bars = []
    for b in range(1, bar_count + 1):
        ts_num = 3 if b >= 50 else 4
        master_bars.append({
            "bar": b,
            "tripletFeel": "None",
            "tripletFeelRaw": 0,
            "tripletFeelPresent": False,
            "repeatStart": b == 17,
            "repeatEnd": False,
            "repeatCount": 0,
            "alternateEndingMask": 0,
            "alternateEndings": [],
            "directions": [],
            "tempo": {"value": 120, "unit": 2, "quarterTempo": 120.0},
            "tempoChangesInBar": [{"barIndex": b - 1, "value": 140}] if b == 60 else [],
            "timeSignature": {"numerator": ts_num, "denominator": 4, "text": f"{ts_num}/4", "isTernary": False, "quarterCount": ts_num},
            "keySignature": {"accidentalCount": 0, "isMajor": True, "mode": "major", "transposeAsSharps": True, "text": "C"},
            "section": {"present": b == 1, "letter": "A" if b == 1 else "", "text": "Intro" if b == 1 else ""},
            "hasAnacrusis": False,
            "hasFreeTime": False,
            "flagsOk": True,
        })
    return {
        "ok": True,
        "cmd": "score_summary",
        "dll": "Gp8HandM25",
        "dllVersion": "m25-0.19.1",
        "documentId": "doc-98",
        "revision": "rev3-98",
        "revisionAlgorithm": "fnv1a64-semantic-v3",
        "title": "Demo Song",
        "path": "D:/work/demo-v2.gp",
        "globalBarCount": bar_count,
        "staves": 2,
        "counts": {"tracks": 2, "staffBars": bar_count * 2, "beats": 800, "notes": 1200},
        "normalized_side_effects": {"filtered_empty_placeholder_beats": 0, "rule": "verbose rule text " * 20},
        "tempoOk": True,
        "tempoDetail": "ok",
        "tempoAutomations": [{"barIndex": 0, "value": 120}, {"barIndex": 59, "value": 140}],
        "masterBars": master_bars,
        "sections": [{"bar": 1, "letter": "A", "text": "Intro"}],
        "barDurationMismatch": {"count": 0, "issues": []},
        "tracks": [
            {
                "index": 0, "name": "Guitar", "rawName": "Guitar", "shortName": "Gtr",
                "color": {"ok": True, "r": 200, "g": 50, "b": 50},
                "icon": {"ok": True, "id": 1},
                "midi": {"ok": True, "port": 0, "primary": 0, "secondary": 1, "forceOneChannelPerString": False},
                "volume": 0.8, "pan": 0.5, "channelStripOk": True, "channelStrip": [0.5] * 10,
                "staffCount": 1, "staffBarCounts": [bar_count], "beatCount": 400, "noteCount": 600,
                "instrumentType": 0, "stringed": True, "tuningSupported": True, "stringCount": 6,
                "tunings": [{"staff": 1, "pitches": [64, 59, 55, 50, 45, 40]}],
                "tuning": {"staff": 1, "pitches": [64, 59, 55, 50, 45, 40]},
                "lyrics": {"lines": [{"line": 0, "text": ""}, {"line": 1, "text": ""}]},
            },
            {
                "index": 1, "name": "Vocals", "rawName": "Vocals", "shortName": "Vox",
                "color": {"ok": True, "r": 50, "g": 50, "b": 200},
                "icon": {"ok": True, "id": 2},
                "midi": {"ok": True, "port": 0, "primary": 2, "secondary": 3, "forceOneChannelPerString": False},
                "volume": 0.8, "pan": 0.5, "channelStripOk": True, "channelStrip": [0.5] * 10,
                "staffCount": 1, "staffBarCounts": [bar_count], "beatCount": 400, "noteCount": 600,
                "instrumentType": 1, "stringed": False, "tuningSupported": False, "stringCount": None,
                "tunings": [], "tuning": None,
                "lyrics": {"lines": [{"line": 0, "text": "La la la " * 40}]},
            },
        ],
        "unsupportedFields": ["a", "b", "c"] * 30,
        "conventions": {"bar": "1-based", "long_doc": "x" * 2000},
    }


def _make_fat_read_bars_response() -> dict:
    return {
        "ok": True,
        "cmd": "read_bars",
        "dll": "Gp8HandM25",
        "dllVersion": "m25-0.19.1",
        "documentId": "doc-1",
        "revision": "rev3-1",
        "trackIds": [0],
        "barFrom": 1,
        "barTo": 1,
        "globalBarCount": 10,
        "stringIndexBase": 0,
        "normalized_side_effects": {"filtered_empty_placeholder_beats": 0, "rule": "x" * 100},
        "tempoOk": True,
        "tempoDetail": "ok",
        "tempoAutomations": [{"barIndex": 0, "value": 120}],
        "sections": [],
        "bars": [{
            "track": 0, "staff": 1, "bar": 1, "exists": True, "empty": False,
            "tripletFeel": "None", "tripletFeelRaw": 0, "tripletFeelPresent": False,
            "repeatStart": False, "repeatEnd": False, "repeatCount": 0,
            "alternateEndingMask": 0, "alternateEndings": [], "directions": [],
            "tempo": {"value": 120, "unit": 2, "quarterTempo": 120.0},
            "tempoChangesInBar": [],
            "timeSignature": {"numerator": 4, "denominator": 4, "text": "4/4"},
            "keySignature": {"accidentalCount": 0, "isMajor": True, "text": "C"},
            "section": {"present": False, "letter": "", "text": ""},
            "hasAnacrusis": False, "hasFreeTime": False, "flagsOk": True,
            "barDurationMismatch": {"mismatch": False, "exempt": False, "voices": []},
            "voices": [
                {
                    "voice": 1,
                    "present": True,
                    "beats": [
                        {
                            "beat": 0,
                            "placeholder": False, "rest": False, "freeText": None,
                            "chordId": None, "chord": None,
                            "rhythm": "quarter", "rhythmRaw": 4, "dots": 0,
                            "tuplet": None, "secondaryTuplet": None, "duration": "1/4",
                            "dynamicRaw": 5, "ottaviaRaw": 0, "soundIndex": 0,
                            "legatoOrigin": False, "legatoDestination": False,
                            "dead": False, "deadSlapped": False,
                            "pickStroke": 0, "pickStroked": False,
                            "hasWhammyBar": False, "whammyValues": None,
                            "notes": [{
                                "index": 0, "midi": 40, "string": 0, "stringIndex": 0,
                                "stringNumber": 6, "fret": 0,
                                "tieOrigin": False, "tieDestination": False,
                                "velocity": 95, "relativeVelocity": 0, "accidental": 0,
                                "instrumentArticulation": None, "elementIndex": None,
                                "palmMuted": True, "dead": False,
                                "accentFlags": 0, "antiAccent": 0,
                                "bended": False, "bendType": 0, "bendTypeName": "None",
                                "slideFlags": 0, "slided": False, "vibrato": 0, "hasVibrato": False,
                                "letRing": False, "tapped": False,
                            }],
                        },
                        {
                            "beat": 1,
                            "placeholder": False, "rest": True, "freeText": None,
                            "chordId": None, "chord": None,
                            "rhythm": "quarter", "rhythmRaw": 4, "dots": 0,
                            "tuplet": None, "secondaryTuplet": None, "duration": "1/4",
                            "dynamicRaw": 5, "ottaviaRaw": 0, "soundIndex": 0,
                            "legatoOrigin": False, "legatoDestination": False,
                            "dead": False, "deadSlapped": False,
                            "pickStroke": 0, "pickStroked": False,
                            "hasWhammyBar": False, "whammyValues": None,
                            "notes": [],
                        },
                    ],
                },
                {"voice": 2, "present": False, "beats": []},
                {"voice": 3, "present": False, "beats": []},
                {"voice": 4, "present": False, "beats": []},
            ],
        }],
        "unsupportedFields": ["x"] * 20,
        "conventions": {"bar": "1-based", "pad": "c" * 2000},
    }


class TestTokenSlimmingMcp(unittest.TestCase):
    def tearDown(self):
        S.apply_server_profile(toolset="full", compact_schema=False)

    def test_apply_edits_compact_and_full_and_error_passthrough(self):
        base_args = {
            "document_id": "doc-1",
            "expected_revision": "rev3-aaa",
            "target_scope": {"tracks": [0], "bar_from": 1, "bar_to": 1},
            "request_id": "req-1",
            "edits": [{"op": "set_fret", "track": 0, "staff": 1, "bar": 1, "voice": 1, "beat": 0, "note": 0, "stringNumber": 6, "fret": 5}],
        }
        fat = _make_fat_apply_response(ok=True)
        with mock.patch.object(S, "_resolve_pid", return_value=1234), \
             mock.patch.object(S, "pipe_call", return_value=copy.deepcopy(fat)):
            # Default (full)
            r_full = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                   "params": {"name": "gp8_apply_edits", "arguments": dict(base_args)}})
            p_full, err_full = _parse_tool_result(r_full)
            self.assertFalse(err_full)
            self.assertIn("before_after_diff", p_full)
            self.assertIn("readback", p_full)
            self.assertIn("edit_results", p_full)

            # Compact
            r_cmp = S.handle_rpc({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                                  "params": {"name": "gp8_apply_edits",
                                             "arguments": {**base_args, "response_mode": "compact"}}})
            p_cmp, err_cmp = _parse_tool_result(r_cmp)
            self.assertFalse(err_cmp)
            self.assertEqual(p_cmp["response_mode"], "compact")
            self.assertEqual(p_cmp["new_revision"], "rev3-bbb")
            self.assertEqual(p_cmp["newRevision"], "rev3-bbb")
            self.assertEqual(p_cmp["undo_remaining"], 64)
            self.assertEqual(p_cmp["warnings"], ["example_warning"])
            self.assertEqual(p_cmp["diff_summary"]["changeCount"], 20)
            self.assertEqual(p_cmp["edit_results_count"], 20)
            self.assertTrue(p_cmp["cursor_summary"]["restored"])
            for dropped in ("before_after_diff", "readback", "edit_results", "cursor", "backup_detail"):
                self.assertNotIn(dropped, p_cmp)
            self.assertLess(_tight_bytes(p_cmp), _tight_bytes(p_full) * 0.15)

        # Error must NOT be stripped in compact mode
        err_fat = _make_fat_apply_response(ok=False)
        with mock.patch.object(S, "_resolve_pid", return_value=1234), \
             mock.patch.object(S, "pipe_call", return_value=copy.deepcopy(err_fat)):
            r_err = S.handle_rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                                  "params": {"name": "gp8_apply_edits",
                                             "arguments": {**base_args, "response_mode": "compact"}}})
            p_err, is_err = _parse_tool_result(r_err)
            self.assertTrue(is_err)
            self.assertEqual(p_err["error"], "verification_failed")
            self.assertEqual(p_err["detail"], {"reason": "bar_duration_mismatch", "bar": 12})

        # Invalid response_mode rejected with -32602
        r_bad = S.handle_rpc({"jsonrpc": "2.0", "id": 4, "method": "tools/call",
                              "params": {"name": "gp8_apply_edits",
                                         "arguments": {**base_args, "response_mode": "tiny"}}})
        self.assertEqual(r_bad["error"]["code"], -32602)

    def test_score_summary_compact_and_default(self):
        fat = _make_fat_summary_response(98)
        with mock.patch.object(S, "_resolve_pid", return_value=1234), \
             mock.patch.object(S, "pipe_call", return_value=copy.deepcopy(fat)):
            r_full = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                   "params": {"name": "gp8_get_score_summary", "arguments": {}}})
            p_full, _ = _parse_tool_result(r_full)
            self.assertEqual(len(p_full["masterBars"]), 98)
            self.assertIn("conventions", p_full)

            r_cmp = S.handle_rpc({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                                  "params": {"name": "gp8_get_score_summary", "arguments": {"compact": True}}})
            p_cmp, err = _parse_tool_result(r_cmp)
            self.assertFalse(err)
            self.assertTrue(p_cmp["compact"])
            self.assertEqual(p_cmp["documentId"], "doc-98")
            self.assertEqual(p_cmp["masterBarCount"], 98)
            self.assertNotIn("masterBars", p_cmp)
            self.assertNotIn("conventions", p_cmp)
            self.assertNotIn("unsupportedFields", p_cmp)
            # Only bar 1 (start+section), 17 (repeatStart), 50 (timeSig 3/4), 60 (tempoChange)
            change_bars = [c["bar"] for c in p_cmp["masterBarChanges"]]
            self.assertEqual(change_bars, [1, 17, 50, 60])
            self.assertEqual(p_cmp["tracks"][1]["lyricsLineCount"], 1)
            self.assertNotIn("lyrics", p_cmp["tracks"][1])
            self.assertLess(_tight_bytes(p_cmp), _tight_bytes(p_full) * 0.08)

        # Strict bool check
        r_bad = S.handle_rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                              "params": {"name": "gp8_get_score_summary", "arguments": {"compact": "yes"}}})
        self.assertEqual(r_bad["error"]["code"], -32602)

    def test_read_bars_fields_and_omit_defaults(self):
        fat = _make_fat_read_bars_response()
        with mock.patch.object(S, "_resolve_pid", return_value=1234), \
             mock.patch.object(S, "pipe_call", return_value=copy.deepcopy(fat)):
            r_full = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                   "params": {"name": "gp8_read_bars", "arguments": {"bar_from": 1, "bar_to": 1}}})
            p_full, _ = _parse_tool_result(r_full)
            self.assertEqual(len(p_full["bars"][0]["voices"]), 4)

            # fields + omit_defaults
            r_lean = S.handle_rpc({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                                   "params": {"name": "gp8_read_bars",
                                              "arguments": {"bar_from": 1, "bar_to": 1,
                                                            "fields": ["rhythm", "notes"],
                                                            "omit_defaults": True}}})
            p_lean, err = _parse_tool_result(r_lean)
            self.assertFalse(err)
            self.assertNotIn("conventions", p_lean)
            bar0 = p_lean["bars"][0]
            self.assertNotIn("tempo", bar0)
            self.assertEqual(len(bar0["voices"]), 1)  # empty voices 2..4 dropped
            beat0 = bar0["voices"][0]["beats"][0]
            self.assertEqual(beat0["beat"], 0)  # zero index kept!
            self.assertEqual(beat0["rhythm"], "quarter")
            self.assertNotIn("dots", beat0)  # default 0 omitted
            self.assertNotIn("pickStroke", beat0)  # effects excluded
            note0 = beat0["notes"][0]
            self.assertEqual(note0["index"], 0)
            self.assertEqual(note0["stringIndex"], 0)
            self.assertEqual(note0["fret"], 0)  # open string fret 0 kept!
            self.assertEqual(note0["stringNumber"], 6)
            self.assertTrue(note0["palmMuted"])
            self.assertNotIn("string", note0)  # legacy alias dropped
            self.assertNotIn("bended", note0)  # false default dropped
            beat1 = bar0["voices"][0]["beats"][1]
            self.assertTrue(beat1["rest"])
            self.assertNotIn("notes", beat1)  # empty notes dropped on rest
            self.assertLess(_tight_bytes(p_lean), _tight_bytes(p_full) * 0.25)

            # meta-only projection skips voices entirely
            r_meta = S.handle_rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                                   "params": {"name": "gp8_read_bars",
                                              "arguments": {"bar_from": 1, "bar_to": 1,
                                                            "fields": ["meta"], "omit_defaults": True}}})
            p_meta, _ = _parse_tool_result(r_meta)
            self.assertNotIn("voices", p_meta["bars"][0])
            self.assertIn("timeSignature", p_meta["bars"][0])

        # Invalid field name rejected
        r_bad = S.handle_rpc({"jsonrpc": "2.0", "id": 4, "method": "tools/call",
                              "params": {"name": "gp8_read_bars",
                                         "arguments": {"bar_from": 1, "bar_to": 1, "fields": ["bogus"]}}})
        self.assertEqual(r_bad["error"]["code"], -32602)

    def test_compact_schema_and_core_toolset_with_call_passthrough(self):
        full_before = _tight_bytes(SC.TOOLS)
        # 1. full + compact-schema
        S.apply_server_profile(toolset="full", compact_schema=True)
        resp_cf = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
        tools_cf = resp_cf["result"]["tools"]
        self.assertEqual(len(tools_cf), 39)
        self.assertLess(_tight_bytes(tools_cf), 22500)
        by_name = {t["name"]: t for t in tools_cf}
        self.assertLess(_tight_bytes(by_name["gp8_set_stylesheet"]), 560)
        self.assertLess(_tight_bytes(by_name["gp8_set_track_sound"]), 460)
        ae = by_name["gp8_apply_edits"]
        self.assertEqual(len(ae["inputSchema"]["properties"]["edits"]["items"]["properties"]["op"]["enum"]), 61)
        self.assertEqual(len(ae["inputSchema"]["properties"]["structure_ops"]["items"]["properties"]["op"]["enum"]), 8)

        # 2. core + compact-schema
        S.apply_server_profile(toolset="core", compact_schema=True)
        resp_cc = S.handle_rpc({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
        tools_cc = resp_cc["result"]["tools"]
        names_cc = {t["name"] for t in tools_cc}
        self.assertEqual(len(tools_cc), 20)
        self.assertEqual(names_cc, set(SC.CORE_TOOL_NAMES))
        self.assertLess(_tight_bytes(tools_cc), 13200)
        self.assertNotIn("gp8_list_effects", names_cc)

        # 3. Plan A: non-core tools remain callable via tools/call
        r_fx = S.handle_rpc({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                             "params": {"name": "gp8_list_effects", "arguments": {"query": "Reverb"}}})
        p_fx, err_fx = _parse_tool_result(r_fx)
        self.assertFalse(err_fx)
        self.assertTrue(p_fx.get("ok"))

        # 4. Source TOOLS never mutated
        self.assertEqual(_tight_bytes(SC.TOOLS), full_before)
        self.assertEqual(len(SC.TOOLS), 39)

    def test_discovery_catalog_and_effects_compact_mode(self):
        # 1. gp8_list_capabilities compact vs full
        r_lf = S.handle_rpc({"jsonrpc": "2.0", "id": 10, "method": "tools/call",
                             "params": {"name": "gp8_list_capabilities", "arguments": {}}})
        r_lc = S.handle_rpc({"jsonrpc": "2.0", "id": 11, "method": "tools/call",
                             "params": {"name": "gp8_list_capabilities", "arguments": {"compact": True}}})
        p_lf, err1 = _parse_tool_result(r_lf)
        p_lc, err2 = _parse_tool_result(r_lc)
        self.assertFalse(err1)
        self.assertFalse(err2)
        self.assertEqual(p_lf["count"], 70)
        self.assertEqual(p_lf["count"], p_lc["count"])
        self.assertLess(_tight_bytes(p_lc), _tight_bytes(p_lf) * 0.50)

        # 2. gp8_describe_capability compact drops duplicate nested capability object
        r_df = S.handle_rpc({"jsonrpc": "2.0", "id": 12, "method": "tools/call",
                             "params": {"name": "gp8_describe_capability", "arguments": {"id": "set_chord"}}})
        r_dc = S.handle_rpc({"jsonrpc": "2.0", "id": 13, "method": "tools/call",
                             "params": {"name": "gp8_describe_capability", "arguments": {"id": "set_chord", "compact": True}}})
        p_df, _ = _parse_tool_result(r_df)
        p_dc, err3 = _parse_tool_result(r_dc)
        self.assertFalse(err3)
        self.assertIn("capability", p_df)
        self.assertNotIn("capability", p_dc)
        self.assertEqual(p_dc["id"], "set_chord")
        self.assertTrue(p_dc["params"])
        self.assertLess(_tight_bytes(p_dc), _tight_bytes(p_df) * 0.45)

        # 3. gp8_list_effects & gp8_describe_effect compact
        r_ef = S.handle_rpc({"jsonrpc": "2.0", "id": 14, "method": "tools/call",
                             "params": {"name": "gp8_list_effects", "arguments": {}}})
        r_ec = S.handle_rpc({"jsonrpc": "2.0", "id": 15, "method": "tools/call",
                             "params": {"name": "gp8_list_effects", "arguments": {"compact": True}}})
        p_ef, _ = _parse_tool_result(r_ef)
        p_ec, err4 = _parse_tool_result(r_ec)
        self.assertFalse(err4)
        self.assertEqual(p_ef["total"], p_ec["total"])
        self.assertLess(_tight_bytes(p_ec), _tight_bytes(p_ef) * 0.55)

        r_edf = S.handle_rpc({"jsonrpc": "2.0", "id": 16, "method": "tools/call",
                              "params": {"name": "gp8_describe_effect", "arguments": {"effect_id": "M16_ChannelStrip"}}})
        r_edc = S.handle_rpc({"jsonrpc": "2.0", "id": 17, "method": "tools/call",
                              "params": {"name": "gp8_describe_effect", "arguments": {"effect_id": "M16_ChannelStrip", "compact": True}}})
        p_edf, _ = _parse_tool_result(r_edf)
        p_edc, err5 = _parse_tool_result(r_edc)
        self.assertFalse(err5)
        self.assertTrue(p_edc["quirks"])
        self.assertLess(_tight_bytes(p_edc), _tight_bytes(p_edf) * 0.65)

    def test_apply_edits_pipe_command_forwards_compact_option_and_summary_passthrough(self):
        base = {
            "document_id": "doc-1",
            "expected_revision": "rev3-aaa",
            "target_scope": {"tracks": [0], "bar_from": 1, "bar_to": 1},
            "request_id": "req-1",
            "edits": [{"op": "set_fret", "track": 0, "staff": 1, "bar": 1, "voice": 1, "beat": 0, "note": 0, "stringNumber": 6, "fret": 5}],
        }
        v_full = S._validate_arguments("gp8_apply_edits", dict(base))
        v_cmp = S._validate_arguments("gp8_apply_edits", {**base, "response_mode": "compact"})
        self.assertEqual(len(v_full["_pipe_command"].split()), 10)  # apply_edits + 9 args
        self.assertEqual(len(v_cmp["_pipe_command"].split()), 12)   # apply_edits + 9 args + "-" + opts
        self.assertTrue(v_cmp["_pipe_command"].endswith(" - response_mode=compact"))

        # Forward-compat: future v0.25 scalar fields like `capo` survive compact score_summary
        fat = _make_fat_summary_response(10)
        fat["tracks"][0]["capo"] = 2
        import gp8_handlers_score as HS
        cmp_sum = HS._compact_score_summary_payload(fat)
        self.assertEqual(cmp_sum["tracks"][0]["capo"], 2)

    def test_build_audit_slice_multi_staff_and_slim_beats(self):
        import zipfile
        import build_audit_slice as BAS
        gpif = """<?xml version="1.0" encoding="utf-8"?>
<GPIF>
  <Tracks>
    <Track id="0"><Name>Piano</Name><Staves><Staff/><Staff/></Staves></Track>
    <Track id="1"><Name>Bass</Name><Staves><Staff/></Staves></Track>
  </Tracks>
  <MasterBars><MasterBar><Bars>10 11 12</Bars></MasterBar></MasterBars>
  <Bars>
    <Bar id="10"><Voices>100 -1 -1 -1</Voices></Bar>
    <Bar id="11"><Voices>101 -1 -1 -1</Voices></Bar>
    <Bar id="12"><Voices>102 -1 -1 -1</Voices></Bar>
  </Bars>
  <Voices>
    <Voice id="100"><Beats>200 201</Beats></Voice>
    <Voice id="101"><Beats>202</Beats></Voice>
    <Voice id="102"><Beats>203</Beats></Voice>
  </Voices>
  <Beats>
    <Beat id="200"><Rhythm ref="300"/><Notes>400</Notes></Beat>
    <Beat id="201"><Rhythm ref="300"/></Beat>
    <Beat id="202"><Rhythm ref="300"/><Notes>401</Notes></Beat>
    <Beat id="203"><Rhythm ref="300"/><Notes>402</Notes></Beat>
  </Beats>
  <Rhythms><Rhythm id="300"><NoteValue>Quarter</NoteValue></Rhythm></Rhythms>
  <Notes>
    <Note id="400"><Tie origin="false" destination="false"/><Properties><Property name="Midi"><Number>60</Number></Property></Properties></Note>
    <Note id="401"><Tie origin="true" destination="false"/><Properties><Property name="Midi"><Number>48</Number></Property></Properties></Note>
    <Note id="402"><Properties><Property name="Midi"><Number>40</Number></Property></Properties></Note>
  </Notes>
</GPIF>"""
        with tempfile.TemporaryDirectory() as td:
            gp = Path(td) / "grand.gp"
            with zipfile.ZipFile(gp, "w") as zf:
                zf.writestr("Content/score.gpif", gpif)
            # Piano staff 1 (treble) -> bar id 10, beat 0 has midi 60 (no redundant rest=False or tie=false/false), beat 1 is rest=True
            s1 = BAS._extract_gp_bars(gp, 0, 1, 1, staff_no=1)
            b0 = s1["bars"][0]["voices"][0]["beats"][0]
            b1 = s1["bars"][0]["voices"][0]["beats"][1]
            self.assertNotIn("rest", b0)
            self.assertNotIn("tie", b0["notes"][0])
            self.assertEqual(b0["notes"][0]["midi"], 60)
            self.assertTrue(b1["rest"])
            # Piano staff 2 (bass clef) -> bar id 11, midi 48, tie='origin'
            s2 = BAS._extract_gp_bars(gp, 0, 1, 1, staff_no=2)
            self.assertEqual(s2["staff"], 2)
            self.assertEqual(s2["bars"][0]["voices"][0]["beats"][0]["notes"][0]["midi"], 48)
            self.assertEqual(s2["bars"][0]["voices"][0]["beats"][0]["notes"][0]["tie"], "origin")
            # Bass track 1 -> bar id 12 (offset by Piano's 2 staves!) -> midi 40
            sb = BAS._extract_gp_bars(gp, 1, 1, 1, staff_no=1)
            self.assertEqual(sb["bars"][0]["voices"][0]["beats"][0]["notes"][0]["midi"], 40)


class TestBatchRunnerCompactFallback(unittest.TestCase):
    def _run_with_mock_server(self, *, reject_compact_args: bool):
        recorded: list[tuple[str, dict]] = []

        class _H(BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                pass

            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                msg = json.loads(self.rfile.read(length).decode("utf-8"))
                method = msg.get("method")
                mid = msg.get("id")
                if method == "initialize":
                    resp = {"jsonrpc": "2.0", "id": mid, "result": {"protocolVersion": "2025-06-18"}}
                elif method and method.startswith("notifications/"):
                    self.send_response(202)
                    self.end_headers()
                    return
                elif method == "tools/call":
                    name = msg["params"]["name"]
                    args = msg["params"].get("arguments") or {}
                    recorded.append((name, copy.deepcopy(args)))
                    if reject_compact_args and name == "gp8_get_score_summary" and "compact" in args:
                        resp = {"jsonrpc": "2.0", "id": mid,
                                "error": {"code": -32602, "message": "Invalid params: unknown argument(s) for gp8_get_score_summary: compact"}}
                    elif reject_compact_args and name == "gp8_apply_edits" and "response_mode" in args:
                        resp = {"jsonrpc": "2.0", "id": mid,
                                "error": {"code": -32602, "message": "Invalid params: unknown argument(s) for gp8_apply_edits: response_mode"}}
                    elif name == "gp8_get_score_summary":
                        payload = {"ok": True, "documentId": "doc-1", "revision": "rev-0"}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": False, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                    elif name == "gp8_get_document_state":
                        payload = {"ok": True, "documentId": "doc-1", "revision": "rev-0", "openedFilePath": "D:/work/copy.gp"}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": False, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                    elif name == "gp8_stack_state":
                        payload = {"ok": True, "undo_remaining": 60}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": False, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                    elif name == "gp8_apply_edits":
                        payload = {"ok": True, "new_revision": "rev-1", "undo_remaining": 59}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": False, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                    elif name == "gp8_save":
                        payload = {"ok": True}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": False, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                    else:
                        payload = {"ok": False, "error": f"unexpected {name}"}
                        resp = {"jsonrpc": "2.0", "id": mid, "result": {"isError": True, "content": [{"type": "text", "text": json.dumps(payload)}]}}
                else:
                    resp = {"jsonrpc": "2.0", "id": mid, "result": {}}
                raw = json.dumps(resp).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

        srv = HTTPServer(("127.0.0.1", 0), _H)
        port = srv.server_address[1]
        th = threading.Thread(target=srv.serve_forever, daemon=True)
        th.start()
        try:
            with tempfile.TemporaryDirectory() as td:
                tdp = Path(td)
                pfile = tdp / "patches.json"
                pfile.write_text(json.dumps({
                    "schema": PC.COMPACT_SCHEMA_ID,
                    "defaults": {"staff": 1, "voice": 1},
                    "tracks": {"0": {"1": [["set_fret", 0, 6, 3]]}},
                }), encoding="utf-8")
                plan = PC.compile_plan([pfile], emit_static_checkpoints=False)
                plan_path = tdp / "plan.json"
                plan_path.write_text(json.dumps(plan), encoding="utf-8")
                rc, report = BR.run_plan(
                    plan_path=plan_path,
                    url=f"http://127.0.0.1:{port}/mcp",
                    journal_path=tdp / "run.journal.jsonl",
                )
        finally:
            srv.shutdown()
            srv.server_close()
        return rc, report, recorded

    def test_runner_defaults_to_compact(self):
        rc, report, calls = self._run_with_mock_server(reject_compact_args=False)
        self.assertEqual(rc, 0, report)
        summary_calls = [a for n, a in calls if n == "gp8_get_score_summary"]
        apply_calls = [a for n, a in calls if n == "gp8_apply_edits"]
        self.assertTrue(summary_calls[0].get("compact"))
        self.assertEqual(apply_calls[0].get("response_mode"), "compact")

    def test_runner_auto_downgrades_on_legacy_server(self):
        rc, report, calls = self._run_with_mock_server(reject_compact_args=True)
        self.assertEqual(rc, 0, report)
        summary_calls = [a for n, a in calls if n == "gp8_get_score_summary"]
        apply_calls = [a for n, a in calls if n == "gp8_apply_edits"]
        # First summary tried compact=True, failed -32602, retried without compact,
        # and remembered use_compact=False so apply_edits skipped response_mode immediately.
        self.assertEqual(len(summary_calls), 2)
        self.assertTrue(summary_calls[0].get("compact"))
        self.assertNotIn("compact", summary_calls[1])
        self.assertEqual(len(apply_calls), 1)
        self.assertNotIn("response_mode", apply_calls[0])


if __name__ == "__main__":
    unittest.main(verbosity=2)
