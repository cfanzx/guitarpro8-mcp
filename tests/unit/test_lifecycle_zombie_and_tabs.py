"""Offline Win32 and JSON-RPC lifecycle tests. Only isolated test files are real."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "mcp"))
import gp8_mcp_server as S
import gp8_lifecycle as L
import gp8_transport as T


PID = 4242


class ProcessInspectionTests(unittest.TestCase):
    def setUp(self):
        self.k32 = self.enterContext(mock.patch.object(T, "_k32"))
        self.u32 = self.enterContext(mock.patch.object(T, "_u32"))
        self.pipe = self.enterContext(mock.patch.object(T, "pipe_listening", return_value=False))
        self.enterContext(mock.patch.object(T.time, "time", return_value=1700000000.0))
        self.k32.OpenProcess.return_value = 123
        self.k32.GetProcessTimes.side_effect = self.process_times
        self.age = 20.0

    def process_times(self, handle, creation, exit_time, kernel, user):
        ticks = 116444736000000000 + int((1700000000 - self.age) * 10_000_000)
        creation._obj.dwLowDateTime = ticks & 0xffffffff
        creation._obj.dwHighDateTime = ticks >> 32
        return True

    def test_uptime_boundary_and_pipe(self):
        for age, pipe, zombie in [(19.9, False, False), (20, False, True),
                                  (300, False, True), (300, True, False)]:
            with self.subTest(age=age, pipe=pipe):
                self.age = age
                self.pipe.return_value = pipe
                info = T.inspect_guitarpro_process(PID)
                self.assertAlmostEqual(info.pop("uptime_sec"), age, places=5)
                self.assertEqual(info, {"pid": PID, "pipe": T.pipe_name(PID), "pipe_listening": pipe,
                                        "has_visible_window": False, "window_title": "",
                                        "responding": None, "likely_zombie": zombie})
        self.k32.OpenProcess.assert_called_with(0x1000, False, PID)
        self.assertEqual(self.k32.CloseHandle.call_args_list, [mock.call(123)] * 4)

    def test_visible_window_even_when_hung_or_untitled(self):
        def enum_windows(callback, arg):
            for hwnd in (10, 11, 12):
                if not callback(hwnd, arg):
                    break
            return True

        def get_pid(hwnd, owner):
            owner._obj.value = PID if hwnd != 10 else 9000
            return 1

        def get_title(hwnd, buf, size):
            buf.value = title
            return len(title)

        self.u32.EnumWindows.side_effect = enum_windows
        self.u32.GetWindowThreadProcessId.side_effect = get_pid
        self.u32.IsWindowVisible.side_effect = lambda hwnd: hwnd != 11
        self.u32.GetWindowTextW.side_effect = get_title
        for title, responding in [("乐谱.gp", False), ("", True)]:
            self.u32.SendMessageTimeoutW.return_value = int(responding)
            info = T.inspect_guitarpro_process(PID)
            self.assertTrue(info["has_visible_window"])
            self.assertEqual(info["window_title"], title)
            self.assertIs(info["responding"], responding)
            self.assertFalse(info["likely_zombie"])
            self.u32.SendMessageTimeoutW.assert_called_with(12, 0, 0, 0, 2, 500, mock.ANY)

    def test_access_denied_and_unknown_uptime(self):
        self.u32.EnumWindows.side_effect = PermissionError()
        self.k32.OpenProcess.return_value = None
        self.pipe.side_effect = PermissionError()
        info = T.inspect_guitarpro_process(PID)
        self.assertIsNone(info["uptime_sec"])
        self.assertTrue(info["likely_zombie"])
        self.k32.CloseHandle.assert_not_called()
        self.k32.OpenProcess.return_value = 123
        self.k32.GetProcessTimes.side_effect = PermissionError()
        self.pipe.side_effect = None
        self.pipe.return_value = True
        self.assertFalse(T.inspect_guitarpro_process(PID)["likely_zombie"])
        self.k32.CloseHandle.assert_called_once_with(123)


class LifecycleTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.src = self.tmp / "乐谱 test.gp"
        self.src.write_bytes(b"original GP file")
        self.wc = self.tmp / "previous.gp"
        self.wc.write_bytes(b"managed copy")
        self.exe = self.tmp / "GuitarPro.exe"
        self.exe.touch()
        self.session = self.tmp / "p0b-session.json"
        self.enterContext(mock.patch.object(L, "_P0B_SESSION", str(self.session)))
        self.enterContext(mock.patch.dict(os.environ, {"GP8_EXE": str(self.exe), "TEMP": str(self.tmp)}))
        self.pids = self.enterContext(mock.patch.object(S, "list_guitarpro_pids", return_value=[PID]))
        self.listening = self.enterContext(mock.patch.object(S, "pipe_listening", return_value=True))
        self.healthy = {"pid": PID, "pipe_listening": True, "likely_zombie": False}
        self.inspect = self.enterContext(mock.patch.object(S, "inspect_guitarpro_process",
                                                           return_value=self.healthy, create=True))
        self.pipe = self.enterContext(mock.patch.object(S, "pipe_call"))
        self.ps = self.enterContext(mock.patch.object(S, "_p0b_run_ps", return_value=(False, "test", "mock")))
        self.launch = self.enterContext(mock.patch.object(S, "_p0b_launch", side_effect=AssertionError("restart")))
        self.popen = self.enterContext(mock.patch.object(L, "_launch_open_forwarder", return_value=42))
        self.sleep = self.enterContext(mock.patch.object(L.time, "sleep"))
        self.old = {"pid": PID, "documentId": "old", "tag": "managed-launch",
                    "workingCopyPath": str(self.wc), "sourcePath": str(self.src), "exe": str(self.exe)}
        self.state = {"ok": True, "documentId": "old", "openedFilePath": str(self.wc),
                      "isDirty": False, "isDirtyOk": True, "revision": "rev-old"}

    def call(self, name, **args):
        result = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                               "params": {"name": name, "arguments": args}})
        self.assertNotIn("error", result, result)
        rpc = result["result"]
        payload = json.loads(rpc["content"][0]["text"])
        self.assertEqual(rpc["isError"], not payload["ok"])
        return payload

    def assert_no_process_change(self):
        self.ps.assert_not_called()
        self.launch.assert_not_called()
        self.popen.assert_not_called()

    def test_strict_bool_and_activation_target_before_io(self):
        for name, key in [("gp8_open", "new_tab"), ("gp8_attach", "activate"),
                          ("gp8_reopen", "same_window"), ("gp8_reopen", "close_only")]:
            for value in ("false", 0, 1, None):
                with self.subTest(name=name, value=value), self.assertRaisesRegex(T.RpcError, key):
                    S.tool_call(name, {key: value})
        for target in (None, "", "doc\nsave", "doc extra", 1):
            with self.assertRaisesRegex(T.RpcError, "document_id"):
                S.tool_call("gp8_attach", {"document_id": target, "activate": True})
        self.pids.assert_not_called()
        self.pipe.assert_not_called()
        self.assert_no_process_change()

    def test_zombie_open_and_attach_never_kill_or_launch(self):
        zombie = {"pid": PID, "pipe_listening": False, "likely_zombie": True, "uptime_sec": 45}
        self.listening.return_value = False
        self.inspect.return_value = zombie
        for name, args in [("gp8_open", {"path": str(self.src), "new_tab": True}),
                           ("gp8_open", {"path": str(self.src)}), ("gp8_attach", {"pid": PID})]:
            result = self.call(name, **args)
            self.assertEqual(result["error"], "gp8_zombie_process_detected")
            self.assertEqual(result["guitarpro_processes"], [zombie])
        self.pipe.assert_not_called()
        self.assert_no_process_change()

    def test_fresh_process_and_ambiguous_listeners(self):
        self.listening.return_value = False
        self.inspect.return_value = dict(self.healthy, pipe_listening=False, uptime_sec=2)
        result = self.call("gp8_attach")
        self.assertEqual(result["error"], "attach_pipe_missing")
        self.assertEqual(result["guitarpro_processes"][0]["uptime_sec"], 2)
        self.assertEqual(self.call("gp8_open", path=str(self.src), new_tab=True)["error"], "gp8_already_running")
        self.pids.return_value = [PID, PID + 1]
        self.inspect.side_effect = lambda pid: dict(self.healthy, pid=pid)
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertEqual(result["error"], "gp8_already_running")
        self.assertEqual(len(result["guitarpro_processes"]), 2)
        self.assert_no_process_change()

    def test_default_open_still_refuses_healthy_instance(self):
        self.assertEqual(self.call("gp8_open", path=str(self.src))["error"], "gp8_already_running")
        self.assert_no_process_change()

    def test_new_tab_matches_both_new_id_and_isolated_path(self):
        L._p0b_save_session(self.old)
        del os.environ["GP8_EXE"]  # resolve from the existing managed session
        before = hashlib.sha256(self.src.read_bytes()).hexdigest()

        def pipe(pid, cmd, timeout):
            self.assertEqual(pid, PID)
            if not self.popen.called:
                self.assertEqual(cmd, "list_documents")
                return {"ok": True, "count": 1, "documents": [self.state]}
            copy = self.popen.call_args.args[1]
            if cmd == "doc_state":
                return {"ok": True, "documentId": "new", "openedFilePath": copy, "revision": "rev-new"}
            self.assertEqual(cmd, "list_documents")
            self.assertLessEqual(timeout, 20.0)
            if not self.sleep.called:
                return {"ok": True, "documents": [dict(self.state, openedFilePath=copy),
                                                   {"documentId": "unrelated", "openedFilePath": str(self.src)}]}
            return {"ok": True, "documents": [self.state, {"documentId": "new", "isCurrent": True,
                                                            "openedFilePath": copy, "saveFilePath": copy}]}

        self.pipe.side_effect = pipe
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertTrue(result["ok"], result)
        copy = Path(result["workingCopyPath"])
        self.assertEqual(copy.parent.parent, self.tmp)
        self.assertTrue(copy.parent.name.startswith("gp8-m25-"))
        self.assertEqual(copy.name, "00-" + self.src.name)
        self.assertEqual(hashlib.sha256(copy.read_bytes()).hexdigest(), before)
        self.assertEqual(hashlib.sha256(self.src.read_bytes()).hexdigest(), before)
        self.assertFalse(copy.samefile(self.src))
        self.popen.assert_called_once_with(str(self.exe), str(copy))
        self.ps.assert_not_called()
        self.launch.assert_not_called()
        session = json.loads(self.session.read_text(encoding="utf-8"))
        self.assertEqual(session["pid"], PID)
        self.assertEqual(session["tag"], self.old["tag"])
        self.assertEqual(session["documentId"], "new")
        self.assertEqual(session["revision"], "rev-new")
        self.assertEqual(session["workingCopyPath"], str(copy))
        self.assertEqual(session["savePath"], str(copy))
        self.assertEqual(session["sourcePath"], str(self.src))
        self.assertEqual([tab["documentId"] for tab in session["managedTabs"]], ["old", "new"])
        self.assertNotIn("managedTabs", session["managedTabs"][-1])

    def test_old_dll_falls_back_to_doc_state_without_adopting_process(self):
        def pipe(pid, cmd, timeout):
            if cmd == "list_documents":
                return {"ok": False, "error": "unknown_cmd"}
            self.assertEqual(cmd, "doc_state")
            if not self.popen.called:
                return self.state
            return {"ok": True, "documentId": "new", "saveFilePath": self.popen.call_args.args[1]}

        self.pipe.side_effect = pipe
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertTrue(result["ok"], result)
        self.assertEqual(result["documentId"], "new")
        self.assertEqual([c.args[1] for c in self.pipe.call_args_list], ["list_documents", "doc_state", "doc_state"])
        self.assertIsNone(L._p0b_load_session()["tag"])
        self.pipe.side_effect = [dict(self.state, documentId="new", openedFilePath=result["workingCopyPath"]),
                                 {"ok": False, "error": "unknown_cmd"},
                                 {"ok": False, "error": "unknown_cmd"}]
        self.assertEqual(self.call("gp8_reopen")["error"], "no_managed_instance")
        self.ps.assert_not_called()

    def test_successive_opens_use_unique_copies_and_only_the_listening_pid(self):
        L._p0b_save_session(self.old)
        self.pids.return_value = [PID - 1, PID]
        self.inspect.side_effect = lambda pid: {"pid": pid, "pipe_listening": pid == PID, "likely_zombie": pid != PID}
        docs = [self.state]

        def forward(exe, working_copy):
            docs.append({"documentId": "tab%d" % len(docs), "openedFilePath": working_copy})
            return 42

        def pipe(pid, cmd, timeout):
            self.assertEqual((pid, cmd), (PID, "list_documents"))
            return {"ok": True, "documents": list(docs)}

        self.popen.side_effect = forward
        self.pipe.side_effect = pipe
        for index in (1, 2):
            result = self.call("gp8_open", path=str(self.src), new_tab=True)
            self.assertEqual(result["documentId"], "tab%d" % index)
        session = L._p0b_load_session()
        self.assertEqual(session["tag"], self.old["tag"])
        tabs = session["managedTabs"]
        self.assertEqual([tab["documentId"] for tab in tabs], ["old", "tab1", "tab2"])
        self.assertEqual(len({tab["workingCopyPath"] for tab in tabs}), 3)
        self.assertTrue(all("managedTabs" not in tab for tab in tabs))
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_rejects_original_save_target_despite_matching_opened_path(self):
        def pipe(pid, cmd, timeout):
            docs = [self.state]
            if self.popen.called:
                docs.append({"documentId": "new", "openedFilePath": self.popen.call_args.args[1],
                             "saveFilePath": str(self.src)})
            return {"ok": True, "documents": docs}

        self.pipe.side_effect = pipe
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertEqual(result["error"], "new_tab_timeout")
        self.assertFalse(self.session.exists())
        self.assertEqual(self.src.read_bytes(), b"original GP file")
        self.popen.assert_called_once()

    def test_timeout_does_not_resend_open_or_replace_session(self):
        L._p0b_save_session(self.old)
        self.pipe.return_value = {"ok": True, "documents": [self.state]}
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertEqual(result["error"], "new_tab_timeout")
        self.assertEqual(L._p0b_load_session(), self.old)
        self.popen.assert_called_once()
        self.assertLessEqual(self.sleep.call_count, 80)
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_failed_snapshot_prevents_open(self):
        self.pipe.side_effect = T.PipeFailure("pipe_timeout", "busy")
        result = self.call("gp8_open", path=str(self.src), new_tab=True)
        self.assertEqual(result["error"], "document_snapshot_failed")
        self.assert_no_process_change()

    def test_attach_is_read_only_unless_explicitly_activated(self):
        for extra in ({}, {"activate": False}, {"activate": True}):
            self.pipe.reset_mock()
            activate = extra.get("activate", False)
            self.pipe.side_effect = ([{"ok": True}, {"ok": True, "versionGateOk": True}]
                                     + ([{"ok": True, "isCurrent": True}] if activate else []) + [self.state])
            result = self.call("gp8_attach", document_id="old", **extra)
            self.assertTrue(result["ok"], result)
            self.assertIs(result["readOnly"], not activate)
            self.assertIs(result["activated"], activate)
            expected = ["ping", "version_gate"] + (["activate_document old"] if activate else []) + ["doc_state"]
            self.assertEqual([c.args[1] for c in self.pipe.call_args_list], expected)
        self.assertFalse(self.session.exists())
        self.assert_no_process_change()

    def test_activation_requires_gate_and_current_id(self):
        self.pipe.side_effect = [{"ok": True}, {"ok": True, "versionGateOk": False}]
        self.assertEqual(self.call("gp8_attach", document_id="target", activate=True)["error"], "version_gate_failed")
        self.assertEqual(self.pipe.call_count, 2)
        self.pipe.side_effect = [{"ok": True}, {"ok": True, "versionGateOk": True}, {"ok": True}, self.state]
        result = self.call("gp8_attach", document_id="target", activate=True)
        self.assertEqual(result["error"], "document_id_mismatch")
        self.assert_no_process_change()

    def test_activation_lost_reply_is_not_retried(self):
        self.pipe.side_effect = [{"ok": True}, {"ok": True, "versionGateOk": True},
                                 T.PipeFailure("pipe_timeout", "unknown outcome")]
        result = self.call("gp8_attach", document_id="target", activate=True)
        self.assertEqual(result["stage"], "activate_document")
        self.assertEqual(result["error"], "attach_pipe_failed")
        self.assertEqual(self.pipe.call_count, 3)
        self.assert_no_process_change()

    def test_other_tabs_block_reopen_even_when_discard_authorized(self):
        L._p0b_save_session(self.old)
        for dirty in (False, True):
            other = {"documentId": "unmanaged", "isDirty": dirty, "isDirtyOk": True}
            docs = [self.state, other]
            self.pipe.side_effect = [dict(self.state, isDirty=True), {"ok": True, "count": 2, "documents": docs}]
            result = self.call("gp8_reopen", document_id="old", discard_unsaved=True, same_window=False)
            self.assertEqual(result["error"], "other_tabs_open")
            self.assertEqual(result["documents"], docs)
        self.assert_no_process_change()

    def test_unreliable_tab_list_blocks_close(self):
        L._p0b_save_session(self.old)
        for invalid in (T.PipeFailure("pipe_timeout", "busy"), {"ok": False, "error": "busy"},
                        {"ok": True, "count": 2, "documents": [self.state]}):
            self.pipe.side_effect = [self.state, invalid]
            self.assertEqual(self.call("gp8_reopen")["error"], "list_documents_failed")
        self.assert_no_process_change()

    def test_recheck_single_tab_immediately_before_close(self):
        L._p0b_save_session(self.old)
        for changes, error in [({"isDirty": True}, "unsaved_changes"),
                               ({"isDirtyOk": False}, "dirty_state_unknown"),
                               ({"isCurrent": False}, "active_document_mismatch"),
                               ({"documentId": "replaced"}, "active_document_mismatch")]:
            self.pipe.side_effect = [self.state, {"ok": True, "documents": [dict(self.state, **changes)]}]
            self.assertEqual(self.call("gp8_reopen")["error"], error)
        self.assert_no_process_change()

    def test_legacy_dll_cannot_silently_discard_known_tabs(self):
        L._p0b_save_session(dict(self.old, managedTabs=[self.old, {"documentId": "other"}]))
        self.pipe.side_effect = [self.state, {"ok": False, "error": "unknown_cmd"},
                                 {"ok": False, "error": "unknown_cmd"}]
        self.assertEqual(self.call("gp8_reopen")["error"], "other_tabs_open")
        self.assert_no_process_change()

    def test_single_tab_and_legacy_can_reach_managed_stop(self):
        L._p0b_save_session(self.old)
        single = {"ok": True, "count": 1, "documents": [self.state]}
        for same_window in (False, True):
            self.ps.reset_mock()
            replies = [self.state, single]
            if same_window:
                replies.extend([{"ok": False, "error": "unknown_cmd"}, single])
            self.pipe.side_effect = replies
            self.assertEqual(self.call("gp8_reopen", same_window=same_window)["error"], "clean_close_failed")
            self.ps.assert_called_once_with("stop-m25.ps1", ["-Tag", self.old["tag"]], 90)

    def test_reopen_in_place_with_dirty_user_tab_and_delayed_new_id(self):
        other = {"documentId": "user", "isDirty": True, "isDirtyOk": True, "isCurrent": False}
        managed = dict(self.old, documentId="sibling", workingCopyPath=str(self.tmp / "sibling.gp"))
        L._p0b_save_session(dict(managed, managedTabs=[self.old, managed]))
        target = dict(self.state, isCurrent=True)
        new = dict(target, documentId="new", saveFilePath=str(self.wc))
        del new["revision"]
        self.pipe.side_effect = [
            dict(self.state, tabs={"ok": True, "documents": [other, managed, target]}),
            {"ok": True, "closed": True, "documentId": "old", "remainingDocuments": 2},
            {"ok": True, "documents": [other, managed, target, dict(new, openedFilePath=str(self.src))]},
            {"ok": True, "documents": [other, managed, new]}, dict(other, ok=True, revision="rev-user"),
            {"ok": True, "documents": [other, managed, new]}, dict(new, revision="rev-new"),
        ]
        with mock.patch.object(L.shutil, "copyfile", side_effect=AssertionError("duplicate copy")):
            result = self.call("gp8_reopen")
        self.assertTrue(result["ok"], result)
        self.assertTrue(result["sameWindow"])
        self.assertTrue(result["reopened"])
        self.assertFalse(result["discardedUnsaved"])
        self.assertEqual((result["pid"], result["oldDocumentId"], result["newDocumentId"]), (PID, "old", "new"))
        self.assertEqual((result["newRevision"], result["new_revision"]), ("rev-new", "rev-new"))
        self.assertEqual(result["sourcePath"], str(self.src))
        for key in ("path", "workingCopyPath", "savePath"):
            self.assertEqual(result[key], str(self.wc))
        self.assertEqual([c.args[:2] for c in self.pipe.call_args_list], [(PID, cmd) for cmd in
                         ("doc_state - tabs", "close_document old", "list_documents",
                          "list_documents", "doc_state", "list_documents", "doc_state")])
        self.popen.assert_called_once_with(str(self.exe), str(self.wc))
        self.ps.assert_not_called()
        self.launch.assert_not_called()
        session = L._p0b_load_session()
        self.assertEqual((session["pid"], session["tag"], session["documentId"], session["revision"]),
                         (PID, self.old["tag"], "new", "rev-new"))
        self.assertEqual(session["managedTabs"][0], managed)
        self.assertEqual(session["managedTabs"][1], {k: v for k, v in session.items() if k != "managedTabs"})
        self.assertEqual(len(session["managedTabs"]), 2)
        self.assertEqual(self.wc.read_bytes(), b"managed copy")

    def test_reopen_discard_only_when_dirty_and_explicitly_authorized(self):
        for dirty in (True, False):
            L._p0b_save_session(self.old)
            self.pipe.reset_mock()
            state = dict(self.state, isDirty=dirty)
            new = dict(self.state, documentId="new", revision="rev-new")
            self.pipe.side_effect = [state, {"ok": True, "documents": [state]},
                                     {"ok": True, "closed": True}, {"ok": True, "documents": [new]}]
            result = self.call("gp8_reopen", document_id="old", discard_unsaved=True)
            self.assertTrue(result["ok"], result)
            self.assertIs(result["discardedUnsaved"], dirty)
            self.assertEqual(self.pipe.call_args_list[2].args[1], "close_document old" + (" discard" if dirty else ""))
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_close_only_preserves_other_tabs_without_owning_process(self):
        target = dict(self.old, tag=None)
        sibling = dict(target, documentId="sibling", workingCopyPath=str(self.tmp / "sibling.gp"))
        L._p0b_save_session(dict(target, managedTabs=[sibling, target]))
        user = {"documentId": "user", "isDirty": True}
        self.pipe.side_effect = [{"ok": False, "error": "invalid_argument"}, self.state,
                                 {"ok": True, "documents": [user, self.state, sibling]},
                                 {"ok": True, "closed": True, "documentId": "old", "remainingDocuments": 2}]
        with mock.patch.object(L, "_resolve_gp_exe", side_effect=AssertionError("no reopen")):
            result = self.call("gp8_reopen", close_only=True, document_id="old")
        self.assertEqual(result, {"ok": True, "tool": "gp8_reopen", "closed": True, "reopened": False,
                                  "sameWindow": True, "closedDocumentId": "old", "pid": PID,
                                  "remainingDocuments": 2, "discardedUnsaved": False})
        self.assertEqual([c.args[1] for c in self.pipe.call_args_list],
                         ["doc_state - tabs", "doc_state", "list_documents", "close_document old"])
        self.assertEqual(L._p0b_load_session(), dict(sibling, managedTabs=[sibling]))
        self.assert_no_process_change()

    def test_close_last_managed_tab_does_not_adopt_user_tab(self):
        L._p0b_save_session(self.old)
        dirty = dict(self.state, isDirty=True)
        user = dict(self.state, documentId="user")
        self.pipe.side_effect = [dirty, {"ok": True, "documents": [dirty, user]},
                                 {"ok": True, "closed": True, "remainingDocuments": 1}, user]
        result = self.call("gp8_reopen", close_only=True, document_id="old", discard_unsaved=True)
        self.assertTrue(result["discardedUnsaved"])
        self.assertEqual(self.pipe.call_args_list[2].args[1], "close_document old discard")
        session = L._p0b_load_session()
        self.assertEqual(session["managedTabs"], [])
        self.assertIsNone(session.get("documentId"))
        self.assertNotIn("workingCopyPath", session)
        self.assertFalse(self.call("gp8_reopen", close_only=True, document_id="user")["ok"])
        self.assert_no_process_change()

    def test_reopen_guards_before_close(self):
        L._p0b_save_session(self.old)
        for args, state, error in [
            ({"same_window": False, "close_only": True}, self.state, "invalid_parameter"),
            ({"close_only": True, "discard_unsaved": True}, self.state, "discard_requires_document_id"),
            ({"discard_unsaved": True}, dict(self.state, isDirty=True), "discard_requires_document_id"),
            ({"document_id": "other"}, self.state, "document_id_mismatch"),
            ({"document_id": "user"}, dict(self.state, documentId="user"), "active_document_mismatch"),
            ({"path": str(self.src)}, self.state, "reopen_path_mismatch"),
            ({"close_only": True}, dict(self.state, isDirty=True), "unsaved_changes"),
        ]:
            with self.subTest(args=args):
                self.pipe.reset_mock()
                self.pipe.side_effect = [state]
                self.assertEqual(self.call("gp8_reopen", **args)["error"], error)
                if error in ("invalid_parameter", "discard_requires_document_id"):
                    self.pipe.assert_not_called()
                else:
                    self.pipe.assert_called_once_with(PID, "doc_state - tabs", T.PIPE_TIMEOUT)
        self.wc.unlink()
        self.pipe.reset_mock()
        self.pipe.side_effect = [self.state]
        self.assertEqual(self.call("gp8_reopen")["error"], "active_document_path_unavailable")
        self.pipe.assert_called_once_with(PID, "doc_state - tabs", T.PIPE_TIMEOUT)
        self.assertEqual(L._p0b_load_session(), self.old)
        self.assert_no_process_change()

    def test_unconfirmed_close_never_restarts_or_retries(self):
        L._p0b_save_session(self.old)
        for close, args in [(T.PipeFailure("pipe_timeout", "unknown outcome"), {}),
                            (RuntimeError("pipe interrupted"), {}),
                            ({"ok": False, "error": "unsaved_changes"}, {}),
                            ({"ok": True, "closed": False}, {}), ({"ok": True}, {}),
                            ({"ok": True, "closed": True, "documentId": "user"}, {}),
                            ({"ok": False, "error": "unknown_command"}, {"close_only": True})]:
            with self.subTest(close=close):
                self.pipe.reset_mock()
                self.pipe.side_effect = [self.state, {"ok": True, "documents": [self.state]}, close]
                result = self.call("gp8_reopen", **args)
                self.assertFalse(result["ok"])
                self.assertEqual(self.pipe.call_count, 3)
                self.assertEqual(L._p0b_load_session(), self.old)
                self.assert_no_process_change()

    def test_timeout_after_close_does_not_restore_stale_session_or_retry(self):
        L._p0b_save_session(self.old)
        self.pipe.side_effect = lambda pid, cmd, timeout: {
            "doc_state": self.state, "list_documents": {"ok": True, "documents": [self.state]},
            "close_document old": {"ok": True, "closed": True},
        }[cmd]
        result = self.call("gp8_reopen")
        self.assertEqual(result["error"], "new_tab_timeout")
        self.assertTrue(result["closed"])
        self.assertEqual(L._p0b_load_session()["managedTabs"], [])
        self.assertIsNone(L._p0b_load_session().get("documentId"))
        self.popen.assert_called_once()
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_no_forwarder_or_failed_launch_never_restarts(self):
        L._p0b_save_session(self.old)
        single = {"ok": True, "documents": [self.state]}
        self.pipe.side_effect = [self.state, single]
        with mock.patch.object(L, "_resolve_gp_exe", return_value=None):
            self.assertEqual(self.call("gp8_reopen")["error"], "gp8_exe_not_found")
        self.assertEqual(self.pipe.call_count, 2)
        self.assertEqual(L._p0b_load_session(), self.old)
        self.assert_no_process_change()
        self.pipe.side_effect = [self.state, single, {"ok": True, "closed": True}]
        self.popen.side_effect = OSError("forwarding failed")
        result = self.call("gp8_reopen")
        self.assertEqual(result["error"], "new_tab_launch_failed")
        self.assertTrue(result["closed"])
        self.assertFalse(result["reopened"])
        self.assertEqual(L._p0b_load_session()["managedTabs"], [])
        self.popen.assert_called_once()
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_close_reports_session_write_failure_without_replaying_close(self):
        L._p0b_save_session(self.old)
        self.pipe.side_effect = [self.state, {"ok": True, "documents": [self.state]},
                                 {"ok": True, "closed": True, "remainingDocuments": 0}]
        with mock.patch.object(S, "_p0b_save_session", side_effect=OSError("session locked")):
            result = self.call("gp8_reopen", close_only=True)
        self.assertEqual(result["error"], "session_write_failed")
        self.assertTrue(result["closed"])
        self.assertEqual(result["closedDocumentId"], "old")
        self.assertEqual(self.pipe.call_count, 3)
        self.assertEqual(L._p0b_load_session(), self.old)
        self.assert_no_process_change()

    def test_without_list_documents_can_reload_but_cannot_prove_safe_restart(self):
        L._p0b_save_session(dict(self.old, managedTabs=[{"documentId": "old"}]))
        unsupported = {"ok": False, "error": "unknown_cmd"}
        for args in ({}, {"same_window": False}):
            self.pipe.side_effect = [self.state, unsupported, unsupported]
            self.assertEqual(self.call("gp8_reopen", **args)["error"], "list_documents_failed")
            self.assert_no_process_change()
        self.pipe.side_effect = [self.state, unsupported, {"ok": True, "closed": True},
                                 self.state, dict(self.state, documentId="new", revision="rev-new")]
        result = self.call("gp8_reopen")
        self.assertTrue(result["sameWindow"])
        self.assertEqual(result["newDocumentId"], "new")
        self.assertEqual(result["newRevision"], "rev-new")
        self.assertNotIn("managedTabs", L._p0b_load_session()["managedTabs"][0])
        self.popen.assert_called_once()
        self.ps.assert_not_called()
        self.launch.assert_not_called()

    def test_unknown_close_rechecks_for_other_tabs_before_restart(self):
        L._p0b_save_session(self.old)
        user = {"documentId": "user", "isDirty": True}
        single = {"ok": True, "documents": [self.state]}
        multi = {"ok": True, "documents": [self.state, user]}
        for before in (single, multi):
            self.pipe.side_effect = [self.state, before, {"ok": False, "error": "unknown_command"}, multi]
            self.assertEqual(self.call("gp8_reopen")["error"], "other_tabs_open")
        self.assert_no_process_change()

    def test_explicit_restart_and_unknown_close_restart_only_when_alone(self):
        single = {"ok": True, "documents": [self.state]}
        for args in ({"same_window": False}, {}):
            L._p0b_save_session(self.old)
            self.ps.reset_mock()
            self.launch.reset_mock()
            self.pids.side_effect = [[PID], [], []]
            replies = [self.state, single]
            if not args:
                replies.extend([T.PipeFailure("unknown_command", "old DLL"), single])
            self.pipe.side_effect = replies
            self.ps.return_value = (True, "ok", "")
            self.launch.side_effect = None
            self.launch.return_value = (dict(self.old, pid=PID + 1, documentId="new", revision="rev-new"), "ok", None)
            result = self.call("gp8_reopen", **args)
            self.assertTrue(result["ok"], result)
            self.assertFalse(result["sameWindow"])
            self.assertEqual(result["pid"], PID + 1)
            self.assertEqual(L._p0b_load_session()["documentId"], "new")
            self.ps.assert_called_once_with("stop-m25.ps1", ["-Tag", self.old["tag"]], 90)
            self.launch.assert_called_once_with(str(self.wc), mock.ANY)
            self.popen.assert_not_called()


if __name__ == "__main__":
    unittest.main()
