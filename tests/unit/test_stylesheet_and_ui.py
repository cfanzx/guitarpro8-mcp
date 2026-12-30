"""Offline MCP contract for the score stylesheet and its existing UI readback."""
import json
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
for directory in ("mcp", "catalog"):
    sys.path.insert(0, str(ROOT / directory))

import check_catalog
import gp8_mcp_server as server
import gp8_tool_schemas as schemas
import gp8_transport as transport


class StylesheetTests(unittest.TestCase):
    def setUp(self):
        self.pipe = self.enterContext(mock.patch.object(server, "pipe_call", return_value={"ok": True}))
        self.resolve = self.enterContext(mock.patch.object(server, "_resolve_pid", return_value=101))

    def test_write_commands(self):
        cases = [
            ({"header_diagrams": "hidden"}, "hidden - - - -"),
            ({"hide_empty_staves": "never", "score_diagrams": "gone", "header_chord_names": "auto"},
             "- gone auto - never"),
            ({"score_chord_names": "clear"}, "- - - clear -"),
            ({"header_diagrams": "clear", "score_diagrams": "visible", "header_chord_names": "hidden",
              "score_chord_names": "auto", "hide_empty_staves": "after_first_system"},
             "clear visible hidden auto after_first_system"),
        ]
        for fields, tokens in cases:
            with self.subTest(fields=fields):
                self.pipe.reset_mock()
                result = server.tool_call("gp8_set_stylesheet", {"pid": 101, "document_id": "d1", **fields})
                self.assertFalse(result["isError"])
                self.resolve.assert_called_with(101)
                self.pipe.assert_called_once_with(101, "set_stylesheet d1 " + tokens,
                                                  transport.DEFAULT_WRITE_TIMEOUT)

    def test_empty_patch_rejected_before_pid_lookup(self):
        for flags in ({}, {"compact": True}, {"compact": False, "pid": 101}):
            with self.subTest(flags=flags), self.assertRaises(server.RpcError) as ctx:
                server.tool_call("gp8_set_stylesheet", {"document_id": "d1", **flags})
            self.assertEqual(ctx.exception.code, -32602)
            self.assertEqual(ctx.exception.message, "Invalid params: at least one stylesheet field is required")
        self.resolve.assert_not_called()
        self.pipe.assert_not_called()

    def test_invalid_arguments_do_not_reach_gp8(self):
        valid = {"document_id": "d1", "header_diagrams": "visible"}
        invalid = [
            {"header_diagrams": "visible"},
            *({**valid, "document_id": value} for value in (None, 1, "", "d1 d2", "d1\n", "d1\x00")),
            *({**valid, "pid": value} for value in (None, "101", True, 0, -1)),
            *({**valid, "header_diagrams": value} for value in ("invisible", "-", None, 0, True, [], {})),
            {**valid, "score_diagrams": "auto"}, {**valid, "header_chord_names": "gone"},
            {**valid, "score_chord_names": "never"}, {**valid, "hide_empty_staves": "hidden"},
            {**valid, "unknown": "clear"},
        ]
        for args in invalid:
            with self.subTest(args=args), self.assertRaises(server.RpcError) as ctx:
                server.tool_call("gp8_set_stylesheet", args)
            self.assertEqual(ctx.exception.code, -32602)
        self.resolve.assert_not_called()
        self.pipe.assert_not_called()

    def test_ui_state_preserves_stylesheet(self):
        style = {"ok": True, "headerDiagrams": "hidden", "scoreDiagrams": "gone",
                 "headerChordNames": "visible", "scoreChordNames": "auto", "hideEmptyStaves": "all_systems"}
        self.pipe.return_value = {"ok": True, "stylesheet": style, "views": []}
        result = server.tool_call("gp8_get_ui_state", {"document_id": "d1"})
        self.assertFalse(result["isError"])
        self.assertEqual(json.loads(result["content"][0]["text"])["stylesheet"], style)
        self.pipe.assert_called_once_with(101, "ui_state d1", transport.PIPE_TIMEOUT)

    def test_rpc_preserves_native_result_and_failure_without_retry(self):
        for native in ({"ok": True, "changed": True, "notified": True, "isDirtyBefore": False,
                        "isDirtyAfter": True, "after": {"headerDiagrams": "visible"}},
                       {"ok": False, "error": "stylesheet_notification_failed", "detail": "stylesheet already written"}):
            with self.subTest(native=native):
                self.pipe.reset_mock()
                self.pipe.return_value = native
                reply = server.handle_rpc({"jsonrpc": "2.0", "method": "tools/call", "id": 1,
                                           "params": {"name": "gp8_set_stylesheet",
                                                      "arguments": {"document_id": "d1", "header_diagrams": "clear"}}})
                result = reply["result"]
                self.assertEqual(result["isError"], not native["ok"])
                self.assertEqual(json.loads(result["content"][0]["text"]),
                                 {**native, "tool": "gp8_set_stylesheet", "pid": 101})
                self.resolve.assert_called_with(None)
                self.pipe.assert_called_once_with(101, "set_stylesheet d1 clear - - - -",
                                                  transport.DEFAULT_WRITE_TIMEOUT)

    def test_full_and_compact_wire_schemas(self):
        diagrams = ["visible", "hidden", "gone", "clear"]
        names = ["visible", "hidden", "auto", "clear"]
        fields = {"header_diagrams": diagrams, "score_diagrams": diagrams,
                  "header_chord_names": names, "score_chord_names": names,
                  "hide_empty_staves": ["after_first_system", "all_systems", "never", "clear"]}
        for compact in (False, True):
            tools = json.loads(json.dumps(schemas.select_tools(compact_schema=compact)))
            by_name = {t["name"]: t for t in tools}
            self.assertIn("stylesheet", by_name["gp8_get_ui_state"]["description"])
            self.assertNotIn("gp8_get_stylesheet", by_name)
            tool = by_name["gp8_set_stylesheet"]
            self.assertEqual(tool["annotations"], by_name["gp8_set_view_zoom"]["annotations"])
            self.assertFalse(tool["annotations"]["readOnlyHint"])
            schema = tool["inputSchema"]
            self.assertEqual(set(schema["properties"]), schemas._ALLOWED_ARGS[tool["name"]])
            self.assertEqual(schema["required"], ["document_id"])
            props = schema["properties"]
            self.assertEqual(props["compact"]["type"], "boolean")
            self.assertIs(props["compact"]["default"], False)
            if compact:
                # The lean advertisement delegates these constraints to the write handler.
                self.assertNotIn("additionalProperties", schema)
                self.assertNotIn("anyOf", schema)
                self.assertNotIn("pattern", props["document_id"])
            else:
                self.assertIs(schema["additionalProperties"], False)
                self.assertTrue(check_catalog.validate_schema({"document_id": "d1", "pid": 101}, schema))
                self.assertEqual({rule["required"][0] for rule in schema["anyOf"]}, set(fields))
            for field, values in fields.items():
                self.assertEqual(props[field]["type"], "string")
                if compact:
                    self.assertNotIn("enum", props[field])
                else:
                    self.assertEqual(props[field]["enum"], values)
                for value in values:
                    self.assertEqual(check_catalog.validate_schema({"document_id": "d1", field: value}, schema), [])
            self.assertEqual(check_catalog.validate_schema(
                {"document_id": "d1", "header_diagrams": "clear", "hide_empty_staves": "never"}, schema), [])


if __name__ == "__main__":
    unittest.main()
