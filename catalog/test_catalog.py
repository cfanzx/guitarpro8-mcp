#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_catalog.py - unit tests for the GP8 capability catalog v1 (no GP8 required).

Run: python test_catalog.py   (also unittest-discoverable)
Covers registry queries, describe, per-capability examples + negative verify_args
cases, whole-request op registration validation, and the MCP integration module.
Optional ServerParityTests cross-check verify_args against the MCP server's own
_build_apply_edits_args when the server file is importable (no GP8 contact).
"""
from __future__ import annotations

import copy
import importlib.util
import json
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import gp8_catalog as C  # noqa: E402
import gp8_catalog_mcp as M  # noqa: E402
import check_catalog  # noqa: E402

SERVER_FILE = os.path.join(os.path.dirname(HERE), "mcp", "gp8_mcp_server.py")
LOC = {"track": 0, "staff": 1, "bar": 19, "voice": 1, "beat": 0}


def _loc(**kw):
    d = dict(LOC)
    d.update(kw)
    return d


# Negative cases shared by the per-capability contract tests and the optional
# server-parity test: (args, expected verify_args error code).
INVALID = {
    "set_fret": [
        ({**LOC, "op": "set_fret", "note": 0, "stringNumber": 5}, "required"),
        ({**LOC, "op": "set_fret", "note": 0, "stringNumber": 5, "fret": 49}, "out_of_range"),
        ({**LOC, "op": "set_fret", "note": -1, "stringNumber": 5, "fret": 7}, "out_of_range"),
        ({**LOC, "op": "set_fret", "note": 0, "stringNumber": 5, "string": 4, "fret": 7}, "one_of_conflict"),
        ({**LOC, "op": "set_fret", "note": 0, "stringNumber": 65, "fret": 7}, "out_of_range"),
        ({**LOC, "op": "set_fret", "note": 0, "stringNumber": 5, "fret": 7, "velocity": 100}, "unknown_field"),
        ({**LOC, "op": "set_note", "note": 0, "stringNumber": 5, "fret": 7}, "op_mismatch"),
    ],
    "set_note": [
        ({**LOC, "op": "set_note", "stringNumber": 5, "fret": 5}, "required"),
        ({**LOC, "op": "set_note", "note": 0, "stringNumber": 5, "fret": 49}, "out_of_range"),
        ({**LOC, "op": "set_note", "note": 0, "stringNumber": 5, "string": 4, "fret": 5}, "one_of_conflict"),
        ({**LOC, "op": "set_note", "note": -1, "stringNumber": 5, "fret": 5}, "out_of_range"),
        ({**LOC, "op": "set_note", "note": 0, "fret": 5}, "one_of_required"),
    ],
    "add_note": [
        ({**LOC, "op": "add_note", "note": 0, "stringNumber": 5, "fret": 5}, "invalid_enum"),
        ({**LOC, "op": "add_note", "note": -2, "stringNumber": 5, "fret": 5}, "invalid_enum"),
        ({**LOC, "op": "add_note", "fret": 5}, "one_of_required"),
        ({**LOC, "op": "add_note", "stringNumber": 5}, "required"),
        ({**LOC, "op": "add_note", "stringNumber": 5, "fret": 5, "midi": 60}, "unknown_field"),
    ],
    "delete_note": [
        ({**LOC, "op": "delete_note", "stringNumber": 5, "fret": 5}, "required"),
        ({**LOC, "op": "delete_note", "note": 0, "fret": 5}, "one_of_required"),
        ({**LOC, "op": "delete_note", "note": 0, "stringNumber": 5}, "required"),
        ({**LOC, "op": "delete_note", "note": "0", "stringNumber": 5, "fret": 5}, "invalid_type"),
        ({**LOC, "op": "delete_note", "note": 0, "string": 33, "fret": 5}, "out_of_range"),
    ],
    "replace_note": [
        ({**LOC, "op": "replace_note", "stringNumber": 5, "fret": 5}, "required"),
        ({**LOC, "op": "replace_note", "note": 0, "stringNumber": 5}, "required"),
        ({**LOC, "op": "replace_note", "note": 0, "fret": 5}, "one_of_required"),
        ({**LOC, "op": "replace_note", "note": -1, "stringNumber": 5, "fret": 5}, "out_of_range"),
    ],
    "set_rhythm": [
        ({**LOC, "op": "set_rhythm"}, "required"),
        ({**LOC, "op": "set_rhythm", "rhythm": "triplet"}, "invalid_enum"),
        ({**LOC, "op": "set_rhythm", "rhythm": "eighth", "midi": 60}, "unknown_field"),
        ({**LOC, "op": "set_rhythm", "rhythm": 8}, "invalid_type"),
    ],
    "set_dots": [
        ({**LOC, "op": "set_dots"}, "required"),
        ({**LOC, "op": "set_dots", "dots": 4}, "out_of_range"),
        ({**LOC, "op": "set_dots", "dots": -1}, "out_of_range"),
        ({**LOC, "op": "set_dots", "dots": 1, "articulation": 0}, "unknown_field"),
    ],
    "add_drum": [
        ({**LOC, "op": "add_drum"}, "required"),
        ({**LOC, "op": "add_drum", "midi": 128}, "out_of_range"),
        ({**LOC, "op": "add_drum", "midi": 36, "articulation": -2}, "out_of_range"),
        ({**LOC, "op": "add_drum", "midi": 36, "articulation": 10001}, "out_of_range"),
        ({**LOC, "op": "add_drum", "midi": 36, "stringNumber": 5}, "unknown_field"),
        ({**LOC, "op": "add_drum", "midi": 36, "accidental": 1}, "unknown_field"),
        ({**LOC, "op": "add_drum", "midi": 36, "fret": 0}, "unknown_field"),
    ],
    "clear_beat": [
        ({**LOC, "op": "clear_beat", "note": 0}, "unknown_field"),
        ({**LOC, "op": "clear_beat", "midi": 36}, "unknown_field"),
    ],
    "delete_drum": [
        ({**LOC, "op": "delete_drum"}, "required"),
        ({**LOC, "op": "delete_drum", "note": -1}, "out_of_range"),
        ({**LOC, "op": "delete_drum", "note": 0, "fret": 0}, "unknown_field"),
    ],
    "add_midi": [
        ({**LOC, "op": "add_midi"}, "required"),
        ({**LOC, "op": "add_midi", "midi": 128}, "out_of_range"),
        ({**LOC, "op": "add_midi", "midi": 60, "accidental": 3}, "out_of_range"),
        ({**LOC, "op": "add_midi", "midi": 60, "articulation": 0}, "unknown_field"),
        ({**LOC, "op": "add_midi", "midi": True}, "invalid_type"),
    ],
    "create_beat": [
        ({**LOC, "op": "create_beat"}, "required"),
        ({**LOC, "op": "create_beat", "rhythm": "triplet"}, "invalid_enum"),
        ({**LOC, "op": "create_beat", "rhythm": "whole", "dots": 4}, "out_of_range"),
        ({**LOC, "op": "create_beat", "rhythm": "whole", "midi": 36}, "unknown_field"),
        ({**LOC, "op": "create_beat", "rhythm": "whole", "beat": -1}, "out_of_range"),
        ({**LOC, "op": "create_beat", "rhythm": "whole", "staff": 0}, "out_of_range"),
    ],
    "remove_beat": [
        ({**LOC, "op": "remove_beat", "rhythm": "whole"}, "forbidden_field"),
        ({**LOC, "op": "remove_beat", "dots": 0}, "forbidden_field"),
        ({**LOC, "op": "remove_beat", "midi": 36}, "unknown_field"),
        ({**LOC, "op": "remove_beat", "beat": -1}, "out_of_range"),
    ],
}

# Entries accepted by both verify_args and the server transport but ignored by the DLL.
EXTRA_VALID = {
    "set_rhythm": [{**LOC, "op": "set_rhythm", "rhythm": "eighth", "note": 0, "string": 0, "fret": 0, "dots": 1}],
    "set_dots": [{**LOC, "op": "set_dots", "dots": 1, "note": 0, "stringNumber": 5, "fret": 0, "rhythm": "eighth"}],
    "set_fret": [{**LOC, "op": "set_fret", "note": 0, "stringNumber": 5, "fret": 7, "rhythm": "eighth", "dots": 0}],
}


class RegistryTests(unittest.TestCase):
    def test_registry_meta_and_ids(self):
        info = C.catalog_info()
        self.assertEqual(info["schema_version"], "1.0")
        self.assertEqual(info["catalog_version"], "1.14.0")
        reg = C.load_registry()
        implemented = reg["capabilities"] + check_catalog.workflow_capabilities(reg)
        ids = [c["id"] for c in implemented]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(len(implemented), 70)
        self.assertEqual(len(reg["planned"]), 0)
        for c in implemented:
            self.assertTrue(c["implemented"])
            self.assertTrue(c["executable"])
            self.assertEqual(c["status"], "implemented")
            if c["binding"]["mcp_tool"] == "gp8_apply_edits":
                self.assertEqual(c["binding"]["op"], c["id"])
            else:
                self.assertEqual(c["binding"]["mcp_tool"], "gp8_" + c["id"])
                self.assertNotIn("array", c["binding"])
            self.assertTrue(c["tests"])
            self.assertTrue(c["examples"])
        for p in reg["planned"]:
            self.assertFalse(p["implemented"])
            self.assertFalse(p["executable"])
            self.assertIsNone(p["binding"])
            self.assertEqual(p["tests"], [])
            self.assertEqual(p["examples"], [])

    def test_list_default_only_implemented(self):
        # The v1 Python API lists only the entries accepted by gp8_apply_edits.
        res = C.list_capabilities()
        self.assertTrue(res["ok"])
        self.assertEqual(res["count"], len(C.load_registry()["capabilities"]))
        self.assertTrue(all(c["implemented"] is True and c["executable"] is True for c in res["capabilities"]))
        ids = [c["id"] for c in res["capabilities"]]
        self.assertIn("add_midi", ids)
        self.assertIn("bend", ids)
        self.assertIn("set_tuplet_group", ids)
        self.assertNotIn("seh", ids)

    def test_list_include_planned(self):
        res = C.list_capabilities(include_planned=True)
        op_count = len(C.load_registry()["capabilities"])
        self.assertEqual(res["count"], op_count)
        planned = [c for c in res["capabilities"] if c["implemented"] is False]
        self.assertEqual(len(planned), 0)
        self.assertTrue(all(c["executable"] is False for c in planned))
        self.assertEqual(C.list_capabilities(implemented_only=True)["count"], op_count)
        self.assertEqual(C.list_capabilities(implemented_only=False)["count"], op_count)

    def test_list_filters(self):
        note = C.list_capabilities({"category": "note"})
        self.assertEqual(note["count"], 6)
        beat_level = C.list_capabilities({"target_level": "beat"})
        self.assertEqual(sorted(c["id"] for c in beat_level["capabilities"]),
                         ["arpeggio", "arpeggio_pattern", "bass_attack_pattern", "beat_legato",
                          "brush", "brush_pattern", "clear_beat", "create_beat", "dead_slapped",
                          "fadding", "golpe", "golpe_pattern", "grace_notes", "pick_stroke",
                          "pick_stroke_default_pattern", "pick_stroke_pattern", "pop", "rasgueado",
                          "remove_beat", "set_chord", "set_dots", "set_dynamic", "set_free_text",
                          "set_rhythm", "set_tuplet_group", "slap", "slashed", "timer",
                          "tremolo_picking", "unset_chord", "wah", "wah_pattern", "whammy", "wide_vibrato"])
        drum = C.list_capabilities({"track_type": "drum"})
        self.assertIn("add_drum", [c["id"] for c in drum["capabilities"]])
        self.assertTrue(all("any" in c["applicable_track_types"] or "drum" in c["applicable_track_types"]
                            for c in drum["capabilities"]))
        guitar = C.list_capabilities({"track_type": "guitar"})
        self.assertEqual(guitar["count"], 67)
        self.assertNotIn("add_drum", [c["id"] for c in guitar["capabilities"]])
        q = C.list_capabilities({"query": "鼓"})
        self.assertIn("add_drum", [c["id"] for c in q["capabilities"]])
        planned_tech = C.list_capabilities({"category": "technique", "include_planned": True})
        self.assertEqual(planned_tech["count"], 40)
        self.assertEqual(C.list_capabilities({"category": "technique"})["count"], 40)
        self.assertEqual(C.list_capabilities({"track_type": "any"})["count"], 18)

    def test_list_invalid_filter(self):
        with self.assertRaises(C.CatalogError):
            C.list_capabilities({"nope": 1})
        with self.assertRaises(C.CatalogError):
            C.list_capabilities({"include_planned": "yes"})

    def test_describe_implemented_and_planned(self):
        d = C.describe_capability("set_fret")
        self.assertTrue(d["ok"])
        self.assertEqual(d["id"], "set_fret")
        self.assertEqual(d["capability"]["id"], "set_fret")
        self.assertEqual(d["binding"]["pipe_token"], "fret")
        self.assertTrue(d["params"])
        self.assertTrue(d["known_quirks"])
        self.assertTrue(d["readback_fields"])
        self.assertTrue(d["examples"])
        p = C.describe_capability("harmonic")
        self.assertTrue(p["implemented"])
        self.assertTrue(p["executable"])
        self.assertIsNotNone(p["binding"])

    def test_describe_unknown(self):
        with self.assertRaises(C.CatalogError) as ctx:
            C.describe_capability("no_such_capability_xyz")
        self.assertEqual(ctx.exception.code, "unknown_capability")

    def test_planned_verify_not_implemented(self):
        # Track B promoted all 12 planned capabilities to implemented.
        self.assertEqual(C.load_registry()["planned"], [])

    def test_planned_technique_scaffold(self):
        """Track B promoted all 12 technique planned entries to implemented."""
        reg = C.load_registry()
        self.assertEqual(len(reg["planned"]), 0)
        by_id = {c["id"]: c for c in reg["capabilities"]}
        expected = {
            "harmonic", "tremolo_picking", "dead_slapped", "trill", "whammy",
            "pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
            "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern",
        }
        self.assertTrue(expected.issubset(set(by_id)))
        for g5 in ("sustain_pedal", "auto_brush", "let_ring_throughout", "palm_mute_intensity"):
            self.assertNotIn(g5, by_id)
        for cid in expected:
            self.assertTrue(by_id[cid]["implemented"], cid)
            self.assertTrue(by_id[cid]["executable"], cid)
            self.assertIsNotNone(by_id[cid]["binding"], cid)
            d = C.describe_capability(cid)
            self.assertEqual(d["id"], cid)
            self.assertTrue(d["executable"])
            self.assertIsNotNone(d["binding"])

    def test_unknown_verify(self):
        res = C.verify_args("no_such_op", {})
        self.assertFalse(res["ok"])
        self.assertEqual(res["errors"][0]["code"], "unknown_capability")

    def test_schema_and_ssot_checks(self):
        res = check_catalog.run_all(server=False)
        self.assertEqual(res["errors"], [])


class ContractTests(unittest.TestCase):
    def _contract(self, cid, extra_valid=None):
        cap = C.describe_capability(cid)
        self.assertEqual(cap["id"], cid)
        self.assertTrue(cap["implemented"])
        self.assertTrue(cap["executable"])
        self.assertEqual(cap["binding"]["op"], cid)
        self.assertTrue(cap["tests"], "implemented capability must have a test binding")
        self.assertTrue(cap["examples"], "implemented capability must have an example")

        # Examples from the registry pass and normalize to the bound op.
        for ex in cap["examples"]:
            res = C.verify_args(cid, ex["args"])
            self.assertTrue(res["ok"], "%s example rejected: %r" % (cid, res["errors"]))
            self.assertEqual(res["normalized"]["op"], cid)
        # op may be omitted (implicit binding) and is filled in.
        implicit = copy.deepcopy(cap["examples"][0]["args"])
        implicit.pop("op", None)
        res = C.verify_args(cid, implicit)
        self.assertTrue(res["ok"], "%s implicit-op rejected: %r" % (cid, res["errors"]))
        self.assertEqual(res["normalized"]["op"], cid)

        for args in (extra_valid or []):
            res = C.verify_args(cid, args)
            self.assertTrue(res["ok"], "%s extra valid rejected: %r" % (cid, res["errors"]))
            self.assertTrue(res["ignored_fields"])
            for field in res["ignored_fields"]:
                self.assertNotIn(field, res["normalized"])

        # Missing required location params are rejected.
        res = C.verify_args(cid, {})
        self.assertFalse(res["ok"])
        codes = [e["code"] for e in res["errors"]]
        self.assertIn("required", codes)

        # Negative cases.
        for args, expected in INVALID[cid]:
            res = C.verify_args(cid, args)
            self.assertFalse(res["ok"], "%s accepted invalid %r" % (cid, args))
            codes = [e["code"] for e in res["errors"]]
            self.assertIn(expected, codes, "%s: expected %s, got %r" % (cid, expected, res["errors"]))
            self.assertIsNone(res["normalized"])
        return cap

    def test_set_fret_contract(self):
        self._contract("set_fret", EXTRA_VALID["set_fret"])

    def test_set_note_contract(self):
        self._contract("set_note")

    def test_add_note_contract(self):
        cap = self._contract("add_note")
        res = C.verify_args("add_note", {**LOC, "op": "add_note", "stringNumber": 5, "fret": 0})
        self.assertTrue(res["ok"])
        self.assertEqual(res["normalized"].get("note"), -1)
        self.assertIn("note", [p["name"] for p in cap["params"]])

    def test_delete_note_contract(self):
        self._contract("delete_note")

    def test_replace_note_contract(self):
        self._contract("replace_note")

    def test_set_rhythm_contract(self):
        self._contract("set_rhythm", EXTRA_VALID["set_rhythm"])

    def test_set_dots_contract(self):
        self._contract("set_dots", EXTRA_VALID["set_dots"])

    def test_add_drum_contract(self):
        cap = self._contract("add_drum")
        res = C.verify_args("add_drum", {**LOC, "op": "add_drum", "midi": 36})
        self.assertTrue(res["ok"])
        self.assertEqual(res["normalized"].get("articulation"), -1)
        self.assertEqual(cap["binding"]["dll_kind"], 7)

    def test_clear_beat_contract(self):
        cap = self._contract("clear_beat")
        res = C.verify_args("clear_beat", {**LOC, "op": "clear_beat"})
        self.assertTrue(res["ok"], res)
        self.assertEqual(cap["binding"]["pipe_token"], "clearbeat")

    def test_delete_drum_contract(self):
        cap = self._contract("delete_drum")
        res = C.verify_args("delete_drum", {**LOC, "op": "delete_drum", "note": 0})
        self.assertTrue(res["ok"], res)
        self.assertEqual(cap["binding"]["pipe_token"], "deldrum")

    def test_track_b_contracts(self):
        for cid in ("harmonic", "tremolo_picking", "dead_slapped", "trill", "whammy",
                    "pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
                    "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern"):
            cap = C.describe_capability(cid)
            self.assertEqual(cap["id"], cid)
            self.assertTrue(cap["implemented"], cid)
            self.assertTrue(cap["executable"], cid)
            self.assertEqual(cap["binding"]["pipe_token"], cid)

    def test_add_midi_contract(self):
        cap = self._contract("add_midi")
        res = C.verify_args("add_midi", {**LOC, "op": "add_midi", "midi": 60})
        self.assertTrue(res["ok"])
        self.assertEqual(res["normalized"].get("accidental"), -3)
        self.assertEqual(cap["binding"]["dll_kind"], 8)

    def test_create_beat_contract(self):
        cap = self._contract("create_beat")
        res = C.verify_args("create_beat", {**LOC, "op": "create_beat", "rhythm": "quarter"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["normalized"].get("dots"), 0)
        self.assertEqual(cap["binding"]["array"], "structure_ops")

    def test_remove_beat_contract(self):
        self._contract("remove_beat")


    def test_bend_contract(self):
        ok = C.verify_args("bend", {**LOC, "op": "bend", "note": 0, "mode": "bend", "semitones": 1.0})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("bend", {**LOC, "op": "bend", "note": 0, "mode": "nope"})
        self.assertFalse(bad["ok"])

    def test_slide_contract(self):
        ok = C.verify_args("slide", {**LOC, "op": "slide", "note": 0, "types": ["shift_slide"]})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("slide", {**LOC, "op": "slide", "note": 0, "types": ["nope"]})
        self.assertFalse(bad["ok"])

    def test_hammer_on_pull_off_contract(self):
        ok = C.verify_args("hammer_on_pull_off", {**LOC, "op": "hammer_on_pull_off", "note": 0, "enabled": True})
        self.assertTrue(ok["ok"], ok)

    def test_palm_mute_contract(self):
        ok = C.verify_args("palm_mute", {**LOC, "op": "palm_mute", "note": 0, "enabled": True})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("palm_mute", {**LOC, "op": "palm_mute", "note": 0, "enabled": "yes"})
        self.assertFalse(bad["ok"])

    def test_dead_note_contract(self):
        ok = C.verify_args("dead_note", {**LOC, "op": "dead_note", "note": 0, "enabled": True})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("dead_note", {**LOC, "op": "dead_note", "note": 0, "enabled": 1})
        self.assertFalse(bad["ok"])

    def test_tie_contract(self):
        ok = C.verify_args("tie", {**LOC, "op": "tie", "note": 0, "tied": True})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("tie", {**LOC, "op": "tie", "note": 0, "tied": "yes"})
        self.assertFalse(bad["ok"])


class ApplyRequestTests(unittest.TestCase):
    def _edit(self, cid):
        return copy.deepcopy(C.describe_capability(cid)["examples"][0]["args"])

    def test_valid_request(self):
        req = {"edits": [self._edit("add_midi"), self._edit("set_dots")],
               "structure_ops": [self._edit("create_beat"), self._edit("remove_beat")]}
        res = C.validate_apply_edits_request(req)
        self.assertTrue(res["ok"], res["errors"])
        self.assertEqual(len(res["normalized_edits"]), 2)
        self.assertEqual(len(res["normalized_structure_ops"]), 2)
        self.assertEqual([e["op"] for e in res["normalized_edits"]], ["add_midi", "set_dots"])
        self.assertEqual([e["op"] for e in res["normalized_structure_ops"]], ["create_beat", "remove_beat"])

    def test_unregistered_ops_rejected(self):
        req = {"edits": [{**self._edit("add_midi"), "op": "add_bars"}]}
        res = C.validate_apply_edits_request(req)
        self.assertFalse(res["ok"])
        self.assertEqual(res["errors"][0]["code"], "unregistered_op")
        self.assertEqual(res["errors"][0]["array"], "edits")
        self.assertEqual(res["errors"][0]["index"], 0)

    def test_test_only_ops_default_rejected_and_opt_in(self):
        seh = {**LOC, "op": "seh"}
        sleep = {**LOC, "op": "sleep"}
        req = {"edits": [seh], "structure_ops": [sleep]}
        res = C.validate_apply_edits_request(req)
        self.assertFalse(res["ok"])
        self.assertEqual(sorted(e["op"] for e in res["errors"]), ["seh", "sleep"])
        self.assertTrue(all(e["code"] == "unregistered_op" for e in res["errors"]))
        res2 = C.validate_apply_edits_request(req, allow_test_ops=True)
        self.assertTrue(res2["ok"], res2["errors"])
        self.assertEqual(res2["normalized_edits"], [None])
        self.assertEqual(res2["normalized_structure_ops"], [None])
        old = os.environ.pop(C.ALLOW_TEST_OPS_ENV, None)
        try:
            os.environ[C.ALLOW_TEST_OPS_ENV] = "1"
            res3 = C.validate_apply_edits_request(req)
            self.assertTrue(res3["ok"])
        finally:
            if old is None:
                os.environ.pop(C.ALLOW_TEST_OPS_ENV, None)
            else:
                os.environ[C.ALLOW_TEST_OPS_ENV] = old

    def test_missing_op_and_field_error_indexing(self):
        good = self._edit("set_fret")
        no_op = {k: v for k, v in good.items() if k != "op"}
        bad_fret = dict(good, fret=99)
        req = {"edits": [no_op, good, bad_fret]}
        res = C.validate_apply_edits_request(req)
        self.assertFalse(res["ok"])
        by_index = {(e.get("index"), e["code"]) for e in res["errors"]}
        self.assertIn((0, "missing_op"), by_index)
        self.assertIn((2, "out_of_range"), by_index)
        self.assertEqual(res["normalized_edits"][1]["op"], "set_fret")
        self.assertIsNone(res["normalized_edits"][0])
        self.assertIsNone(res["normalized_edits"][2])

    def test_or_raise(self):
        req = {"edits": [{**self._edit("add_midi"), "op": "set_tempo"}]}
        with self.assertRaises(C.CatalogValidationError) as ctx:
            C.validate_apply_edits_request_or_raise(req)
        self.assertEqual(ctx.exception.errors[0]["code"], "unregistered_op")
        self.assertIn("edits[0]", ctx.exception.message)


class McpIntegrationTests(unittest.TestCase):
    def test_tool_definitions(self):
        self.assertEqual(M.CATALOG_TOOL_NAMES,
                         ("gp8_list_capabilities", "gp8_describe_capability"))
        names = [t["name"] for t in M.CATALOG_TOOLS]
        self.assertEqual(names, list(M.CATALOG_TOOL_NAMES))
        for t in M.CATALOG_TOOLS:
            self.assertTrue(t["annotations"]["readOnlyHint"])
            self.assertNotIn("required", t["inputSchema"]) if t["name"] == "gp8_list_capabilities" else None

    def test_validate_tool_args(self):
        self.assertIsNone(M.validate_tool_args("gp8_list_capabilities", {}))
        self.assertIsNone(M.validate_tool_args("gp8_list_capabilities",
                                               {"category": "note", "include_planned": True}))
        self.assertIsNotNone(M.validate_tool_args("gp8_list_capabilities", {"pid": 1}))
        self.assertIsNotNone(M.validate_tool_args("gp8_list_capabilities", {"include_planned": "yes"}))
        self.assertIsNone(M.validate_tool_args("gp8_describe_capability", {"id": "set_fret"}))
        self.assertIsNotNone(M.validate_tool_args("gp8_describe_capability", {}))
        self.assertIsNotNone(M.validate_tool_args("gp8_describe_capability", {"id": ""}))
        self.assertIsNotNone(M.validate_tool_args("gp8_unknown", {}))

    def test_call_catalog_tool(self):
        res = M.call_catalog_tool("gp8_list_capabilities", {"category": "note"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["tool"], "gp8_list_capabilities")
        self.assertEqual(res["count"], 6)
        res = M.call_catalog_tool("gp8_describe_capability", {"id": "add_midi"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["tool"], "gp8_describe_capability")
        self.assertEqual(res["id"], "add_midi")
        self.assertEqual(res["capability"]["id"], "add_midi")
        self.assertEqual(res["binding"]["op"], "add_midi")
        bad = M.call_catalog_tool("gp8_describe_capability", {"id": "no_such"})
        self.assertFalse(bad["ok"])
        self.assertEqual(bad["error"], "unknown_capability")
        planned = M.call_catalog_tool("gp8_describe_capability", {"id": "harmonic"})
        self.assertTrue(planned["ok"])
        self.assertTrue(planned["executable"])

    def test_sync_apply_edits_schema(self):
        fake = [{"name": "gp8_apply_edits", "inputSchema": {"properties": {
            "edits": {"items": {"properties": {"op": {"enum": ["seh", "set_fret"]}}}},
            "structure_ops": {"items": {"properties": {"op": {"enum": ["seh", "sleep"]}}}},
        }}}]
        self.assertTrue(M.sync_apply_edits_schema(fake))
        props = fake[0]["inputSchema"]["properties"]
        edit_enum = props["edits"]["items"]["properties"]["op"]["enum"]
        struct_enum = props["structure_ops"]["items"]["properties"]["op"]["enum"]
        cap = C.describe_capability("set_fret")  # registry order source
        reg = C.load_registry()
        expect_edit = [c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "edits"]
        expect_struct = [c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "structure_ops"]
        self.assertEqual(edit_enum, expect_edit)
        self.assertEqual(struct_enum, expect_struct)
        for bad in ("seh", "seh_after_end", "sleep"):
            self.assertNotIn(bad, edit_enum)
            self.assertNotIn(bad, struct_enum)
        self.assertIn("set_fret", edit_enum)
        self.assertIn("add_midi", edit_enum)
        self.assertEqual(struct_enum, ["create_beat", "remove_beat", "add_bars", "remove_bars", "set_tempo", "set_time_signature", "set_key_signature", "set_section"])
        self.assertEqual(cap["id"], "set_fret")


def _load_server():
    if not os.path.isfile(SERVER_FILE):
        return None
    try:
        spec = importlib.util.spec_from_file_location("gp8_server_for_catalog_test", SERVER_FILE)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod
    except Exception:  # noqa: BLE001
        return None


class ServerParityTests(unittest.TestCase):
    """Compare verify_args acceptance with the MCP server's own param validator."""

    @classmethod
    def setUpClass(cls):
        cls.srv = _load_server()
        if cls.srv is None:
            raise unittest.SkipTest("gp8_mcp_server.py not importable; server parity skipped")

    def _catalog_call(self, name, **args):
        reply = self.srv.tool_call(name, args)
        self.assertFalse(reply["isError"], reply)
        return json.loads(reply["content"][0]["text"])

    def test_compact_response_flags(self):
        schemas = {t["name"]: t["inputSchema"] for t in self.srv.TOOLS}
        for name, keys in (("gp8_get_document_state", ("compact", "mix_compact")),
                           ("gp8_save", ("compact",)), ("gp8_set_stylesheet", ("compact",))):
            schema = schemas[name]
            for key in keys:
                with self.subTest(tool=name, key=key):
                    prop = schema["properties"][key]
                    self.assertEqual(prop["type"], "boolean")
                    self.assertIs(prop["default"], False)
                    self.assertTrue(prop["description"])
                    self.assertNotIn(key, schema.get("required", []))
                    self.assertIn(key, self.srv._ALLOWED_ARGS[name])

        doc = schemas["gp8_get_document_state"]
        for args in ({}, {"compact": True}, {"mix_compact": False},
                     {"include_mix": True, "track": 0, "compact": True, "mix_compact": False}):
            self.assertEqual(check_catalog.validate_schema(args, doc), [], args)
        for args in ({"track": 0}, {"track": 0, "include_mix": False}, {"mix_compact": True},
                     {"include_mix": True, "track": -1}, {"compact": "false"}):
            self.assertTrue(check_catalog.validate_schema(args, doc), args)

        style = schemas["gp8_set_stylesheet"]
        for args in ({"document_id": "d1", "compact": True},
                     {"document_id": "two tokens", "header_diagrams": "clear"},
                     {"document_id": "d1", "header_diagrams": "invalid"}):
            self.assertTrue(check_catalog.validate_schema(args, style), args)

    def test_compact_tool_profiles(self):
        def wire(value):
            return json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

        full = wire(self.srv.TOOLS)
        compact = self.srv.select_tools(compact_schema=True)
        core = self.srv.select_tools(toolset="core", compact_schema=True)
        self.assertEqual(wire(self.srv.TOOLS), full)
        self.assertEqual(len(compact), 39)
        self.assertEqual(len(core), 20)
        self.assertEqual({t["name"] for t in core}, self.srv.CORE_TOOL_NAMES)
        self.assertLessEqual(len(self.srv.SERVER_INSTRUCTIONS.encode("utf-8")), 1350)
        self.assertLessEqual(len(wire(compact)), 22500)
        self.assertLessEqual(len(wire(core)), 13200)
        tools = {t["name"]: t for t in json.loads(wire(compact))}
        self.assertLessEqual(len(wire(tools["gp8_set_stylesheet"])), 560)
        self.assertLessEqual(len(wire(tools["gp8_set_track_sound"])), 460)
        for original in self.srv.TOOLS:
            name = original["name"]
            tool = tools[name]
            self.assertEqual(tool["annotations"], original["annotations"], name)
            schema = tool["inputSchema"]
            self.assertEqual(set(schema["properties"]), self.srv._ALLOWED_ARGS[name], name)
            self.assertEqual(schema.get("required"), original["inputSchema"].get("required"), name)

        # Python callers use items["properties"], but the wire schema must allow
        # the separate, closed set_anacrusis branch alongside the eight catalog ops.
        props = tools["gp8_apply_edits"]["inputSchema"]["properties"]
        items = props["structure_ops"]["items"]
        self.assertNotIn("properties", items)
        self.assertEqual(check_catalog.validate_schema({"op": "set_anacrusis", "enabled": True}, items), [])
        self.assertTrue(check_catalog.validate_schema({"op": "set_anacrusis", "enabled": 1}, items))
        caps = C.load_registry()["capabilities"]
        for array, item in (("edits", props["edits"]["items"]), ("structure_ops", items["oneOf"][0])):
            expected = [c["id"] for c in caps if c["binding"]["array"] == array]
            self.assertEqual(item["properties"]["op"]["enum"], expected)

    def test_stylesheet_contract(self):
        for compact in (False, True):
            for planned in (False, True):
                result = self._catalog_call("gp8_list_capabilities", compact=compact, include_planned=planned)
                self.assertEqual(result["count"], 70)
                self.assertEqual(len({c["id"] for c in result["capabilities"]}), 70)
            ui = self._catalog_call("gp8_list_capabilities", category="ui", target_level="score",
                                    query="stylesheet", compact=compact)
            self.assertEqual([c["id"] for c in ui["capabilities"]], ["set_stylesheet"])
            desc = self._catalog_call("gp8_describe_capability", id="set_stylesheet", compact=compact)
            self.assertTrue(desc["implemented"] and desc["executable"])
            self.assertEqual(desc["binding"], {"mcp_tool": "gp8_set_stylesheet", "pipe_token": "set_stylesheet"})
            self.assertEqual(desc["param_constraints"][0]["fields"], check_catalog.STYLESHEET_FIELDS)
            self.assertEqual({p["name"] for p in desc["params"]}, self.srv._ALLOWED_ARGS["gp8_set_stylesheet"])
            flag = next(p for p in desc["params"] if p["name"] == "compact")
            self.assertEqual(flag["type"], "boolean")
            self.assertIs(flag["default"], False)
            self.assertFalse(flag.get("required", False))
            if not compact:
                self.assertEqual(desc["source_rva"], [
                    "0x3848E0", "0x386B00", "0x4E6200", "0x4E3550", "0x4E64F0", "0x4E3BB0",
                    "0x4E6140", "0x4E3410", "0x4E6430", "0x4E3A70", "0x4E7450", "0x4E9470", "0x4EA7B0"])
        for array in ("edits", "structure_ops"):
            rejected = C.validate_apply_edits_request({array: [{"op": "set_stylesheet"}]})
            self.assertFalse(rejected["ok"])
            self.assertEqual(rejected["errors"][0]["code"], "unregistered_op")

    def _server_accepts(self, array, entry):
        req = {"document_id": "doc", "expected_revision": "rev", "request_id": "rid1",
               "target_scope": {"bar_from": 1, "bar_to": 99}}
        if array == "edits":
            req["edits"] = [entry]
            req["undo_policy"] = "single_macro"
        else:
            req["structure_ops"] = [entry]
            req["undo_policy"] = "two_phase"
        try:
            self.srv._build_apply_edits_args(req)
            return True, None
        except Exception as e:  # RpcError
            return False, str(e)

    def test_examples_agree_with_server(self):
        reg = C.load_registry()
        for cap in reg["capabilities"]:
            array = cap["binding"]["array"]
            entries = [ex["args"] for ex in cap["examples"]] + EXTRA_VALID.get(cap["id"], [])
            for entry in entries:
                ok_verify = C.verify_args(cap["id"], entry)["ok"]
                ok_server, msg = self._server_accepts(array, entry)
                self.assertTrue(ok_verify, "%s verify rejected valid %r" % (cap["id"], entry))
                self.assertTrue(ok_server, "%s server rejected valid %r: %s" % (cap["id"], entry, msg))

    def test_invalid_cases_agree_with_server(self):
        reg = C.load_registry()
        by_id = {c["id"]: c for c in reg["capabilities"]}
        for cid, cases in INVALID.items():
            array = by_id[cid]["binding"]["array"]
            for entry, _code in cases:
                if entry.get("op") != cid:
                    # op_mismatch is a catalog-API semantic (wrong capability id for a
                    # valid op); the server validates the entry as its own op, so only
                    # verify_args can reject it.
                    continue
                ok_verify = C.verify_args(cid, entry)["ok"]
                ok_server, _msg = self._server_accepts(array, entry)
                self.assertFalse(ok_verify, "%s verify accepted invalid %r" % (cid, entry))
                self.assertFalse(ok_server, "%s server accepted invalid %r" % (cid, entry))

    def test_effects_batch2_contract(self):
        ids = ["let_ring", "tapping_right", "tapping_left", "ornament", "vibrato",
               "pick_stroke", "golpe", "fadding", "wah", "slashed", "timer", "slap", "pop",
               "wide_vibrato", "beat_legato", "pick_scrape", "arpeggio", "brush", "rasgueado"]
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        for cid in ids:
            self.assertIn(cid, caps)
            cap = caps[cid]
            self.assertTrue(cap["implemented"], cid)
            self.assertTrue(cap["examples"], cid)
            self.assertTrue(cap["readback_fields"], cid)
            self.assertEqual(cap["binding"]["op"], cid)
            for ex in cap["examples"]:
                res = C.verify_args(cid, ex["args"])
                self.assertTrue(res["ok"], "%s: %s" % (cid, res))

    def test_structure_ops_contract(self):
        ids = ["add_bars", "remove_bars", "set_tempo", "set_time_signature", "set_key_signature"]
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        for cid in ids:
            self.assertIn(cid, caps)
            cap = caps[cid]
            self.assertTrue(cap["implemented"], cid)
            self.assertTrue(cap["executable"], cid)
            self.assertEqual(cap["binding"]["array"], "structure_ops")
            self.assertEqual(cap["binding"]["op"], cid)
            self.assertTrue(cap["examples"], cid)
            self.assertTrue(cap["readback_fields"], cid)
            for ex in cap["examples"]:
                res = C.verify_args(cid, ex["args"])
                self.assertTrue(res["ok"], "%s: %s" % (cid, res))

    def test_p0a_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        for cid in ("tie", "set_dynamic", "set_free_text", "grace_notes", "set_section"):
            self.assertIn(cid, caps)
            self.assertTrue(caps[cid]["implemented"], cid)
            self.assertTrue(caps[cid]["binding"]["mcp_tool"] == "gp8_apply_edits")
            self.assertTrue(caps[cid]["examples"], cid)
        tie_params = {p["name"]: p for p in caps["tie"]["params"]}
        self.assertEqual(tie_params["to"]["type"], "object")
        dyn = C.verify_args("set_dynamic", {"op": "set_dynamic", "track": 0, "staff": 1, "bar": 1,
                                            "voice": 1, "beat": 0, "dynamic": "p"})
        self.assertTrue(dyn["ok"], dyn)
        ft = C.verify_args("set_free_text", {"op": "set_free_text", "track": 0, "staff": 1, "bar": 1,
                                             "voice": 1, "beat": 0, "text": "hello"})
        self.assertTrue(ft["ok"], ft)
        gr = C.verify_args("grace_notes", {"op": "grace_notes", "track": 0, "staff": 1, "bar": 1,
                                           "voice": 1, "beat": 0, "mode": "on_beat"})
        self.assertTrue(gr["ok"], gr)

    def test_set_tuplet_group_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_tuplet_group", caps)
        cap = caps["set_tuplet_group"]
        self.assertTrue(cap["implemented"])
        self.assertTrue(cap["executable"])
        self.assertEqual(cap["binding"]["op"], "set_tuplet_group")
        self.assertEqual(cap["binding"]["pipe_token"], "settuplet")
        ok32 = C.verify_args("set_tuplet_group", {
            "op": "set_tuplet_group", "track": 0, "staff": 1, "bar": 1, "voice": 1,
            "beat": 0, "beat_count": 3, "ratio": "3:2", "level": "primary", "compensation": "preexisting",
        })
        self.assertTrue(ok32["ok"], ok32)
        ok54 = C.verify_args("set_tuplet_group", {
            "op": "set_tuplet_group", "track": 0, "staff": 1, "bar": 1, "voice": 1,
            "beat": 0, "beat_count": 5, "ratio": "5:4", "compensation": "auto_add_rest",
        })
        self.assertTrue(ok54["ok"], ok54)
        bad_comp = C.verify_args("set_tuplet_group", {
            "op": "set_tuplet_group", "track": 0, "staff": 1, "bar": 1, "voice": 1,
            "beat": 0, "beat_count": 3, "ratio": "3:2", "compensation": "bogus",
        })
        self.assertFalse(bad_comp["ok"])

    def test_set_repeat_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_repeat", caps)
        cap = caps["set_repeat"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["op"], "set_repeat")
        self.assertEqual(cap["binding"]["pipe_token"], "setrepeat")
        ok = C.verify_args("set_repeat", {"op": "set_repeat", "bar": 4, "start": True})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_repeat", {"op": "set_repeat", "bar": 7, "end": True, "count": 3})
        self.assertTrue(ok2["ok"], ok2)
        bad = C.verify_args("set_repeat", {"op": "set_repeat", "bar": 7, "end": True, "count": 1})
        self.assertFalse(bad["ok"])
        self.assertTrue(cap["readback_fields"])

    def test_set_alternate_endings_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_alternate_endings", caps)
        cap = caps["set_alternate_endings"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["pipe_token"], "setaltendings")
        ok = C.verify_args("set_alternate_endings", {"op": "set_alternate_endings", "bar": 5, "endings": [1, 3]})
        self.assertTrue(ok["ok"], ok)
        okm = C.verify_args("set_alternate_endings", {"op": "set_alternate_endings", "bar": 5, "mask": 5})
        self.assertTrue(okm["ok"], okm)
        bad = C.verify_args("set_alternate_endings", {"op": "set_alternate_endings", "bar": 5, "mask": 300})
        self.assertFalse(bad["ok"])
        both = C.verify_args("set_alternate_endings", {"op": "set_alternate_endings", "bar": 5, "mask": 1, "endings": [1]})
        self.assertFalse(both["ok"])

    def test_set_direction_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_direction", caps)
        cap = caps["set_direction"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["pipe_token"], "setdirection")
        ok = C.verify_args("set_direction", {"op": "set_direction", "bar": 4, "direction": "segno"})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_direction", {"op": "set_direction", "bar": 6, "directions": ["coda", "da_capo"]})
        self.assertTrue(ok2["ok"], ok2)
        bad = C.verify_args("set_direction", {"op": "set_direction", "bar": 4})
        self.assertFalse(bad["ok"])

    def test_set_accent_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_accent", caps)
        cap = caps["set_accent"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["pipe_token"], "setaccent")
        loc = {"track": 0, "staff": 1, "bar": 19, "voice": 1, "beat": 0, "note": 0}
        ok = C.verify_args("set_accent", {"op": "set_accent", **loc, "accent": "heavy"})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_accent", {"op": "set_accent", **loc, "anti_accent": "soft"})
        self.assertTrue(ok2["ok"], ok2)
        bad = C.verify_args("set_accent", {"op": "set_accent", **loc})
        self.assertFalse(bad["ok"])

    def test_set_triplet_feel_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_triplet_feel", caps)
        cap = caps["set_triplet_feel"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["pipe_token"], "settripletfeel")
        ok = C.verify_args("set_triplet_feel", {"op": "set_triplet_feel", "bar": 5, "feel": "triplet_16th"})
        self.assertTrue(ok["ok"], ok)
        bad = C.verify_args("set_triplet_feel", {"op": "set_triplet_feel", "bar": 5})
        self.assertFalse(bad["ok"])

    def test_set_tempo_automation_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_tempo_automation", caps)
        cap = caps["set_tempo_automation"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["op"], "set_tempo_automation")
        self.assertEqual(cap["binding"]["pipe_token"], "settempoautomation")
        ok = C.verify_args("set_tempo_automation", {
            "op": "set_tempo_automation", "bar": 10, "position": 0.0, "bpm": 140.5, "unit": "quarter"})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_tempo_automation", {
            "op": "set_tempo_automation", "bar": 10, "position": 0.25, "bpm": 100,
            "linear": True, "visible": False})
        self.assertTrue(ok2["ok"], ok2)
        okdel = C.verify_args("set_tempo_automation", {
            "op": "set_tempo_automation", "bar": 10, "action": "delete"})
        self.assertTrue(okdel["ok"], okdel)
        bad = C.verify_args("set_tempo_automation", {
            "op": "set_tempo_automation", "bar": 10, "position": 1.5, "bpm": 120})
        self.assertFalse(bad["ok"])
        bad2 = C.verify_args("set_tempo_automation", {
            "op": "set_tempo_automation", "bar": 10, "bpm": 0})
        self.assertFalse(bad2["ok"])
        self.assertTrue(cap["readback_fields"])

    def test_set_lyrics_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_lyrics", caps)
        cap = caps["set_lyrics"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["op"], "set_lyrics")
        self.assertEqual(cap["binding"]["pipe_token"], "setlyrics")
        ok = C.verify_args("set_lyrics", {
            "op": "set_lyrics", "track": 0, "line": 0,
            "text": "Hello-+world 中文", "bar_offset": 1})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_lyrics", {"op": "set_lyrics", "track": 2, "visible": True})
        self.assertTrue(ok2["ok"], ok2)
        ok3 = C.verify_args("set_lyrics", {"op": "set_lyrics", "track": 0, "clear_all": True})
        self.assertTrue(ok3["ok"], ok3)
        bad = C.verify_args("set_lyrics", {"op": "set_lyrics", "track": 0, "line": 5, "text": "x"})
        self.assertFalse(bad["ok"])
        bad2 = C.verify_args("set_lyrics", {"op": "set_lyrics", "track": 0, "line": -1, "text": "x"})
        self.assertFalse(bad2["ok"])
        self.assertTrue(cap["readback_fields"])

    def test_set_chord_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("set_chord", caps)
        cap = caps["set_chord"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["op"], "set_chord")
        self.assertEqual(cap["binding"]["pipe_token"], "setchord")
        ok = C.verify_args("set_chord", {
            "op": "set_chord", "track": 0, "staff": 1, "bar": 2, "voice": 1, "beat": 0, "name": "Am7"})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("set_chord", {
            "op": "set_chord", "track": 0, "staff": 1, "bar": 2, "voice": 1, "beat": 0,
            "name": "C", "type": "M", "root": "C", "bass": "C",
            "diagram": {"frets": [-1, 3, 2, 0, 1, 0], "base_fret": 1, "show_diagram": True}})
        self.assertTrue(ok2["ok"], ok2)
        bad = C.verify_args("set_chord", {
            "op": "set_chord", "track": 0, "staff": 1, "bar": 2, "voice": 2, "beat": 0, "name": "x"})
        self.assertFalse(bad["ok"])
        self.assertTrue(cap["readback_fields"])

    def test_unset_chord_contract(self):
        reg = C.load_registry()
        caps = {c["id"]: c for c in reg["capabilities"]}
        self.assertIn("unset_chord", caps)
        cap = caps["unset_chord"]
        self.assertTrue(cap["implemented"])
        self.assertEqual(cap["binding"]["op"], "unset_chord")
        self.assertEqual(cap["binding"]["pipe_token"], "unsetchord")
        ok = C.verify_args("unset_chord", {
            "op": "unset_chord", "track": 0, "staff": 1, "bar": 2, "voice": 1, "beat": 0})
        self.assertTrue(ok["ok"], ok)
        ok2 = C.verify_args("unset_chord", {
            "op": "unset_chord", "track": 0, "staff": 1, "bar": 2, "bar_end": 3})
        self.assertTrue(ok2["ok"], ok2)
        bad = C.verify_args("unset_chord", {
            "op": "unset_chord", "track": 0, "staff": 1, "bar": 2, "voice": 2, "beat": 0})
        self.assertFalse(bad["ok"])

    def test_server_ops_match_registry(self):
        reg = C.load_registry()
        reg_edit = {c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "edits"}
        server_edit = set(self.srv._EDIT_OP_MAP) - {"seh", "seh_after_end"}
        self.assertEqual(reg_edit, server_edit)
        reg_struct = {c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "structure_ops"}
        self.assertEqual(reg_struct, {"create_beat", "remove_beat", "add_bars", "remove_bars", "set_tempo", "set_time_signature", "set_key_signature", "set_section"})


if __name__ == "__main__":
    unittest.main(verbosity=2)
