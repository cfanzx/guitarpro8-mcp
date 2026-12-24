#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_effects_catalog.py - unit tests for the AMOverloud effects catalog (no GP8).

Run: python test_effects_catalog.py   (also unittest-discoverable)
Covers: 71-effect / 336-parameter totals, category filter, keyword search,
A01_ComboTop30 / M03_StudioReverbRoomStudioA / M16_ChannelStrip / I01_VolumeAndPan,
unknown-id structured error + candidates, and the MCP server's tool list /
dispatch logic for gp8_list_effects and gp8_describe_effect (offline, no pipe,
no port 53125-53131).
"""
from __future__ import annotations

import importlib.util
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import gp8_effects_catalog as E  # noqa: E402

SERVER_FILE = os.path.join(os.path.dirname(HERE), "mcp", "gp8_mcp_server.py")

PARAM_FIELDS = (
    "index", "name", "default", "min", "max", "unit", "type",
    "value_kind", "range", "display_min", "display_max", "description",
)
LIST_FIELDS = ("id", "name", "category", "type", "parameter_count", "default_preset")


class EffectsCatalogTotalsTests(unittest.TestCase):
    def test_totals_71_effects_336_parameters(self):
        res = E.list_effects()
        self.assertTrue(res["ok"])
        self.assertEqual(res["total"], 71)
        self.assertEqual(res["total_in_catalog"], 71)
        self.assertEqual(res["total_parameters"], 336)
        self.assertEqual(len(res["effects"]), 71)

    def test_list_item_shape(self):
        res = E.list_effects()
        for item in res["effects"]:
            for key in LIST_FIELDS:
                self.assertIn(key, item)
            self.assertIsInstance(item["parameter_count"], int)
            self.assertIsInstance(item["id"], str)

    def test_categories_summary(self):
        res = E.list_effects()
        cats = res["categories"]
        self.assertEqual(cats.get("Guitar Amp"), 11)
        self.assertEqual(cats.get("Reverb"), 6)
        self.assertEqual(len(cats), 15)
        self.assertEqual(sum(cats.values()), 71)

    def test_category_filter(self):
        res = E.list_effects(category="Reverb")
        self.assertEqual(res["total"], 6)
        self.assertEqual(len(res["effects"]), 6)
        for item in res["effects"]:
            self.assertEqual(item["category"], "Reverb")

    def test_query_search_case_insensitive(self):
        res = E.list_effects(query="TOP")
        ids = [e["id"] for e in res["effects"]]
        self.assertIn("A01_ComboTop30", ids)
        res2 = E.list_effects(query="studio")
        ids2 = [e["id"] for e in res2["effects"]]
        self.assertIn("M03_StudioReverbRoomStudioA", ids2)

    def test_query_matches_description(self):
        # "réverb" is a substring of French descriptions; search should match description too.
        res = E.list_effects(query="réverb")
        self.assertGreaterEqual(res["total"], 1)

    def test_category_and_query_combined(self):
        res = E.list_effects(category="Reverb", query="room")
        ids = [e["id"] for e in res["effects"]]
        self.assertEqual(res["total"], 2)
        self.assertIn("M03_StudioReverbRoomStudioA", ids)
        self.assertIn("M04_StudioReverbRoomAmbience", ids)
        for item in res["effects"]:
            self.assertEqual(item["category"], "Reverb")


class DescribeEffectTests(unittest.TestCase):
    def test_describe_a01(self):
        d = E.describe_effect("A01_ComboTop30")
        self.assertTrue(d["ok"])
        self.assertEqual(d["id"], "A01_ComboTop30")
        self.assertEqual(d["name"], "Top-30")
        self.assertEqual(d["category"], "Guitar Amp")
        self.assertEqual(d["type"], "Combo")
        self.assertEqual(d["parameter_count"], 8)
        self.assertEqual(d["preset_count"], 5)
        self.assertEqual(len(d["parameters"]), 8)
        self.assertIn("default_preset", d)
        for p in d["parameters"]:
            for key in PARAM_FIELDS:
                self.assertIn(key, p)

    def test_describe_m03(self):
        d = E.describe_effect("M03_StudioReverbRoomStudioA")
        self.assertTrue(d["ok"])
        self.assertEqual(d["name"], "Studio")
        self.assertEqual(d["category"], "Reverb")
        self.assertEqual(d["parameter_count"], 5)
        self.assertEqual(len(d["parameters"]), 5)

    def test_describe_m16_quirk(self):
        d = E.describe_effect("M16_ChannelStrip")
        self.assertTrue(d["ok"])
        self.assertEqual(d["parameter_count"], 14)
        self.assertIsInstance(d["quirks"], list)
        self.assertTrue(any("gp8_channelstrip_parameter" in q for q in d["quirks"]))
        self.assertTrue(any("16" in q and "0..15" in q for q in d["quirks"]))

    def test_describe_i01_quirk(self):
        d = E.describe_effect("I01_VolumeAndPan")
        self.assertTrue(d["ok"])
        self.assertEqual(d["parameter_count"], 2)
        self.assertTrue(any("I01_VolumeAndPan" in q for q in d["quirks"]))
        self.assertTrue(any("I00" in q for q in d["quirks"]))

    def test_unknown_id_structured_error_with_candidates(self):
        d = E.describe_effect("A01_ComboTop3")
        self.assertFalse(d["ok"])
        self.assertEqual(d["error"], "unknown_effect")
        self.assertIn("candidates", d)
        self.assertIn("A01_ComboTop30", d["candidates"])

    def test_unknown_id_no_candidates(self):
        d = E.describe_effect("ZZZ_NoSuchEffect")
        self.assertFalse(d["ok"])
        self.assertEqual(d["error"], "unknown_effect")
        self.assertEqual(d["candidates"], [])

    def test_empty_id_structured_error(self):
        d = E.describe_effect("")
        self.assertFalse(d["ok"])
        self.assertEqual(d["error"], "invalid_effect_id")


class EffectsMcpIntegrationTests(unittest.TestCase):
    def test_tool_definitions(self):
        self.assertEqual(E.EFFECTS_TOOL_NAMES,
                         ("gp8_list_effects", "gp8_describe_effect"))
        names = [t["name"] for t in E.EFFECTS_TOOLS]
        self.assertEqual(names, list(E.EFFECTS_TOOL_NAMES))
        for t in E.EFFECTS_TOOLS:
            self.assertEqual(t["inputSchema"].get("additionalProperties"), False)
        desc = next(t for t in E.EFFECTS_TOOLS if t["name"] == "gp8_describe_effect")
        self.assertEqual(desc["inputSchema"]["required"], ["effect_id"])

    def test_validate_tool_args(self):
        self.assertIsNone(E.validate_effects_tool_args("gp8_list_effects", {}))
        self.assertIsNone(E.validate_effects_tool_args(
            "gp8_list_effects", {"category": "Reverb", "query": "rooms"}))
        self.assertIsNotNone(E.validate_effects_tool_args("gp8_list_effects", {"pid": 1}))
        self.assertIsNotNone(E.validate_effects_tool_args("gp8_list_effects", {"category": 1}))
        self.assertIsNone(E.validate_effects_tool_args(
            "gp8_describe_effect", {"effect_id": "A01_ComboTop30"}))
        self.assertIsNotNone(E.validate_effects_tool_args("gp8_describe_effect", {}))
        self.assertIsNotNone(E.validate_effects_tool_args("gp8_describe_effect", {"effect_id": ""}))
        self.assertIsNotNone(E.validate_effects_tool_args("gp8_unknown_tool", {}))

    def test_call_effects_tool(self):
        res = E.call_effects_tool("gp8_list_effects", {"category": "Reverb"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["tool"], "gp8_list_effects")
        self.assertEqual(res["total"], 6)
        res = E.call_effects_tool("gp8_describe_effect", {"effect_id": "M16_ChannelStrip"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["tool"], "gp8_describe_effect")
        self.assertEqual(res["id"], "M16_ChannelStrip")
        bad = E.call_effects_tool("gp8_describe_effect", {"effect_id": "no_such"})
        self.assertFalse(bad["ok"])
        self.assertEqual(bad["error"], "unknown_effect")
        self.assertIn("candidates", bad)


def _load_server():
    if not os.path.isfile(SERVER_FILE):
        return None
    try:
        spec = importlib.util.spec_from_file_location("gp8_server_for_effects_test", SERVER_FILE)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod
    except Exception:  # noqa: BLE001
        return None


class ServerEffectsToolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = _load_server()
        if cls.srv is None:
            raise unittest.SkipTest("gp8_mcp_server.py not importable; server tests skipped")

    def test_tools_registered_and_readonly(self):
        by_name = {t["name"]: t for t in self.srv.TOOLS}
        self.assertIn("gp8_list_effects", by_name)
        self.assertIn("gp8_describe_effect", by_name)
        for name in ("gp8_list_effects", "gp8_describe_effect"):
            ann = by_name[name].get("annotations", {})
            self.assertTrue(ann.get("readOnlyHint"), name)
            self.assertFalse(ann.get("destructiveHint", True), name)

    def test_tool_count_38(self):
        self.assertEqual(len(self.srv.TOOLS), 38)

    def test_server_version_024(self):
        self.assertEqual(self.srv.SERVER_VERSION, "0.24.0")

    def test_dispatch_list_effects(self):
        res = self.srv.tool_call("gp8_list_effects", {"category": "Reverb"})
        self.assertFalse(res["isError"])
        payload = json.loads(res["content"][0]["text"])
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["tool"], "gp8_list_effects")
        self.assertEqual(payload["total"], 6)

    def test_dispatch_describe_effect(self):
        res = self.srv.tool_call("gp8_describe_effect", {"effect_id": "I01_VolumeAndPan"})
        self.assertFalse(res["isError"])
        payload = json.loads(res["content"][0]["text"])
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["id"], "I01_VolumeAndPan")
        self.assertTrue(any("I00" in q for q in payload["quirks"]))

    def test_dispatch_describe_unknown_is_error(self):
        res = self.srv.tool_call("gp8_describe_effect", {"effect_id": "NOPE_1"})
        self.assertTrue(res["isError"])
        payload = json.loads(res["content"][0]["text"])
        self.assertFalse(payload["ok"])
        self.assertEqual(payload["error"], "unknown_effect")

    def test_dispatch_invalid_arg_raises_rpc(self):
        with self.assertRaises(Exception):
            self.srv.tool_call("gp8_list_effects", {"bogus": 1})


if __name__ == "__main__":
    unittest.main(verbosity=2)
