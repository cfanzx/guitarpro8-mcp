#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline checks for slimming step 2A (MCP modular split + schema slimming).

Run: python tests/unit/test_step2_split.py
No GP8, no pipe, no PowerShell.
"""
from __future__ import annotations

import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
for _p in (os.path.join(ROOT, "mcp"), os.path.join(ROOT, "catalog")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import gp8_mcp_server as S  # noqa: E402
import gp8_transport as T  # noqa: E402
import gp8_lifecycle as L  # noqa: E402
import gp8_tool_schemas as SC  # noqa: E402
import gp8_handlers_score as HS  # noqa: E402
import gp8_handlers_mix_ui as HM  # noqa: E402

EXPECTED_NAMES = {
    "gp8_get_score_summary", "gp8_read_bars", "gp8_get_changes", "gp8_ping",
    "gp8_list_windows", "gp8_dump_actions", "gp8_dump_tree", "gp8_status",
    "gp8_stack_state", "gp8_get_cursor_state", "gp8_version_gate", "gp8_get_document_state",
    "gp8_apply_edits", "gp8_undo", "gp8_redo", "gp8_backup", "gp8_attach", "gp8_open",
    "gp8_reopen", "gp8_channelstrip_parameter", "gp8_effect_parameter",
    "gp8_master_volume_pan", "gp8_effect_bypass", "gp8_set_track_meta", "gp8_save",
    "gp8_get_ui_state", "gp8_set_track_visibility", "gp8_set_track_playback_state",
    "gp8_transport_control", "gp8_set_view_zoom", "gp8_set_stylesheet", "gp8_add_track", "gp8_list_capabilities",
    "gp8_describe_capability", "gp8_list_effects", "gp8_describe_effect",
    "gp8_list_soundbanks", "gp8_set_track_sound", "gp8_export_wav",
}
BAC = {"before_tools": 71921, "before_apply_edits": 35817}


def _compact_len(obj) -> int:
    return len(json.dumps(obj, ensure_ascii=False, separators=(",", ":")).encode("utf-8"))


class Step2SplitTests(unittest.TestCase):
    def test_tools_list_has_all_39_tools(self):
        resp = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
        tools = resp["result"]["tools"]
        names = [t["name"] for t in tools]
        self.assertEqual(len(names), 39)
        self.assertEqual(len(set(names)), 39)
        self.assertEqual(set(names), EXPECTED_NAMES)
        for t in tools:
            self.assertIn("inputSchema", t)
            self.assertIn("annotations", t)
            self.assertIn("readOnlyHint", t["annotations"])

    def test_schema_bytes_reduced_with_constraints_preserved(self):
        resp = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
        tools = resp["result"]["tools"]
        total = _compact_len(tools)
        ae = next(t for t in tools if t["name"] == "gp8_apply_edits")
        ae_bytes = _compact_len(ae)
        print("tools/list bytes: before=%d after=%d (%.1f%% smaller); gp8_apply_edits: before=%d after=%d (%.1f%% smaller)"
              % (BAC["before_tools"], total, (1 - total / BAC["before_tools"]) * 100,
                 BAC["before_apply_edits"], ae_bytes, (1 - ae_bytes / BAC["before_apply_edits"]) * 100))
        self.assertLess(total, BAC["before_tools"])
        self.assertLess(ae_bytes, BAC["before_apply_edits"])
        # meaningful compaction while keeping all ops/constraints
        self.assertLess(ae_bytes, int(BAC["before_apply_edits"] * 0.7))
        props = ae["inputSchema"]["properties"]
        edit_props = props["edits"]["items"]["properties"]
        self.assertEqual(len(edit_props["op"]["enum"]), 61)
        self.assertEqual(len(props["structure_ops"]["items"]["properties"]["op"]["enum"]), 8)
        # danger hints / key constraints preserved
        for phrase in ("existing notes are never cleared", "auto-generate notes", "voice 1 only",
                       "overwrite_notes", "rejected", "gp8_list_capabilities", "gp8_describe_capability"):
            self.assertIn(phrase, ae["description"] + " " + edit_props["diagram"]["description"].lower()
                          + " " + edit_props["overwrite_notes"]["description"].lower(),
                          phrase)
        # schema structure keys survived
        for k in ("target_scope", "structure_ops", "edits", "undo_policy", "protect", "request_id"):
            self.assertIn(k, props)

    def test_entry_exports_match_authoritative_modules(self):
        self.assertIs(S.TOOLS, SC.TOOLS)
        self.assertIs(S.SERVER_INSTRUCTIONS, SC.SERVER_INSTRUCTIONS)
        self.assertEqual(S._EDIT_OP_MAP, SC._EDIT_OP_MAP)
        self.assertEqual(S._EDIT_ALLOWED_KEYS, SC._EDIT_ALLOWED_KEYS)
        self.assertEqual(S._STRUCT_ALLOWED_KEYS, SC._STRUCT_ALLOWED_KEYS)
        self.assertEqual(S._RHYTHM_NAMES, SC._RHYTHM_NAMES)
        self.assertEqual(S._ALLOWED_ARGS, SC._ALLOWED_ARGS)
        self.assertIs(S._require_strict_bool, L._require_strict_bool)
        self.assertIs(S._p0b_doc_flow, L._p0b_doc_flow)
        self.assertIs(S._validate_arguments, HS._validate_arguments)
        self.assertIs(S._automation_guard, HM._automation_guard)
        self.assertTrue(hasattr(T, "Gp8PipeClient"))

    def test_all_tools_routed(self):
        allowed = set(S._ALLOWED_ARGS)
        routed = (set(S.SCORE_TOOL_NAMES) | set(S.MIX_UI_TOOL_NAMES)
                  | {"gp8_attach", "gp8_open", "gp8_reopen"}
                  | set(S._catalog_mcp.CATALOG_TOOL_NAMES)
                  | set(S._effects_catalog.EFFECTS_TOOL_NAMES))
        self.assertEqual(allowed, routed)
        self.assertEqual({t["name"] for t in S.TOOLS}, allowed)
        self.assertEqual(set(S.SCORE_TOOL_NAMES) & set(S.MIX_UI_TOOL_NAMES), set())

    def test_instructions_still_clean(self):
        instr = S.SERVER_INSTRUCTIONS
        self.assertIn("39 tools, 70 implemented capabilities", instr)
        self.assertNotIn("m25-0.8.0", instr)
        self.assertIn("m25-0.19.3", instr)
        self.assertIn("set_chord", instr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
