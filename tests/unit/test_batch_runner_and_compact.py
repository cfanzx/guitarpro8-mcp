#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline unit tests for gp8_batch_runner.py (P0-2) and compact patch format (P1-2)."""
from __future__ import annotations

import http.server
import json
import socketserver
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = REPO_ROOT / "skills" / "gp8-transcription" / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import patch_compiler as pc  # noqa: E402
import gp8_batch_runner as runner  # noqa: E402


class _MockMcpState:
    def __init__(self, working_copy: str, undo_remaining: int = 69) -> None:
        self.doc_id = "doc-1"
        self.rev_num = 1
        self.working_copy = working_copy
        self.undo_remaining = undo_remaining
        self.applied: list[dict[str, Any]] = []
        self.reopens = 0
        self.saves = 0
        self.fail_on_batch: dict[str, str] = {}  # batch_id -> mode: http500|jsonrpc|isError|ok_false|timeout

    @property
    def rev(self) -> str:
        return f"rev3:{self.rev_num:04d}"


def _make_mock_server(state: _MockMcpState):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            pass

        def _send(self, code: int, obj: Any) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_POST(self) -> None:
            length = int(self.headers.get("Content-Length") or 0)
            body = json.loads(self.rfile.read(length).decode("utf-8"))
            method = body.get("method")
            rpc_id = body.get("id")
            if method == "notifications/initialized":
                self.send_response(202)
                self.end_headers()
                return
            if method == "initialize":
                self._send(200, {"jsonrpc": "2.0", "id": rpc_id, "result": {"protocolVersion": "2025-06-18"}})
                return
            if method != "tools/call":
                self._send(200, {"jsonrpc": "2.0", "id": rpc_id, "error": {"code": -32601, "message": "unknown"}})
                return

            name = body["params"]["name"]
            args = body["params"].get("arguments") or {}

            def ok_tool(payload: dict[str, Any], is_err: bool = False) -> None:
                self._send(200, {
                    "jsonrpc": "2.0",
                    "id": rpc_id,
                    "result": {
                        "isError": is_err,
                        "content": [{"type": "text", "text": json.dumps(payload)}],
                    },
                })

            if name == "gp8_get_score_summary":
                ok_tool({"ok": True, "documentId": state.doc_id, "revision": state.rev})
            elif name == "gp8_get_document_state":
                ok_tool({
                    "ok": True,
                    "documentId": state.doc_id,
                    "revision": state.rev,
                    "openedFilePath": state.working_copy,
                    "saveFilePath": state.working_copy,
                })
            elif name == "gp8_stack_state":
                ok_tool({"ok": True, "undoCount": 69 - state.undo_remaining, "maximumUndo": 69})
            elif name == "gp8_save":
                state.saves += 1
                ok_tool({"ok": True, "savePath": state.working_copy})
            elif name == "gp8_reopen":
                state.reopens += 1
                state.doc_id = f"doc-{state.reopens + 1}"
                state.rev_num += 1
                state.undo_remaining = 69
                ok_tool({
                    "ok": True,
                    "newDocumentId": state.doc_id,
                    "newRevision": state.rev,
                    "new_revision": state.rev,
                    "workingCopyPath": state.working_copy,
                    "undo_remaining": 69,
                })
            elif name == "gp8_apply_edits":
                req_id = args.get("request_id", "")
                bid = req_id.split("-")[-1]
                mode = state.fail_on_batch.get(bid)
                if mode == "http500":
                    self._send(500, {"error": "internal"})
                    return
                if mode == "jsonrpc":
                    self._send(200, {"jsonrpc": "2.0", "id": rpc_id, "error": {"code": -32602, "message": "bad param"}})
                    return
                if mode == "isError":
                    ok_tool({"ok": False, "error": "verification_failed", "detail": "mismatch on beat 1"}, is_err=True)
                    return
                if mode == "ok_false":
                    ok_tool({"ok": False, "error": "revision_mismatch", "rolled_back": True}, is_err=False)
                    return
                if mode == "timeout":
                    time.sleep(0.6)
                    try:
                        ok_tool({"ok": True, "new_revision": state.rev})
                    except Exception:
                        pass
                    return

                if args.get("expected_revision") != state.rev:
                    ok_tool({"ok": False, "error": "revision_mismatch"}, is_err=True)
                    return
                state.applied.append(args)
                state.rev_num += 1
                state.undo_remaining = max(0, state.undo_remaining - 5)
                ok_tool({
                    "ok": True,
                    "new_revision": state.rev,
                    "newRevision": state.rev,
                    "undo_remaining": state.undo_remaining,
                    "undo_low_warning": state.undo_remaining <= 10,
                })
            else:
                ok_tool({"ok": False, "error": f"unhandled tool {name}"}, is_err=True)

    srv = socketserver.TCPServer(("127.0.0.1", 0), Handler)
    srv.allow_reuse_address = True
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv, f"http://127.0.0.1:{port}/mcp"


class TestCompactPatchAndRunner(unittest.TestCase):
    def setUp(self) -> None:
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.orig_gp = self.root / "original.gp"
        self.orig_gp.write_bytes(b"ORIGINAL_GP_CONTENT_BYTES")
        self.work_gp = self.root / "working.gp"
        self.work_gp.write_bytes(b"WORKING_GP_CONTENT_BYTES")

    def tearDown(self) -> None:
        self.td.cleanup()

    def _make_sample_patches_doc(self) -> dict[str, Any]:
        patches = []
        for bar in range(1, 25):
            patches.append({
                "id": f"P{bar:02d}",
                "track": 2,
                "bar": bar,
                "ops": [
                    {"op": "set_fret", "track": 2, "bar": bar, "beat": 0, "stringNumber": 2, "fret": 12},
                    {"op": "add_note", "track": 2, "bar": bar, "beat": 1, "stringNumber": 2, "fret": 14, "dynamic": "MF"},
                    {"op": "set_rhythm", "track": 2, "bar": bar, "beat": 0, "duration": "16th"},
                    {"op": "slide", "track": 2, "bar": bar, "beat": 1, "stringNumber": 2, "type": "slide_out_downwards"},
                ],
            })
        return {"patches": patches}

    def test_compact_patch_lossless_roundtrip_and_ratio(self) -> None:
        verbose_doc = self._make_sample_patches_doc()
        compact_doc = pc.compress_patches_document(verbose_doc)
        verbose_bytes = len(json.dumps(verbose_doc, separators=(",", ":")).encode("utf-8"))
        compact_bytes = len(json.dumps(compact_doc, separators=(",", ":")).encode("utf-8"))
        self.assertLess(compact_bytes, verbose_bytes * 0.45, f"expected >55% reduction, got {compact_bytes}/{verbose_bytes}")

        p_verb = self.root / "verbose.json"
        p_comp = self.root / "compact.json"
        p_verb.write_text(json.dumps(verbose_doc), encoding="utf-8")
        p_comp.write_text(json.dumps(compact_doc), encoding="utf-8")

        plan_v = pc.compile_plan([p_verb], bars_per_batch=8)
        plan_c = pc.compile_plan([p_comp], bars_per_batch=8)
        self.assertEqual(plan_v["plan_hash"], plan_c["plan_hash"])
        self.assertEqual(plan_v["summary"]["compiled_batches"], plan_c["summary"]["compiled_batches"])

    def test_runner_happy_path_dynamic_undo_and_skip_static_restart(self) -> None:
        p_file = self.root / "patches.json"
        p_file.write_text(json.dumps(self._make_sample_patches_doc()), encoding="utf-8")
        # Force static checkpoints every 2 batches, while mock GP8 has plenty of undo initially then drops low
        plan = pc.compile_plan([p_file], bars_per_batch=4, undo_checkpoint=2)
        plan_path = self.root / "plan.json"
        plan_path.write_text(json.dumps(plan), encoding="utf-8")

        state = _MockMcpState(str(self.work_gp), undo_remaining=69)
        srv, url = _make_mock_server(state)
        try:
            rc, rep = runner.run_plan(
                plan_path=plan_path,
                url=url,
                journal_path=self.root / "run.jsonl",
                original_gp=self.orig_gp,
                undo_reserve=55,  # triggers dynamic checkpoint once remaining < 55
            )
        finally:
            srv.shutdown()
            srv.server_close()

        self.assertEqual(rc, 0, rep)
        self.assertEqual(rep["status"], "ok")
        self.assertEqual(rep["committed_total"], plan["summary"]["compiled_batches"])
        self.assertTrue(rep["original_sha256_intact"])
        self.assertGreaterEqual(rep["restarts"], 1)
        self.assertGreaterEqual(state.reopens, 1)

    def test_runner_stops_on_first_error_all_layers(self) -> None:
        p_file = self.root / "patches.json"
        p_file.write_text(json.dumps(self._make_sample_patches_doc()), encoding="utf-8")
        plan = pc.compile_plan([p_file], bars_per_batch=6)  # 4 batches: B001..B004
        plan_path = self.root / "plan.json"
        plan_path.write_text(json.dumps(plan), encoding="utf-8")

        for mode in ("http500", "jsonrpc", "isError", "ok_false"):
            state = _MockMcpState(str(self.work_gp))
            state.fail_on_batch["B002"] = mode
            srv, url = _make_mock_server(state)
            try:
                rc, rep = runner.run_plan(
                    plan_path=plan_path,
                    url=url,
                    journal_path=self.root / f"j_{mode}.jsonl",
                    original_gp=self.orig_gp,
                )
            finally:
                srv.shutdown()
                srv.server_close()

            self.assertEqual(rc, 1, f"mode={mode}: {rep}")
            self.assertEqual(rep["failed_batch"], "B002")
            self.assertEqual(rep["committed_total"], 1)
            self.assertEqual(len(state.applied), 1, f"must stop before B003 in mode={mode}")

    def test_runner_timeout_blocks_blind_resume_until_acked(self) -> None:
        p_file = self.root / "patches.json"
        p_file.write_text(json.dumps(self._make_sample_patches_doc()), encoding="utf-8")
        plan = pc.compile_plan([p_file], bars_per_batch=8)  # 3 batches: B001..B003
        plan_path = self.root / "plan.json"
        plan_path.write_text(json.dumps(plan), encoding="utf-8")
        jpath = self.root / "timeout.jsonl"

        state = _MockMcpState(str(self.work_gp))
        state.fail_on_batch["B002"] = "timeout"
        srv, url = _make_mock_server(state)
        try:
            rc1, rep1 = runner.run_plan(
                plan_path=plan_path,
                url=url,
                journal_path=jpath,
                request_timeout=0.15,
            )
            self.assertEqual(rc1, 3, rep1)
            self.assertEqual(rep1["rollback_state"], "unknown_after_timeout")

            # Blind resume without ack must fail closed
            state.fail_on_batch.clear()
            rc2, rep2 = runner.run_plan(
                plan_path=plan_path,
                url=url,
                journal_path=jpath,
                resume=True,
            )
            self.assertEqual(rc2, 3, rep2)
            self.assertEqual(rep2["status"], "blocked_unknown_outcome")
            self.assertEqual(rep2["unknown_batches"], ["B002"])

            # Explicit ack resumes cleanly and finishes B002 & B003
            rc3, rep3 = runner.run_plan(
                plan_path=plan_path,
                url=url,
                journal_path=jpath,
                resume=True,
                ack_unknown={"B002": "not_applied"},
            )
            self.assertEqual(rc3, 0, rep3)
            self.assertEqual(rep3["committed_total"], 3)
            self.assertEqual(rep3["skipped_resumed"], 1)
            self.assertEqual(rep3["committed_this_run"], 2)
        finally:
            srv.shutdown()
            srv.server_close()

    def test_runner_refuses_original_path_as_working_copy(self) -> None:
        p_file = self.root / "patches.json"
        p_file.write_text(json.dumps(self._make_sample_patches_doc()), encoding="utf-8")
        plan = pc.compile_plan([p_file], bars_per_batch=12)
        plan_path = self.root / "plan.json"
        plan_path.write_text(json.dumps(plan), encoding="utf-8")

        state = _MockMcpState(str(self.orig_gp))  # DANGER: points directly to original!
        srv, url = _make_mock_server(state)
        try:
            rc, rep = runner.run_plan(
                plan_path=plan_path,
                url=url,
                journal_path=self.root / "orig_guard.jsonl",
                original_gp=self.orig_gp,
            )
        finally:
            srv.shutdown()
            srv.server_close()

        self.assertEqual(rc, 2)
        self.assertEqual(rep["status"], "original_path_guard_triggered")
        self.assertEqual(len(state.applied), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
