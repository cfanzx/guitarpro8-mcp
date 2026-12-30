"""Offline MCP checks. All process and named-pipe calls are mocked."""
import json
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
for directory in ("mcp", "catalog"):
    sys.path.insert(0, str(ROOT / directory))

import check_catalog
import gp8_handlers_score as score
import gp8_mcp_server as server
import gp8_tool_schemas as schemas
import gp8_transport as transport


class _OfflinePipeCase(unittest.TestCase):
    def setUp(self):
        patch = mock.patch.object(server, "pipe_call", side_effect=AssertionError("unexpected pipe call"))
        self.pipe = patch.start()
        self.addCleanup(patch.stop)

    def call(self, name, *responses, error=False, **args):
        self.pipe.reset_mock()
        self.pipe.side_effect = responses
        result = server.tool_call(name, {"pid": 101, **args})
        payload = json.loads(result["content"][0]["text"])
        self.assertEqual(result["isError"], error, payload)
        return payload

    def assert_reads(self, *commands):
        self.assertEqual(self.pipe.call_args_list,
                         [mock.call(101, cmd, transport.PIPE_TIMEOUT) for cmd in commands])


class WaveTwoTests(_OfflinePipeCase):
    def test_save_flags_and_order(self):
        cleared = {"undoCleared": True, "undoCountBefore": 12, "undoCountAfter": 0,
                   "redoCountBefore": 2, "redoCountAfter": 0, "undoRemainingAfter": 69,
                   "isDirtyAfterClear": False}
        for flags, command in [
            ({}, "save d1"),
            ({"clear_undo": False}, "save d1"),
            ({"force": True, "clear_undo": False}, "save d1 force"),
            ({"clear_undo": True}, "save d1 clear_undo"),
            ({"clear_undo": True, "force": True}, "save d1 force clear_undo"),
        ]:
            with self.subTest(flags=flags):
                reply = {"ok": True, "cmd": "save", "documentId": "d1"}
                if flags.get("clear_undo"):
                    reply.update(cleared)
                result = self.call("gp8_save", reply, document_id="d1", **flags)
                self.pipe.assert_called_once_with(101, command, transport.DEFAULT_WRITE_TIMEOUT)
                self.assertEqual(result, {**reply, "tool": "gp8_save", "pid": 101})

    @mock.patch.object(server, "_p0b_doc_flow")
    def test_save_and_reopen_require_strict_booleans(self, lifecycle):
        for tool, key in (("gp8_save", "clear_undo"), ("gp8_reopen", "same_window"),
                          ("gp8_reopen", "close_only")):
            for value in ("yes", "false", 1, 0, None):
                with self.subTest(key=key, value=value):
                    with self.assertRaisesRegex(server.RpcError, key + " must be a boolean") as ctx:
                        server.tool_call(tool, {"document_id": "d1", key: value})
                    self.assertEqual(ctx.exception.code, -32602)
        self.pipe.assert_not_called()
        lifecycle.assert_not_called()

    def test_save_and_reopen_schemas(self):
        for compact in (False, True):
            tools = json.loads(json.dumps(schemas.select_tools(compact_schema=compact)))
            self.assertEqual(len(tools), 39)
            inputs = {t["name"]: t["inputSchema"] for t in tools}
            self.assertEqual(len(inputs), 39)
            for name, defaults in (("gp8_save", {"clear_undo": False}),
                                   ("gp8_reopen", {"same_window": True, "close_only": False})):
                with self.subTest(compact=compact, name=name):
                    schema = inputs[name]
                    self.assertEqual(set(schema["properties"]), schemas._ALLOWED_ARGS[name])
                    for key, default in defaults.items():
                        prop = schema["properties"][key]
                        self.assertEqual(prop["type"], "boolean")
                        self.assertIs(prop["default"], default)
                    for flags in ({}, dict.fromkeys(defaults, True), dict.fromkeys(defaults, False)):
                        args = {"document_id": "d1", **flags}
                        self.assertEqual(check_catalog.validate_schema(args, schema), [])
                        validated = server._validate_arguments(name, args)
                        for key, value in flags.items():
                            self.assertIs(validated[key], value)


class WaveOneTests(_OfflinePipeCase):
    def test_document_state_mix_track_and_tabs(self):
        doc = {"ok": True, "cmd": "doc_state", "documentId": "d", "mixRevision": "old",
               "isDirty": True, "undoCount": 2, "maximumUndo": 3}
        mix = {"ok": True, "cmd": "mix_state", "documentId": "d", "mixRevision": "new",
               "tracks": [{"track": 1}], "masterEffects": []}
        tabs = {"ok": True, "cmd": "list_documents", "count": 1, "currentDocumentId": "d",
                "documents": [{"documentId": "d", "isCurrent": True}]}
        # A successful response without the requested sections still needs separate reads.
        result = self.call("gp8_get_document_state", doc, mix, tabs, document_id="d",
                           include_mix=True, track=1, include_tabs=True)
        self.assert_reads("doc_state d mix=1 tabs", "mix_state d 1", "list_documents")
        self.assertEqual(result, {**doc, "pid": 101, "tool": "gp8_get_document_state",
                                  "mix": mix, "mixRevision": "new", "tabs": tabs})
        for flags, cmd, fallback in [({"track": 0}, "doc_state - mix=0", "mix_state - 0"),
                                     ({}, "doc_state - mix", "mix_state -")]:
            with self.subTest(flags=flags):
                selected = dict(mix, tracks=[{"track": 0}])
                result = self.call("gp8_get_document_state", dict(doc, mix=selected), include_mix=True, **flags)
                self.assert_reads(cmd)
                self.assertEqual(result["mix"], selected)
                self.call("gp8_get_document_state", doc, selected, include_mix=True, **flags)
                self.assert_reads(cmd, fallback)
        result = self.call("gp8_get_document_state", dict(doc, tabs=tabs), include_tabs=True)
        self.assert_reads("doc_state - tabs")
        self.assertEqual(result["tabs"], tabs)

    def test_document_state_default_and_failed_guard(self):
        for flags in ({}, {"include_mix": False, "include_tabs": False}):
            doc = {"ok": True, "cmd": "doc_state", "documentId": "current"}
            result = self.call("gp8_get_document_state", doc, **flags)
            self.assert_reads("doc_state")
            self.assertEqual(result, {**doc, "tool": "gp8_get_document_state", "pid": 101})
        self.call("gp8_get_document_state", doc, document_id="")
        self.assert_reads("doc_state")
        self.call("gp8_get_document_state", {"ok": False, "error": "document_id_mismatch"},
                  error=True, document_id="old", include_mix=True, include_tabs=True)
        self.assert_reads("doc_state old mix tabs")

    def test_document_state_does_not_mix_documents_or_hide_failures(self):
        doc = {"ok": True, "documentId": "d", "mixRevision": 10}
        switched = {"ok": True, "documentId": "other", "mixRevision": 12}
        result = self.call("gp8_get_document_state", doc, switched, include_mix=True, error=True)
        self.assert_reads("doc_state - mix", "mix_state -")
        self.assertEqual(result["error"], "document_id_mismatch")
        self.assertEqual(result["mixRevision"], 10)
        failure = {"ok": False, "error": "invalid_track"}
        result = self.call("gp8_get_document_state", doc, failure, include_mix=True, track=9, error=True)
        self.assertEqual(result["mix"], failure)
        self.assert_reads("doc_state - mix=9", "mix_state - 9")
        result = self.call("gp8_get_document_state", doc, {"ok": False, "error": "no_tabs"},
                           include_tabs=True, error=True)
        self.assertEqual(result["error"], "no_tabs")
        self.assert_reads("doc_state - tabs", "list_documents")

    def test_new_arguments_are_strict(self):
        for tool, args in [
            ("gp8_get_document_state", {"include_mix": "false"}),
            ("gp8_get_document_state", {"include_tabs": 1}),
            ("gp8_get_document_state", {"track": 0}),
            ("gp8_get_document_state", {"include_mix": True, "track": -1}),
            ("gp8_get_document_state", {"include_mix": True, "track": True}),
            ("gp8_get_score_summary", {"include_lint": None}),
            ("gp8_open", {"new_tab": "true"}),
            ("gp8_attach", {"activate": 1}),
        ]:
            with self.subTest(tool=tool, args=args), self.assertRaises(server.RpcError) as ctx:
                server._validate_arguments(tool, args)
            self.assertEqual(ctx.exception.code, -32602)
        self.pipe.assert_not_called()

    def test_all_five_warnings_before_compaction(self):
        raw = {"ok": True, "title": " \t", "masterBars": [
            {"bar": 1, "hasAnacrusis": False, "section": None},
            {"bar": 2, "section": {"letter": " ", "text": "\t"}},
            {"bar": 3, "hasFermata": True},
        ], "barDurationChecks": [
            {"bar": 1, "mismatch": True, "reason": "short"},
            {"bar": 1, "mismatch": True, "voice": 2},
            {"bar": 2, "mismatch": False},
            {"bar": 3, "mismatch": True, "reason": "long"},
        ]}
        for compact in (False, True):
            result = self.call("gp8_get_score_summary", raw, include_lint=True, compact=compact)
            self.assert_reads("score_summary - compact lint" if compact else "score_summary - lint")
            self.assertEqual("masterBars" in result, not compact)
            lint = result["lint"]
            self.assertFalse(lint["ok"])
            self.assertEqual(lint["warningCount"], 5)
            warnings = {w["code"]: w for w in lint["warnings"]}
            self.assertEqual(set(warnings), {"empty_title", "bar_duration_mismatch", "anacrusis_suspected",
                                             "fermata_in_last_bar", "empty_section_labels"})
            self.assertEqual(warnings["bar_duration_mismatch"]["count"], 2)
            self.assertEqual(warnings["bar_duration_mismatch"]["sampleBars"], [1, 3])
            self.assertEqual(warnings["empty_section_labels"]["sampleBars"], [2])
            self.assertIn("beat", warnings["fermata_in_last_bar"]["message"])
        self.assertNotIn("lint", self.call("gp8_get_score_summary", raw))
        self.assertNotIn("lint", self.call("gp8_get_score_summary", {"ok": False}, error=True, include_lint=True))

    def test_clean_summary_and_absent_section_sentinel(self):
        raw = {"ok": True, "title": "Demo", "masterBars": [
            {"bar": 1, "hasFermata": True, "section": {"letter": "A", "text": ""}},
            {"bar": 2, "section": {"present": False, "letter": None, "text": None}},
        ], "barDurationChecks": [{"bar": 1, "mismatch": False, "reason": "short"}]}
        for compact in (False, True):
            result = self.call("gp8_get_score_summary", raw, include_lint=True, compact=compact)
            self.assertEqual(result["lint"], {"ok": True, "warningCount": 0, "warnings": []})

    def test_pickup_numeric_and_native_duration_evidence(self):
        for fields in ({"actual": 1, "theory": 4}, {"durationSum": "1/8", "theoryDuration": "4/4"},
                       {"reason": "duration_sum_short_of_theory"}):
            check = {"bar": 1, "mismatch": True, **fields}
            raw = {"title": "Demo", "barDurationMismatch": {"count": 1, "issues": [check]}}
            for marked in (False, True):
                raw["masterBars"] = [{"bar": 1, "hasAnacrusis": marked}]
                codes = [w["code"] for w in score._compute_score_lint(raw)["warnings"]]
                self.assertEqual("anacrusis_suspected" in codes, not marked)
        raw["masterBars"] = [{"bar": 1, "hasAnacrusis": False}]
        raw["barDurationChecks"] = [{"bar": b, "mismatch": True, "actual": 5, "theory": 4}
                                    for b in range(1, 51)]
        lint = score._compute_score_lint(raw)
        self.assertEqual(lint["warningCount"], 1)
        self.assertEqual(lint["warnings"][0]["count"], 50)
        self.assertEqual(len(lint["warnings"][0]["sampleBars"]), 10)

    def test_status_diagnoses_only_windowless_offline_pids(self):
        details = {"has_visible_window": False, "window_title": "", "responding": None,
                   "uptime_sec": 80, "likely_zombie": True}
        with mock.patch.object(server, "list_guitarpro_pids", return_value=[101, 202]), \
             mock.patch.object(server, "pipe_listening", side_effect=[False, True]), \
             mock.patch.object(transport, "inspect_guitarpro_process", create=True,
                               return_value={**details, "pid": 999, "pipe_listening": True}) as inspect:
            result = server.tool_gp8_status({})
        self.assertEqual(inspect.call_args_list, [mock.call(101), mock.call(202)])
        entry = result["guitarpro_processes"][0]
        self.assertEqual({k: entry[k] for k in details}, details)
        self.assertEqual(entry["pid"], 101)
        self.assertFalse(entry["pipe_listening"])
        for phrase in ("windowless", "zombie", "101", "manually"):
            self.assertIn(phrase, result["message"])
        self.assertNotIn("202", result["message"])
        self.pipe.assert_not_called()

    def test_status_without_inspector_keeps_ping(self):
        with mock.patch.object(transport, "inspect_guitarpro_process", None, create=True), \
             mock.patch.object(server, "pipe_listening", return_value=True):
            result = self.call("gp8_status", {"ok": True})
        self.assert_reads("ping")
        self.assertTrue(result["ping"]["ok"])
        self.assertNotIn("likely_zombie", result["guitarpro_processes"][0])

    @staticmethod
    def edit_args(*ops):
        return {"document_id": "d", "expected_revision": "r", "request_id": "req",
                "target_scope": {"bar_from": 1, "bar_to": 2}, "structure_ops": list(ops)}

    def test_pickup_exact_wire_and_order(self):
        for value, digit in ((True, "1"), (False, "0")):
            args = self.edit_args({"op": "set_anacrusis", "enabled": value})
            self.call("gp8_apply_edits", {"ok": True}, **args)
            token = "setanacrusis,%s,0,0,0,-,0" % digit
            self.pipe.assert_called_once_with(101, "apply_edits d r req two_phase all 1-2 all all - " + token,
                                              transport.DEFAULT_WRITE_TIMEOUT)
        args = self.edit_args({"op": "set_anacrusis", "enabled": True}, {"op": "set_section", "bar": 1})
        cmd = server._validate_arguments("gp8_apply_edits", args)["_pipe_command"]
        self.assertTrue(cmd.endswith("setanacrusis,1,0,0,0,-,0;setsection,1,1,-,-,0,-,0"))

    def test_pickup_rejects_non_boolean_extra_keys_and_bad_neighbors(self):
        pickup = {"op": "set_anacrusis", "enabled": True}
        bad = [[dict(pickup, enabled=v)] for v in (0, 1, None, "true", "false", [], {})]
        bad += [[{"op": "set_anacrusis"}], [dict(pickup, bar=1)], [dict(pickup, typo=True)],
                [pickup, {"op": "set_section", "bar": 2, "enabled": False}],
                [pickup, {"op": "unknown"}], [pickup, {"op": "set_section", "bar": "2"}]]
        for ops in bad:
            with self.subTest(ops=ops), self.assertRaises(server.RpcError) as ctx:
                server.tool_call("gp8_apply_edits", self.edit_args(*ops))
            self.assertEqual(ctx.exception.code, -32602)
        with self.assertRaisesRegex(server.RpcError, r"structure_ops\[1\]\.bar"):
            server.tool_call("gp8_apply_edits", self.edit_args(pickup, {"op": "set_section", "bar": "2"}))
        with self.assertRaisesRegex(server.RpcError, r"edits\[0\]"):
            server.tool_call("gp8_apply_edits", {**self.edit_args(), "edits": [pickup]})
        self.pipe.assert_not_called()

    def test_wire_schemas_accept_pickup_and_preserve_catalog_ops(self):
        for compact in (False, True):
            tools = json.loads(json.dumps(schemas.select_tools(compact_schema=compact)))
            self.assertEqual(len(tools), 39)
            props = {t["name"]: t["inputSchema"]["properties"] for t in tools}
            self.assertEqual({name: set(p) for name, p in props.items()}, schemas._ALLOWED_ARGS)
            for name, key in (("gp8_get_document_state", "include_mix"), ("gp8_get_document_state", "include_tabs"),
                              ("gp8_get_score_summary", "include_lint"), ("gp8_open", "new_tab"),
                              ("gp8_attach", "activate")):
                self.assertEqual(props[name][key]["type"], "boolean")
            self.assertEqual(props["gp8_get_document_state"]["track"]["minimum"], 0)
            item = props["gp8_apply_edits"]["structure_ops"]["items"]
            for cap in server._catalog_mcp.load_registry()["capabilities"]:
                if cap["binding"]["array"] == "structure_ops":
                    for example in cap["examples"]:
                        self.assertEqual(check_catalog.validate_schema(example["args"], item), [], cap["id"])
            pickup = {"op": "set_anacrusis", "enabled": True}
            self.assertEqual(check_catalog.validate_schema(pickup, item), [])
            for invalid in ({"op": "set_anacrusis"}, dict(pickup, enabled=1), dict(pickup, bar=1),
                            {"op": "set_section", "bar": 1, "enabled": True}, {"op": "unknown"}):
                self.assertTrue(check_catalog.validate_schema(invalid, item), invalid)


if __name__ == "__main__":
    unittest.main()
