#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline unit tests for slimming step 1 fixes (no GP8, no pipe, no PowerShell).

Run: python tests/unit/test_step1_fixes.py
Covers:
  * gp8_reopen fail-closed (doc_state failure / dirty unknown / unsaved / active doc mismatch)
    with zero stop-m25.ps1 calls;
  * automation guard fail-closed when doc_state/path/GPIF is unavailable (zero pipe writes),
    and still allows a confirmed no-automation write;
  * strict boolean validation for allow_automation / bypass / force / discard_unsaved
    (string "false" rejected, zero writes);
  * stale MCP instructions text removal (no m25-0.8.0) and accurate Batch 2 wording;
  * gp8_open path semantics (path/sourcePath/workingCopyPath/savePath).
"""
from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
MCP_DIR = os.path.join(ROOT, "mcp")
CATALOG_DIR = os.path.join(ROOT, "catalog")
for _p in (MCP_DIR, CATALOG_DIR):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import gp8_mcp_server as S  # noqa: E402


def call_tool(name, args):
    resp = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                         "params": {"name": name, "arguments": args}})
    if "error" in resp:
        return {"rpc_error": resp["error"]}
    r = resp["result"]
    payload = json.loads(r["content"][0]["text"])
    return {"is_error": r.get("isError"), "payload": payload}


class Step1FixTests(unittest.TestCase):
    def setUp(self):
        self._orig = {
            "list_guitarpro_pids": S.list_guitarpro_pids,
            "pipe_call": S.pipe_call,
            "_p0b_run_ps": S._p0b_run_ps,
            "_p0b_load_session": S._p0b_load_session,
            "_p0b_save_session": S._p0b_save_session,
            "_p0b_launch": S._p0b_launch,
        }
        self.tmp = tempfile.mkdtemp(prefix="gp8-step1-unit-")
        self.wc = os.path.join(self.tmp, "working.gp")
        self.src = os.path.join(self.tmp, "source.gp")
        with open(self.wc, "wb") as fh:
            fh.write(b"PK\x05\x06" + b"\x00" * 18)
        with open(self.src, "wb") as fh:
            fh.write(b"PK\x05\x06" + b"\x00" * 18)

    def tearDown(self):
        for k, v in self._orig.items():
            setattr(S, k, v)
        shutil.rmtree(self.tmp, ignore_errors=True)

    # ------------------------------------------------------------ reopen
    def _run_reopen_case(self, doc_state, args=None):
        session = {"pid": 4242, "documentId": "doc1", "tag": "t1",
                   "path": self.src, "sourcePath": self.src,
                   "workingCopyPath": self.wc, "savePath": self.wc}
        calls = {"pipe": [], "ps": []}
        S._p0b_load_session = lambda: dict(session)
        S.list_guitarpro_pids = lambda: [4242]

        def fake_pipe(pid, cmd, timeout=None):
            calls["pipe"].append(cmd)
            if isinstance(doc_state, Exception):
                raise doc_state
            return dict(doc_state)

        def fake_ps(script, extra_args, timeout=180):
            calls["ps"].append((script, list(extra_args)))
            return True, "ok", ""

        S.pipe_call = fake_pipe
        S._p0b_run_ps = fake_ps
        res = call_tool("gp8_reopen", args or {})
        return res, calls

    def test_reopen_fail_closed_cases_never_call_stop(self):
        cases = [
            ("doc_state_raises", RuntimeError("pipe boom"), {}, "doc_state_unavailable"),
            ("doc_state_not_ok", {"ok": False, "error": "no_state"}, {}, "doc_state_unavailable"),
            ("dirty_unknown", {"ok": True, "documentId": "doc1", "isDirtyOk": False,
                               "isDirty": False, "openedFilePath": self.wc},
             {}, "dirty_state_unknown"),
            ("dirty_missing", {"ok": True, "documentId": "doc1", "isDirtyOk": True,
                               "openedFilePath": self.wc},
             {}, "dirty_state_unknown"),
            ("dirty_true", {"ok": True, "documentId": "doc1", "isDirtyOk": True,
                            "isDirty": True, "openedFilePath": self.wc},
             {}, "unsaved_changes"),
            ("active_doc_mismatch", {"ok": True, "documentId": "doc2", "isDirtyOk": True,
                                     "isDirty": False, "openedFilePath": self.wc},
             {}, "active_document_mismatch"),
        ]
        for name, ds, args, expected in cases:
            with self.subTest(name=name):
                res, calls = self._run_reopen_case(ds, args)
                self.assertIn("payload", res, res)
                self.assertTrue(res["is_error"])
                self.assertEqual(res["payload"].get("error"), expected, res["payload"])
                self.assertEqual(calls["ps"], [], "stop-m25.ps1 must never be called")

    def test_reopen_path_mismatch_and_doc_id(self):
        ds = {"ok": True, "documentId": "doc1", "isDirtyOk": True, "isDirty": False,
              "openedFilePath": os.path.join(self.tmp, "other.gp")}
        with open(os.path.join(self.tmp, "other.gp"), "wb") as fh:
            fh.write(b"x")
        res, calls = self._run_reopen_case(ds, {})
        self.assertEqual(res["payload"].get("error"), "active_document_mismatch")
        self.assertEqual(calls["ps"], [])

    # ------------------------------------------------------------ automation guard
    def _make_gpif(self, name, xml):
        path = os.path.join(self.tmp, name)
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("Content/score.gpif", xml)
        return path

    def test_master_automation_unknown_blocks_write(self):
        bad_zip = os.path.join(self.tmp, "bad.gp")
        with open(bad_zip, "wb") as fh:
            fh.write(b"not a zip")

        variants = [
            ("doc_state_raises", RuntimeError("doc_state down")),
            ("doc_state_not_ok", {"ok": False, "error": "no_state"}),
            ("missing_path", {"ok": True, "openedFilePath": ""}),
            ("file_missing", {"ok": True, "openedFilePath": os.path.join(self.tmp, "nope.gp")}),
            ("bad_zip", {"ok": True, "openedFilePath": bad_zip}),
        ]
        for name, ds in variants:
            with self.subTest(name=name):
                pipe_calls = []
                S.list_guitarpro_pids = lambda: [1234]

                def fake_pipe(pid, cmd, timeout=None, _ds=ds):
                    pipe_calls.append(cmd)
                    if isinstance(_ds, Exception):
                        raise _ds
                    return dict(_ds)

                S.pipe_call = fake_pipe
                res = call_tool("gp8_master_volume_pan",
                                {"document_id": "doc1", "control": "volume", "value": 0.5})
                self.assertTrue(res["is_error"])
                self.assertEqual(res["payload"].get("error"), "automation_state_unknown", res["payload"])
                self.assertEqual(res["payload"].get("writes"), 0)
                self.assertEqual([c for c in pipe_calls if c.startswith("master_volpan")], [])

    def test_channelstrip_automation_unknown_blocks_write(self):
        pipe_calls = []
        S.list_guitarpro_pids = lambda: [1234]

        def fake_pipe(pid, cmd, timeout=None):
            pipe_calls.append(cmd)
            return {"ok": False, "error": "no_state"}

        S.pipe_call = fake_pipe
        res = call_tool("gp8_channelstrip_parameter",
                        {"document_id": "doc1", "track": 0, "index": 4, "value": 0.5})
        self.assertEqual(res["payload"].get("error"), "automation_state_unknown")
        self.assertEqual(res["payload"].get("writes"), 0)
        self.assertEqual([c for c in pipe_calls if c.startswith("channelstrip_param")], [])

    def test_master_automation_present_and_absent(self):
        present = self._make_gpif(
            "present.gp",
            "<GPIF><MasterTrack><Automations><Automation><Type>DSPParam_00</Type></Automation>"
            "</Automations></MasterTrack><Tracks/></GPIF>")
        absent = self._make_gpif(
            "absent.gp",
            "<GPIF><MasterTrack><Automations/></MasterTrack><Tracks/></GPIF>")

        pipe_calls = []
        state = {"path": present}
        S.list_guitarpro_pids = lambda: [1234]

        def fake_pipe(pid, cmd, timeout=None):
            pipe_calls.append(cmd)
            if cmd.startswith("doc_state"):
                return {"ok": True, "openedFilePath": state["path"]}
            if cmd.startswith("master_volpan"):
                return {"ok": True, "writes": 1, "cmd": "master_volpan"}
            return {"ok": True}

        S.pipe_call = fake_pipe
        res = call_tool("gp8_master_volume_pan",
                        {"document_id": "doc1", "control": "volume", "value": 0.5})
        self.assertEqual(res["payload"].get("error"), "automation_present")
        self.assertEqual(res["payload"].get("writes"), 0)
        self.assertEqual([c for c in pipe_calls if c.startswith("master_volpan")], [])

        state["path"] = absent
        pipe_calls.clear()
        res = call_tool("gp8_master_volume_pan",
                        {"document_id": "doc1", "control": "volume", "value": 0.5})
        self.assertTrue(res["payload"].get("ok"), res["payload"])
        self.assertEqual([c for c in pipe_calls if c.startswith("master_volpan")], ["master_volpan doc1 volume 0.5"])

    # ------------------------------------------------------------ strict booleans
    def test_string_false_rejected_for_safety_switches(self):
        pipe_calls, ps_calls = [], []
        S.list_guitarpro_pids = lambda: [1234]

        def fake_pipe(pid, cmd, timeout=None):
            pipe_calls.append(cmd)
            return {"ok": True}

        def fake_ps(script, extra_args, timeout=180):
            ps_calls.append(script)
            return True, "ok", ""

        S.pipe_call = fake_pipe
        S._p0b_run_ps = fake_ps
        S._p0b_load_session = lambda: {"pid": 1234, "documentId": "doc1", "tag": "t",
                                       "path": self.src, "workingCopyPath": self.wc}
        cases = [
            ("gp8_master_volume_pan",
             {"document_id": "doc1", "control": "volume", "value": 0.5, "allow_automation": "false"},
             "allow_automation"),
            ("gp8_channelstrip_parameter",
             {"document_id": "doc1", "track": 0, "index": 4, "value": 0.5, "allow_automation": "false"},
             "allow_automation"),
            ("gp8_set_track_meta",
             {"document_id": "doc1", "track": 0, "volume": 0.5, "allow_automation": "false"},
             "allow_automation"),
            ("gp8_effect_bypass",
             {"document_id": "doc1", "track": 0, "effect": 0, "bypass": "false"},
             "bypass"),
            ("gp8_save", {"document_id": "doc1", "force": "false"}, "force"),
            ("gp8_reopen", {"discard_unsaved": "false"}, "discard_unsaved"),
        ]
        for tool, args, key in cases:
            with self.subTest(tool=tool):
                resp = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                                     "params": {"name": tool, "arguments": args}})
                self.assertIn("error", resp, resp)
                self.assertEqual(resp["error"]["code"], -32602)
                self.assertIn(key + " must be a boolean", resp["error"]["message"])
        self.assertEqual(pipe_calls, [], "no pipe command may be sent")
        self.assertEqual(ps_calls, [], "no PowerShell/stop script may run")

    # ------------------------------------------------------------ instructions / open
    def test_instructions_have_no_stale_version_or_unsupported_claims(self):
        resp = S.handle_rpc({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        instr = resp["result"]["instructions"]
        self.assertNotIn("m25-0.8.0", instr)
        self.assertIn("m25-0.19.1", instr)
        self.assertIn("set_chord", instr)
        self.assertIn("set_repeat", instr)
        self.assertIn("set_accent", instr)
        self.assertIn("unsupportedFields lists only", instr)
        for t in S.TOOLS:
            self.assertNotIn("m25-0.8.0", t.get("description", ""), t.get("name"))

    def test_gp8_open_returns_path_semantics(self):
        saved = []
        S.list_guitarpro_pids = lambda: []
        S._p0b_save_session = lambda obj: saved.append(dict(obj))
        S._p0b_launch = lambda path, tag: ({
            "pid": 111, "documentId": "d1", "revision": "rev3-x", "dllVersion": "m25-0.19.1",
            "path": path, "tag": tag, "sourcePath": path,
            "workingCopyPath": self.wc, "savePath": self.wc}, "ok", None)
        res = call_tool("gp8_open", {"path": self.src})
        self.assertTrue(res["payload"].get("ok"), res["payload"])
        p = res["payload"]
        self.assertEqual(p.get("path"), os.path.realpath(self.src))
        self.assertEqual(p.get("sourcePath"), os.path.realpath(self.src))
        self.assertEqual(p.get("workingCopyPath"), self.wc)
        self.assertEqual(p.get("savePath"), self.wc)
        self.assertEqual(saved and saved[0].get("sourcePath"), os.path.realpath(self.src))


if __name__ == "__main__":
    unittest.main(verbosity=2)
