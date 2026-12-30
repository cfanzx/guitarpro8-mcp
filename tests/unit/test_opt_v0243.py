"""Offline v0.24.3 IPC, compatibility, and launch regressions."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "mcp"))

import gp8_handlers_score as score
import gp8_lifecycle as lifecycle
import gp8_mcp_server as server
import gp8_transport as transport


PID = 101
REJECTED = {"ok": False, "error": "invalid_argument"}


class PipeTests(unittest.TestCase):
    def setUp(self):
        self.pipe = self.enterContext(mock.patch.object(server, "pipe_call"))

    def call(self, name, *replies, error=False, **args):
        self.pipe.reset_mock()
        self.pipe.side_effect = replies
        result = server.tool_call(name, {"pid": PID, **args})
        payload = json.loads(result["content"][0]["text"])
        self.assertIs(result["isError"], error, payload)
        return payload

    def assert_commands(self, *commands, timeout=transport.PIPE_TIMEOUT):
        self.assertEqual(self.pipe.call_args_list, [mock.call(PID, cmd, timeout) for cmd in commands])

    def test_combined_document_state_one_call(self):
        native = {"ok": True, "documentId": "d", "revision": "r1", "mixRevision": "mix1",
                  "mix": {"ok": True, "masterEffects": [{"id": "fx", "name": "EQ", "paramCount": 3}],
                          "tracks": []},
                  "tabs": {"ok": True, "currentDocumentId": "d",
                           "documents": [{"documentId": "d", "isCurrent": True, "isDirty": False}]}}
        result = self.call("gp8_get_document_state", native, include_mix=True, include_tabs=True, compact=True)
        self.assert_commands("doc_state - mix mix_compact tabs_compact compact")
        self.assertEqual(result, {**native, "tool": "gp8_get_document_state", "pid": PID})

    def test_mix_compact_override_is_independent_of_document_compact(self):
        mix = {"ok": True, "masterEffects": [{"params": [0.1, 0.2]}]}
        doc = {"ok": True, "documentId": "d", "note": "full", "mix": mix}
        result = self.call("gp8_get_document_state", doc, document_id="d", track=0, include_mix=True,
                           compact=True, mix_compact=False)
        self.assert_commands("doc_state d mix=0 compact")
        self.assertEqual(result["mix"], mix)
        self.assertNotIn("note", result)
        result = self.call("gp8_get_document_state", doc, include_mix=True, mix_compact=True)
        self.assert_commands("doc_state - mix mix_compact")
        self.assertEqual(result["mix"]["masterEffects"], [{"paramCount": 2}])
        self.assertEqual(result["note"], "full")

    def test_legacy_document_state_retries_only_rejected_flags_and_compacts_locally(self):
        doc = {"ok": True, "documentId": "d", "dll": "Gp8HandM25", "dllVersion": "legacy", "note": "n",
               "openedFilePath": "a.gp", "saveFilePath": "a.gp", "isDirtyOk": True, "mixRevision": "old"}
        mix = {"ok": True, "documentId": "d", "mixRevision": "new",
               "masterEffects": [{"id": "master", "params": [1, 2]}],
               "tracks": [{"track": 0, "sounds": [{"effects": [{"id": "fx", "params": []}]}]}]}
        tabs = {"ok": True, "documents": [
            {"documentId": "d", "openedFilePath": "a.gp", "saveFilePath": "a.gp", "isDirtyOk": True},
            {"documentId": "e", "openedFilePath": "b.gp", "saveFilePath": "c.gp", "isDirtyOk": False},
        ]}
        result = self.call("gp8_get_document_state", REJECTED, doc, REJECTED, mix, REJECTED, tabs,
                           include_mix=True, include_tabs=True, compact=True)
        self.assert_commands("doc_state - mix mix_compact tabs_compact compact", "doc_state",
                             "mix_state - - compact", "mix_state -", "list_documents compact", "list_documents")
        self.assertEqual(result, {
            "ok": True, "tool": "gp8_get_document_state", "pid": PID, "documentId": "d",
            "openedFilePath": "a.gp", "isDirtyOk": True, "mixRevision": "new",
            "mix": {"ok": True, "documentId": "d", "mixRevision": "new",
                    "masterEffects": [{"id": "master", "paramCount": 2}],
                    "tracks": [{"track": 0, "sounds": [{"effects": [{"id": "fx", "paramCount": 0}]}]}]},
            "tabs": {"ok": True, "documents": [
                {"documentId": "d", "openedFilePath": "a.gp"},
                {"documentId": "e", "openedFilePath": "b.gp", "saveFilePath": "c.gp", "isDirtyOk": False},
            ]},
        })

    def test_legacy_track_filter_keeps_document_guard(self):
        doc = {"ok": True, "documentId": "d", "openedFilePath": "a.gp", "saveFilePath": "b.gp"}
        mix = {"ok": True, "documentId": "d", "tracks": [{"track": 2}]}
        result = self.call("gp8_get_document_state", REJECTED, doc, REJECTED, mix, document_id="d",
                           include_mix=True, track=2, compact=True)
        self.assert_commands("doc_state d mix=2 mix_compact compact", "doc_state d",
                             "mix_state d 2 compact", "mix_state d 2")
        self.assertEqual(result["mix"], mix)
        self.assertEqual(result["saveFilePath"], "b.gp")

    def test_only_exact_legacy_flag_echo_can_retry_a_document_mismatch(self):
        for name, args, cmd, key in (
            ("gp8_get_document_state", {"compact": True}, "doc_state d compact", "requestedDocumentId"),
            ("gp8_get_score_summary", {"include_lint": True}, "score_summary d lint", "expected"),
        ):
            with self.subTest(name=name):
                mismatch = {"ok": False, "error": "document_id_mismatch", key: "d"}
                result = self.call(name, mismatch, document_id="d", error=True, **args)
                self.assert_commands(cmd)
                self.assertEqual(result["error"], "document_id_mismatch")
                echoed = {**mismatch, key: cmd.split(" ", 1)[1]}
                self.call(name, echoed, {"ok": True, "documentId": "d"}, document_id="d", **args)
                self.assert_commands(cmd, cmd.rsplit(" ", 1)[0])

    def test_new_flags_are_strict_and_validated_before_io(self):
        with mock.patch.object(server, "_resolve_pid") as resolve:
            for name, base, key in (
                ("gp8_get_document_state", {}, "compact"),
                ("gp8_get_document_state", {"include_mix": True}, "mix_compact"),
                ("gp8_save", {"document_id": "d"}, "compact"),
                ("gp8_set_stylesheet", {"document_id": "d", "header_diagrams": "hidden"}, "compact"),
            ):
                for value in ("yes", "false", 1, 0, None):
                    with self.subTest(tool=name, key=key, value=value), self.assertRaisesRegex(
                            server.RpcError, key + " must be a boolean") as raised:
                        server.tool_call(name, {**base, key: value})
                    self.assertEqual(raised.exception.code, -32602)
            for args in ({}, {"include_mix": False}):
                with self.assertRaisesRegex(server.RpcError, "mix_compact requires include_mix") as raised:
                    server.tool_call("gp8_get_document_state", {**args, "mix_compact": True})
                self.assertEqual(raised.exception.code, -32602)
            resolve.assert_not_called()
        self.pipe.assert_not_called()

    def test_new_flags_default_false_in_both_schema_profiles(self):
        for compact in (False, True):
            tools = {t["name"]: t["inputSchema"] for t in server.select_tools(compact_schema=compact)}
            for name in ("gp8_get_document_state", "gp8_save", "gp8_set_stylesheet"):
                schema = tools[name]
                for key in (("compact", "mix_compact") if name == "gp8_get_document_state" else ("compact",)):
                    with self.subTest(compact=compact, name=name, key=key):
                        self.assertNotIn(key, schema.get("required", []))
                        self.assertEqual(schema["properties"][key]["type"], "boolean")
                        self.assertIs(schema["properties"][key]["default"], False)

    def test_native_summary_is_not_compacted_or_linted_twice(self):
        native = {"ok": True, "cmd": "score_summary", "compact": True, "masterBarCount": 4,
                  "masterBarChanges": [{"bar": 1, "timeSignature": "4/4"}, {"bar": 3, "repeatStart": True}],
                  "lint": {"ok": False, "warningCount": 1,
                           "warnings": [{"code": "fermata_in_last_bar", "bar": 4}]}}
        with mock.patch.object(score, "_compute_score_lint") as lint, \
             mock.patch.object(score, "_compact_score_summary_payload") as compact:
            result = self.call("gp8_get_score_summary", native, compact=True, include_lint=True)
        self.assert_commands("score_summary - compact lint")
        lint.assert_not_called()
        compact.assert_not_called()
        self.assertEqual(result, {**native, "tool": "gp8_get_score_summary", "pid": PID})

    def test_legacy_summary_lints_before_dropping_master_bars(self):
        raw = {"ok": True, "title": "Demo", "masterBars": [
            {"bar": i, "timeSignature": {"numerator": beats, "denominator": 4}, "hasFermata": i == 3}
            for i, beats in enumerate((4, 4, 3), 1)
        ]}
        result = self.call("gp8_get_score_summary", REJECTED, raw, compact=True, include_lint=True)
        self.assert_commands("score_summary - compact lint", "score_summary")
        self.assertIs(result["compact"], True)
        self.assertNotIn("masterBars", result)
        self.assertEqual(result["masterBarCount"], 3)
        self.assertEqual(result["masterBarChanges"], [{"bar": 1, "timeSignature": "4/4"},
                                                      {"bar": 3, "timeSignature": "3/4"}])
        self.assertEqual(result["lint"]["warningCount"], 1)
        warning, = result["lint"]["warnings"]
        self.assertEqual((warning["code"], warning["bar"]), ("fermata_in_last_bar", 3))

    def check_compact_write(self, name, args, command, kept, omitted):
        compact = {"ok": True, "documentId": "d", **kept}
        full = {**compact, **omitted}
        for legacy in (False, True):
            with self.subTest(legacy=legacy):
                replies = (REJECTED, full) if legacy else (compact,)
                result = self.call(name, *replies, document_id="d", compact=True, **args)
                expected = [command + " compact"]
                if legacy:
                    expected.append(command)
                self.assert_commands(*expected, timeout=transport.DEFAULT_WRITE_TIMEOUT)
                self.assertEqual(result, {**compact, "tool": name, "pid": PID})
        result = self.call(name, full, document_id="d", compact=False, **args)
        self.assert_commands(command, timeout=transport.DEFAULT_WRITE_TIMEOUT)
        self.assertEqual(result, {**full, "tool": name, "pid": PID})

    def test_save_compact_keeps_save_and_undo_results(self):
        self.check_compact_write(
            "gp8_save", {"force": True, "clear_undo": True}, "save d force clear_undo",
            {"cmd": "save", "saved": True, "forced": True, "isDirtyAfter": False, "fileSizeAfter": 853,
             "undoCleared": True, "undoCountAfter": 0, "redoCountAfter": 0, "saveFilePath": "a.gp"},
            {"dll": "Gp8HandM25", "dllVersion": "legacy", "note": "saved", "isDirtyBefore": True,
             "undoCountBefore": 12, "redoCountBefore": 1, "undoRemainingBefore": 30})

    def test_stylesheet_compact_keeps_readback(self):
        self.check_compact_write(
            "gp8_set_stylesheet", {"score_diagrams": "gone"}, "set_stylesheet d - gone - - -",
            {"cmd": "set_stylesheet", "changed": True, "after": {"scoreDiagrams": "gone"},
             "isDirtyAfter": True, "notified": True},
            {"before": {"scoreDiagrams": "visible"}, "isDirtyBefore": False})

    def test_failed_or_unconfirmed_compact_writes_are_never_replayed(self):
        for name, args, command, error in (
            ("gp8_save", {}, "save d compact", "save_not_effective"),
            ("gp8_set_stylesheet", {"score_diagrams": "gone"},
             "set_stylesheet d - gone - - - compact", "stylesheet_notification_failed"),
        ):
            with self.subTest(name=name):
                failure = {"ok": False, "error": error, "isDirtyBefore": True, "detail": "check readback"}
                result = self.call(name, failure, document_id="d", compact=True, error=True, **args)
                self.assert_commands(command, timeout=transport.DEFAULT_WRITE_TIMEOUT)
                self.assertEqual(result, {**failure, "tool": name, "pid": PID})
                timeout = transport.PipeFailure("pipe_timeout", "unknown outcome")
                result = self.call(name, timeout, document_id="d", compact=True, error=True, **args)
                self.assert_commands(command, timeout=transport.DEFAULT_WRITE_TIMEOUT)
                self.assertEqual(result["error"], "pipe_timeout")

    def test_automation_guard_prefers_lite_and_preserves_legacy_detection(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "copy.gp"
            with zipfile.ZipFile(path, "w") as gp:
                gp.writestr("Content/score.gpif", "<GPIF><MasterTrack><Automation><Type>DSPParam_01</Type>"
                            "</Automation></MasterTrack></GPIF>")
            doc = {"ok": True, "documentId": "d", "openedFilePath": str(path)}
            for replies, commands in [([doc], ["doc_state d lite"]),
                                      ([REJECTED, doc], ["doc_state d lite", "doc_state d"])]:
                with self.subTest(commands=commands):
                    self.pipe.reset_mock()
                    self.pipe.side_effect = replies
                    guard = server._automation_guard(PID, "d", master=True)
                    self.assert_commands(*commands)
                    self.assertEqual(guard, {"status": "present", "types": ["DSPParam_01"], "reason": "ok"})

    def test_status_reuses_one_listening_probe_per_pid(self):
        inspect = mock.create_autospec(transport.inspect_guitarpro_process,
                                      side_effect=transport.inspect_guitarpro_process)
        with mock.patch.object(server, "list_guitarpro_pids", return_value=[101, 202]), \
             mock.patch.object(server, "pipe_listening", side_effect=[False, True]) as probe, \
             mock.patch.object(transport, "pipe_listening") as duplicate, \
             mock.patch.object(transport, "inspect_guitarpro_process", inspect), \
             mock.patch.object(transport, "_u32"), mock.patch.object(transport, "_process_uptime", return_value=45):
            status = server.tool_gp8_status({})
        self.assertEqual(probe.call_args_list, [mock.call(101), mock.call(202)])
        self.assertEqual(inspect.call_args_list, [mock.call(101, listening=False), mock.call(202, listening=True)])
        duplicate.assert_not_called()
        self.assertEqual([p["likely_zombie"] for p in status["guitarpro_processes"]], [True, False])
        self.pipe.assert_not_called()

    def test_status_accepts_pid_only_inspector(self):
        def legacy(pid):
            return {"window_title": "Score %d" % pid}

        with mock.patch.object(server, "pipe_listening", return_value=True) as probe, \
             mock.patch.object(transport, "inspect_guitarpro_process", legacy):
            status = self.call("gp8_status", {"ok": True})
        probe.assert_called_once_with(PID)
        self.assert_commands("ping")
        self.assertEqual(status["guitarpro_processes"][0]["window_title"], "Score 101")
        self.assertTrue(status["ping"]["ok"])


class LifecycleTests(unittest.TestCase):
    def test_polling_starts_at_50_ms_and_backs_off_to_250_ms(self):
        path = os.path.realpath("copy.gp")
        new = {"documentId": "new", "openedFilePath": path, "revision": "r"}
        with mock.patch.object(lifecycle, "time") as clock, \
             mock.patch.object(lifecycle, "_list_documents", side_effect=[[]] * 27 + [[new]]) as poll:
            clock.monotonic.return_value = 0
            result = lifecycle._wait_for_tab(PID, {"old"}, path, False)
        self.assertEqual(result, new)
        self.assertEqual(poll.call_count, 28)
        self.assertEqual(clock.sleep.call_args_list,
                         [mock.call(0.05)] * 10 + [mock.call(0.10)] * 15 + [mock.call(0.25)] * 2)

    def test_open_tab_hashes_source_again_only_if_stat_changes(self):
        copyfile = lifecycle.shutil.copyfile

        def copy_then_change(src, dst):
            copyfile(src, dst)
            if change != "none":
                # Vary each stat field independently, even on coarse filesystems.
                old = os.stat(src)
                Path(src).write_bytes(b"edit" if change == "mtime" else b"longer source")
                mtime = old.st_mtime_ns + (10_000_000_000 if change == "mtime" else 0)
                os.utime(src, ns=(old.st_atime_ns, mtime))

        for change in ("none", "size", "mtime"):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as tmp, \
                 mock.patch.dict(os.environ, {"TEMP": tmp}), \
                 mock.patch.object(lifecycle, "_live_load_session", return_value=None), \
                 mock.patch.object(lifecycle, "_live_save_session") as save, \
                 mock.patch.object(lifecycle, "_resolve_gp_exe", return_value="GuitarPro.exe"), \
                 mock.patch.object(lifecycle, "_list_documents", return_value=[]), \
                 mock.patch.object(lifecycle, "_live_open_in_existing_window",
                                   return_value=({"documentId": "new"}, None)) as launch, \
                 mock.patch.object(lifecycle.shutil, "copyfile", side_effect=copy_then_change), \
                 mock.patch.object(lifecycle, "_sha256", wraps=lifecycle._sha256) as digest:
                src = Path(tmp) / "src.gp"
                src.write_bytes(b"orig")
                result = lifecycle._open_tab(PID, str(src))
                copy = result["workingCopyPath"]
                self.assertEqual(Path(copy).read_bytes(), b"orig")
                expected = [mock.call(str(src)), mock.call(copy)]
                if change == "none":
                    self.assertTrue(result["ok"], result)
                    self.assertEqual(result["sourceSha256"], hashlib.sha256(b"orig").hexdigest())
                    launch.assert_called_once()
                    save.assert_called_once()
                else:
                    expected.append(mock.call(str(src)))
                    self.assertEqual(result["error"], "working_copy_hash_mismatch")
                    launch.assert_not_called()
                    save.assert_not_called()
                self.assertEqual(digest.call_args_list, expected)


class LauncherTests(unittest.TestCase):
    def test_launchers_share_detached_cim_helper_and_keep_fallback(self):
        # Static only: never source a launcher or create a process in the unit suite.
        common = (ROOT / "scripts/common-launch.ps1").read_text(encoding="utf-8-sig")
        self.assertIn("function Start-DetachedCimProcess", common)
        self.assertIn("New-CimInstance -ClassName Win32_ProcessStartup", common)
        self.assertIn("Invoke-CimMethod -ClassName Win32_Process -MethodName Create", common)
        self.assertIn("EnvironmentVariables", common)
        self.assertIn("ShowWindow = $ShowWindow", common)
        self.assertIn("return [int]$result.ProcessId", common)
        for script, relative, show, label in (
            ("start-m25.ps1", r"scripts\common-launch.ps1", 1, "GP8"),
            ("mcp/start-mcp-server.ps1", r"..\scripts\common-launch.ps1", 0, "Python"),
        ):
            with self.subTest(script=script):
                text = (ROOT / script).read_text(encoding="utf-8-sig")
                self.assertIn(". (Join-Path $PSScriptRoot '%s')" % relative, text)
                self.assertNotIn("Invoke-CimMethod", text)
                self.assertRegex(text, rf"Start-DetachedCimProcess\b[^\n]+-ShowWindow {show} -Label {label}\b")
                self.assertLess(text.index("Get-Process -Id $childId"), text.index("Start-Process -FilePath"))


if __name__ == "__main__":
    unittest.main()
