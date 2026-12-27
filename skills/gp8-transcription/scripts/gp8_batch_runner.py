#!/usr/bin/env python3
"""
GP8 MCP v0.24.1+ Formal Batch Runner (Python stdlib only).

Executes a compiled patch plan (`compiled_plan.json` from `patch_compiler.py`)
directly against the local GP8 MCP Streamable HTTP endpoint (`127.0.0.1:53125/mcp`)
with production safety guards:

  1. Whole-plan preflight validation (op whitelist, non-stringed guard, plan_hash).
  2. Persistent JSONL journal flushed before every write (sent -> committed/failed/timeout_unknown).
  3. Stop-on-first-error checking all 4 layers (HTTP, JSON-RPC, MCP isError, business ok).
  4. Timeout fails closed as `unknown_after_timeout`; refuses blind retry on resume.
  5. Stable deterministic request_id (`<plan_hash[:10]>-<batch_id>`) & payload SHA-256.
  6. Dynamic Undo checkpointing (`gp8_save` -> `gp8_reopen` only when live `undo_remaining`
     is low, skipping redundant static checkpoints and rebinding doc/rev/path/stack).
  7. Original .gp SHA-256 protection at start and end + refuses writing to original path.
  8. Optional post-run WAV export + `mir_probe.py compare-batch` verification.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

_SCRIPT_DIR = Path(__file__).resolve().parent
if str(_SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(_SCRIPT_DIR))
import patch_compiler as _pc  # noqa: E402


class McpCallError(Exception):
    """Structured error raised when any of the 4 protocol/business layers fails."""

    def __init__(
        self,
        layer: str,
        message: str,
        payload: dict[str, Any] | None = None,
        *,
        is_timeout: bool = False,
    ) -> None:
        super().__init__(message)
        self.layer = layer
        self.message = message
        self.payload = payload or {}
        self.is_timeout = is_timeout


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().upper()


def compute_plan_hash(plan: dict[str, Any]) -> str:
    steps = plan.get("steps") or []
    canonical = []
    for s in steps:
        if s.get("action") == "gp8_apply_edits":
            payload = s.get("payload") or {}
            canonical.append({
                "batch_id": s.get("batch_id"),
                "payload_sha256": _pc._canonical_sha256(payload),
            })
    return _pc._canonical_sha256(canonical)


def preflight_plan(
    plan: dict[str, Any],
    track_meta: dict[int, dict[str, Any]] | None = None,
) -> tuple[str, list[str]]:
    """Validate every batch in compiled_plan before touching GP8."""
    errors: list[str] = []
    steps = plan.get("steps")
    if not isinstance(steps, list) or not steps:
        return "", ["plan.steps must be a non-empty list"]

    seen_ids: set[str] = set()
    for idx, step in enumerate(steps):
        action = step.get("action")
        if action == "save_and_restart_gp8":
            continue
        if action != "gp8_apply_edits":
            errors.append(f"steps[{idx}]: unsupported action {action!r}")
            continue
        bid = step.get("batch_id")
        if not isinstance(bid, str) or not bid.strip():
            errors.append(f"steps[{idx}]: missing batch_id")
        elif bid in seen_ids:
            errors.append(f"steps[{idx}]: duplicate batch_id {bid!r}")
        else:
            seen_ids.add(bid)

        payload = step.get("payload")
        if not isinstance(payload, dict):
            errors.append(f"steps[{idx}] ({bid}): missing payload dict")
            continue
        if "payload_sha256" in step:
            actual_sha = _pc._canonical_sha256(payload)
            if step["payload_sha256"] != actual_sha:
                errors.append(f"steps[{idx}] ({bid}): payload_sha256 mismatch")

        scope = payload.get("target_scope")
        if not isinstance(scope, dict) or not isinstance(scope.get("bar_from"), int) or not isinstance(scope.get("bar_to"), int):
            errors.append(f"steps[{idx}] ({bid}): invalid target_scope")

        edits = payload.get("edits") or []
        sops = payload.get("structure_ops") or []
        if not edits and not sops:
            errors.append(f"steps[{idx}] ({bid}): empty edits and structure_ops")

        for ei, op in enumerate(edits):
            name = op.get("op")
            if name not in _pc.VALID_EDIT_OPS:
                errors.append(f"steps[{idx}] ({bid}) edits[{ei}]: unknown op {name!r}")
            if name == "set_lyrics" and "bar" in op:
                errors.append(f"steps[{idx}] ({bid}) edits[{ei}]: set_lyrics must not include 'bar'")
            tk = op.get("track")
            tinfo = (track_meta or {}).get(tk) if isinstance(tk, int) else None
            if isinstance(tinfo, dict) and (tinfo.get("isStringed") is False or tinfo.get("stringed") is False):
                if "stringNumber" in op:
                    errors.append(
                        f"steps[{idx}] ({bid}) edits[{ei}]: non-stringed track {tk} uses stringNumber"
                    )
        for si, sop in enumerate(sops):
            name = sop.get("op")
            if name not in _pc.VALID_STRUCTURE_OPS:
                errors.append(f"steps[{idx}] ({bid}) structure_ops[{si}]: unknown structure op {name!r}")

    plan_hash = compute_plan_hash(plan)
    if plan.get("plan_hash") and plan["plan_hash"] != plan_hash:
        errors.append(f"plan_hash mismatch: header={plan['plan_hash']} computed={plan_hash}")
    return plan_hash, errors


class McpHttpClient:
    """Minimal stdlib JSON-RPC 2.0 Streamable HTTP client with 4-layer error checking."""

    def __init__(self, url: str, timeout: float = 60.0) -> None:
        self.url = url
        self.timeout = timeout
        self._rpc_id = 0

    def _post_json(self, body: dict[str, Any], timeout: float | None = None) -> tuple[int, str]:
        raw = json.dumps(body, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            self.url,
            data=raw,
            headers={"Content-Type": "application/json", "Accept": "application/json"},
            method="POST",
        )
        t = self.timeout if timeout is None else timeout
        try:
            with urllib.request.urlopen(req, timeout=t) as resp:
                return int(resp.status), resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as e:
            err_body = ""
            try:
                err_body = e.read().decode("utf-8", errors="replace")[:500]
            except Exception:
                pass
            raise McpCallError("http", f"HTTP {e.code}: {err_body}") from e
        except (TimeoutError, socket.timeout) as e:
            raise McpCallError("timeout", f"request timed out after {t}s: {e}", is_timeout=True) from e
        except urllib.error.URLError as e:
            reason = getattr(e, "reason", e)
            is_to = isinstance(reason, (TimeoutError, socket.timeout)) or "timed out" in str(reason).lower()
            raise McpCallError("timeout" if is_to else "http", f"URL error: {reason}", is_timeout=is_to) from e

    def initialize(self) -> dict[str, Any]:
        self._rpc_id += 1
        status, text = self._post_json({
            "jsonrpc": "2.0",
            "id": self._rpc_id,
            "method": "initialize",
            "params": {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "gp8-batch-runner", "version": "1.0.0"},
            },
        }, timeout=15.0)
        if status != 200:
            raise McpCallError("http", f"initialize HTTP {status}")
        data = json.loads(text)
        if "error" in data:
            raise McpCallError("jsonrpc", f"initialize error: {data['error']}")
        try:
            self._post_json({"jsonrpc": "2.0", "method": "notifications/initialized"}, timeout=5.0)
        except Exception:
            pass
        return data.get("result") or {}

    def call_tool(self, name: str, arguments: dict[str, Any], timeout: float | None = None) -> dict[str, Any]:
        self._rpc_id += 1
        status, text = self._post_json({
            "jsonrpc": "2.0",
            "id": self._rpc_id,
            "method": "tools/call",
            "params": {"name": name, "arguments": arguments},
        }, timeout=timeout)
        if status != 200:
            raise McpCallError("http", f"{name} HTTP {status}: {text[:300]}")
        try:
            data = json.loads(text)
        except ValueError as e:
            raise McpCallError("jsonrpc", f"{name} invalid JSON response: {e}") from e
        if "error" in data and data["error"] is not None:
            raise McpCallError("jsonrpc", f"{name} JSON-RPC error: {data['error']}")

        result = data.get("result")
        if not isinstance(result, dict):
            raise McpCallError("mcp", f"{name} missing result object")

        is_error = bool(result.get("isError"))
        payload: dict[str, Any] = {}
        content = result.get("content") or []
        if content and isinstance(content[0], dict) and isinstance(content[0].get("text"), str):
            raw_txt = content[0]["text"]
            try:
                parsed = json.loads(raw_txt)
                payload = parsed if isinstance(parsed, dict) else {"raw": parsed}
            except ValueError:
                payload = {"raw_text": raw_txt}

        if is_error:
            msg = payload.get("error") or payload.get("message") or payload.get("raw_text") or "MCP isError=true"
            raise McpCallError("mcp_isError", str(msg), payload)
        if payload.get("ok") is not True:
            msg = payload.get("error") or payload.get("message") or "business ok != true"
            raise McpCallError("business", str(msg), payload)
        return payload


class Journal:
    """Append-only durable JSONL execution journal."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.path.parent.mkdir(parents=True, exist_ok=True)

    def append(self, record: dict[str, Any]) -> None:
        rec = dict(record)
        rec.setdefault("ts", round(time.time(), 3))
        line = json.dumps(rec, ensure_ascii=False) + "\n"
        with self.path.open("a", encoding="utf-8") as f:
            f.write(line)
            f.flush()
            os.fsync(f.fileno())

    def load_state(self) -> dict[str, Any]:
        committed: set[str] = set()
        unknown_batches: set[str] = set()
        plan_hash: str | None = None
        last_doc_id: str | None = None
        last_rev: str | None = None
        if not self.path.exists():
            return {
                "plan_hash": None,
                "committed": committed,
                "unknown": unknown_batches,
                "last_doc_id": None,
                "last_rev": None,
            }
        for line in self.path.read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            ev = json.loads(line)
            kind = ev.get("event")
            if kind == "run_start" and ev.get("plan_hash"):
                plan_hash = ev["plan_hash"]
            elif kind == "batch_intent":
                unknown_batches.add(ev["batch_id"])
            elif kind == "batch_committed":
                bid = ev["batch_id"]
                unknown_batches.discard(bid)
                committed.add(bid)
                last_rev = ev.get("new_revision") or last_rev
            elif kind == "batch_failed":
                bid = ev["batch_id"]
                if ev.get("rollback_state") != "unknown_after_timeout":
                    unknown_batches.discard(bid)
            elif kind == "batch_ack":
                bid = ev["batch_id"]
                unknown_batches.discard(bid)
                if ev.get("resolution") == "committed":
                    committed.add(bid)
            elif kind == "checkpoint_reopened":
                last_doc_id = ev.get("new_document_id") or last_doc_id
                last_rev = ev.get("new_revision") or last_rev
        return {
            "plan_hash": plan_hash,
            "committed": committed,
            "unknown": unknown_batches,
            "last_doc_id": last_doc_id,
            "last_rev": last_rev,
        }


def _extract_revision(payload: dict[str, Any]) -> str | None:
    for key in ("new_revision", "newRevision", "revision"):
        val = payload.get(key)
        if isinstance(val, str) and val:
            return val
    return None


def _extract_undo_remaining(payload: dict[str, Any]) -> int | None:
    val = payload.get("undo_remaining")
    if isinstance(val, int):
        return val
    cur = payload.get("undoCount")
    mx = payload.get("maximumUndo")
    if isinstance(cur, int) and isinstance(mx, int):
        return max(0, mx - cur)
    return None


def _same_path(a: str | None, b: Path | None) -> bool:
    if not a or b is None:
        return False
    try:
        return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(str(b)))
    except Exception:
        return False


def _is_unknown_arg_error(err: McpCallError, arg_name: str) -> bool:
    """Detect older MCP servers rejecting new optional compact args at -32602 validation (zero writes)."""
    if err.layer != "jsonrpc":
        return False
    msg = err.message.lower()
    return ("unknown argument" in msg or "-32602" in msg) and arg_name.lower() in msg


def _do_checkpoint(
    client: McpHttpClient,
    journal: Journal,
    doc_id: str,
    reason: str,
) -> tuple[str, str, int | None, str | None]:
    """Execute gp8_save -> gp8_reopen and rebind live document state."""
    save_res = client.call_tool("gp8_save", {"document_id": doc_id, "force": True}, timeout=60.0)
    journal.append({
        "event": "checkpoint_saved",
        "document_id": doc_id,
        "reason": reason,
        "save_path": save_res.get("savePath") or save_res.get("workingCopyPath"),
    })
    reopen_res = client.call_tool("gp8_reopen", {"document_id": doc_id}, timeout=90.0)
    new_doc_id = reopen_res.get("newDocumentId") or reopen_res.get("documentId") or doc_id
    new_rev = _extract_revision(reopen_res)
    if not new_rev:
        state = client.call_tool("gp8_get_document_state", {"document_id": new_doc_id}, timeout=30.0)
        new_rev = _extract_revision(state)
    if not new_rev:
        raise McpCallError("business", "gp8_reopen returned no new revision", reopen_res)
    undo_rem = _extract_undo_remaining(reopen_res)
    if undo_rem is None:
        try:
            st = client.call_tool("gp8_stack_state", {"document_id": new_doc_id}, timeout=15.0)
            undo_rem = _extract_undo_remaining(st)
        except McpCallError:
            undo_rem = None
    wc_path = reopen_res.get("workingCopyPath") or reopen_res.get("savePath")
    journal.append({
        "event": "checkpoint_reopened",
        "old_document_id": doc_id,
        "new_document_id": new_doc_id,
        "new_revision": new_rev,
        "undo_remaining": undo_rem,
        "working_copy_path": wc_path,
        "reason": reason,
    })
    return new_doc_id, new_rev, undo_rem, wc_path


def _run_verification(
    client: McpHttpClient,
    doc_id: str,
    verify_manifest: Path,
    mir_python: str,
    cache_mb: float,
    out_summary: Path,
) -> dict[str, Any]:
    spec = json.loads(verify_manifest.read_text(encoding="utf-8"))
    items = spec if isinstance(spec, list) else spec.get("items", [])
    compare_jobs: list[dict[str, Any]] = []
    for idx, it in enumerate(items):
        args: dict[str, Any] = {
            "document_id": doc_id,
            "output_path": it["gp_wav"],
            "overwrite": True,
            "ensure_parent": True,
        }
        if "bar_from" in it:
            args["bar_from"] = int(it["bar_from"])
        if "bar_to" in it:
            args["bar_to"] = int(it["bar_to"])
        if "track" in it:
            args["track"] = int(it["track"])
        client.call_tool("gp8_export_wav", args, timeout=60.0)
        compare_jobs.append({
            "id": it.get("id", f"v{idx + 1}"),
            "ref": it["ref"],
            "gp_wav": it["gp_wav"],
            "bpm": it["bpm"],
            "bar_from": it["bar_from"],
            "bar_to": it["bar_to"],
            "beats_per_bar": it.get("beats_per_bar", 4.0),
            "offset": it.get("offset", 0.0),
            "gp_offset": it.get("gp_offset", 0.0),
            "gp_full_song": it.get("gp_full_song", False),
            "threshold": it.get("threshold", 0.72),
            "out": it.get("out", ""),
        })

    batch_manifest = out_summary.parent / (out_summary.stem + ".compare_jobs.json")
    batch_manifest.parent.mkdir(parents=True, exist_ok=True)
    batch_manifest.write_text(json.dumps({"jobs": compare_jobs}, ensure_ascii=False, indent=2), encoding="utf-8")

    mir_probe_py = _SCRIPT_DIR / "mir_probe.py"
    cmd = [
        mir_python,
        str(mir_probe_py),
        "compare-batch",
        "--manifest", str(batch_manifest),
        "--cache-mb", str(cache_mb),
        "--out", str(out_summary),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise McpCallError("verify", f"mir_probe compare-batch failed (rc={proc.returncode}): {proc.stderr[:400]}")
    return json.loads(out_summary.read_text(encoding="utf-8"))


def run_plan(
    *,
    plan_path: Path,
    url: str,
    journal_path: Path,
    document_id: str | None = None,
    original_gp: Path | None = None,
    track_meta_path: Path | None = None,
    resume: bool = False,
    ack_unknown: dict[str, str] | None = None,
    undo_reserve: int = 12,
    honor_static_checkpoints: bool = False,
    save_at_end: bool = True,
    request_timeout: float = 60.0,
    verify_manifest: Path | None = None,
    mir_python: str | None = None,
    cache_mb: float = 128.0,
    response_mode: str = "compact",
) -> tuple[int, dict[str, Any]]:
    started = time.monotonic()
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    track_meta = _pc._load_track_meta(track_meta_path)
    plan_hash, preflight_errors = preflight_plan(plan, track_meta)
    if preflight_errors:
        return 2, {
            "status": "preflight_failed",
            "rollback_state": "zero_writes",
            "errors": preflight_errors,
        }

    orig_sha_before = file_sha256(original_gp) if original_gp and original_gp.exists() else None
    if original_gp and orig_sha_before is None:
        return 2, {
            "status": "preflight_failed",
            "rollback_state": "zero_writes",
            "errors": [f"original_gp not found: {original_gp}"],
        }

    journal = Journal(journal_path)
    prior = journal.load_state()
    if resume:
        if prior["plan_hash"] and prior["plan_hash"] != plan_hash:
            return 2, {
                "status": "resume_plan_mismatch",
                "rollback_state": "zero_writes",
                "errors": [f"journal plan_hash {prior['plan_hash']} != current {plan_hash}"],
            }
        for bid, resolution in (ack_unknown or {}).items():
            if resolution not in ("committed", "not_applied"):
                return 2, {
                    "status": "invalid_ack",
                    "rollback_state": "unknown_after_timeout",
                    "errors": [f"ack for {bid} must be 'committed' or 'not_applied'"],
                }
            journal.append({"event": "batch_ack", "batch_id": bid, "resolution": resolution})
        prior = journal.load_state()
        if prior["unknown"]:
            return 3, {
                "status": "blocked_unknown_outcome",
                "rollback_state": "unknown_after_timeout",
                "unknown_batches": sorted(prior["unknown"]),
                "message": "Previous batch timed out or exited before confirmation; inspect GP8 and pass --ack-unknown-batch <id>=committed|not_applied",
            }

    committed_batches: set[str] = set(prior["committed"]) if resume else set()
    client = McpHttpClient(url, timeout=request_timeout)
    client.initialize()

    use_compact = (response_mode == "compact")
    # Bind live document_id, revision, working copy path, and undo stack
    summary_args: dict[str, Any] = {"document_id": document_id} if document_id else {}
    if use_compact:
        summary_args["compact"] = True
    try:
        summary = client.call_tool("gp8_get_score_summary", summary_args, timeout=30.0)
    except McpCallError as err:
        if use_compact and _is_unknown_arg_error(err, "compact"):
            use_compact = False
            summary_args.pop("compact", None)
            summary = client.call_tool("gp8_get_score_summary", summary_args, timeout=30.0)
        else:
            raise
    doc_id = document_id or summary.get("documentId") or summary.get("document_id") or prior["last_doc_id"]
    if not doc_id:
        return 2, {"status": "no_document_id", "rollback_state": "zero_writes"}

    doc_state = client.call_tool("gp8_get_document_state", {"document_id": doc_id}, timeout=30.0)
    rev = _extract_revision(doc_state) or _extract_revision(summary)
    if not rev:
        return 2, {"status": "no_revision", "rollback_state": "zero_writes"}

    opened_path = doc_state.get("openedFilePath") or doc_state.get("workingCopyPath")
    save_path = doc_state.get("saveFilePath") or doc_state.get("savePath")
    if _same_path(opened_path, original_gp) or _same_path(save_path, original_gp):
        return 2, {
            "status": "original_path_guard_triggered",
            "rollback_state": "zero_writes",
            "errors": ["GP8 active document points directly to original_gp; refusing to write"],
        }

    undo_rem: int | None = None
    try:
        stack_st = client.call_tool("gp8_stack_state", {"document_id": doc_id}, timeout=15.0)
        undo_rem = _extract_undo_remaining(stack_st)
    except McpCallError:
        undo_rem = None

    journal.append({
        "event": "run_start",
        "plan_hash": plan_hash,
        "document_id": doc_id,
        "revision": rev,
        "undo_remaining": undo_rem,
        "original_sha256": orig_sha_before,
        "resume": resume,
    })

    steps = plan["steps"]
    total_apply = sum(1 for s in steps if s.get("action") == "gp8_apply_edits")
    committed_this_run = 0
    skipped_resumed = 0
    restarts = 0
    static_restarts_skipped = 0

    for step in steps:
        action = step.get("action")
        if action == "save_and_restart_gp8":
            if honor_static_checkpoints or (undo_rem is not None and undo_rem <= undo_reserve + 15):
                doc_id, rev, undo_rem, _ = _do_checkpoint(client, journal, doc_id, step.get("reason", "static"))
                restarts += 1
            else:
                static_restarts_skipped += 1
            continue

        if action != "gp8_apply_edits":
            continue

        bid = step["batch_id"]
        if bid in committed_batches:
            skipped_resumed += 1
            continue

        est_undo = int(step.get("estimated_undo_steps") or 1)
        if undo_rem is not None and (undo_rem - est_undo) < undo_reserve:
            doc_id, rev, undo_rem, _ = _do_checkpoint(
                client, journal, doc_id, f"dynamic_undo_low (rem={undo_rem}, need={est_undo})"
            )
            restarts += 1

        payload = dict(step["payload"])
        req_id = f"r-{plan_hash[:10]}-{bid}"
        payload_sha = _pc._canonical_sha256(payload)
        call_args = {
            "document_id": doc_id,
            "expected_revision": rev,
            "request_id": req_id,
            **payload,
        }
        if use_compact and "response_mode" not in call_args:
            call_args["response_mode"] = "compact"

        journal.append({
            "event": "batch_intent",
            "batch_id": bid,
            "request_id": req_id,
            "payload_sha256": payload_sha,
            "expected_revision": rev,
        })

        try:
            try:
                res = client.call_tool("gp8_apply_edits", call_args, timeout=request_timeout)
            except McpCallError as first_err:
                if use_compact and _is_unknown_arg_error(first_err, "response_mode"):
                    use_compact = False
                    call_args.pop("response_mode", None)
                    res = client.call_tool("gp8_apply_edits", call_args, timeout=request_timeout)
                else:
                    raise
        except McpCallError as err:
            if err.is_timeout:
                rb_state = "unknown_after_timeout"
                rc = 3
            elif committed_this_run == 0 and not committed_batches:
                rb_state = "zero_writes"
                rc = 1
            elif err.layer == "business" and err.payload.get("rolled_back") is True:
                rb_state = "auto_rolled_back" if committed_this_run == 0 else "partial_committed"
                rc = 1
            else:
                rb_state = "partial_committed" if (committed_this_run > 0 or committed_batches) else "zero_writes"
                rc = 1

            journal.append({
                "event": "batch_failed",
                "batch_id": bid,
                "request_id": req_id,
                "layer": err.layer,
                "error": err.message,
                "detail": err.payload.get("detail"),
                "rollback_state": rb_state,
            })
            orig_intact = (
                file_sha256(original_gp) == orig_sha_before
                if (original_gp and orig_sha_before) else None
            )
            return rc, {
                "status": "failed",
                "failed_batch": bid,
                "error_layer": err.layer,
                "error": err.message,
                "detail": err.payload.get("detail"),
                "rollback_state": rb_state,
                "committed_total": len(committed_batches),
                "committed_this_run": committed_this_run,
                "total_batches": total_apply,
                "restarts": restarts,
                "static_restarts_skipped": static_restarts_skipped,
                "original_sha256_intact": orig_intact,
                "elapsed_sec": round(time.monotonic() - started, 2),
            }

        new_rev = _extract_revision(res)
        if not new_rev:
            journal.append({
                "event": "batch_failed",
                "batch_id": bid,
                "request_id": req_id,
                "layer": "business",
                "error": "missing new_revision in apply_edits response",
                "rollback_state": "partial_committed",
            })
            return 1, {
                "status": "failed",
                "failed_batch": bid,
                "error_layer": "business",
                "error": "missing new_revision in apply_edits response",
                "rollback_state": "partial_committed",
                "committed_total": len(committed_batches),
                "total_batches": total_apply,
            }

        rev = new_rev
        new_undo = _extract_undo_remaining(res)
        if new_undo is not None:
            undo_rem = new_undo
        elif undo_rem is not None:
            undo_rem = max(0, undo_rem - est_undo)

        committed_batches.add(bid)
        committed_this_run += 1
        journal.append({
            "event": "batch_committed",
            "batch_id": bid,
            "request_id": req_id,
            "new_revision": rev,
            "undo_remaining": undo_rem,
        })

        if res.get("undo_low_warning") is True and committed_this_run + skipped_resumed < total_apply:
            doc_id, rev, undo_rem, _ = _do_checkpoint(client, journal, doc_id, "undo_low_warning")
            restarts += 1

    if save_at_end and committed_this_run > 0:
        client.call_tool("gp8_save", {"document_id": doc_id, "force": True}, timeout=60.0)
        journal.append({"event": "final_saved", "document_id": doc_id, "revision": rev})

    verify_summary: dict[str, Any] | None = None
    if verify_manifest is not None:
        py_exe = mir_python or os.environ.get("GP8_MIR_PYTHON") or sys.executable
        verify_out = journal_path.parent / (journal_path.stem + ".verify.json")
        verify_summary = _run_verification(client, doc_id, verify_manifest, py_exe, cache_mb, verify_out)
        journal.append({"event": "verify_done", "all_passed": verify_summary.get("all_passed")})

    orig_intact: bool | None = None
    if original_gp and orig_sha_before:
        orig_intact = file_sha256(original_gp) == orig_sha_before
        if not orig_intact:
            return 4, {
                "status": "original_file_modified",
                "rollback_state": "partial_committed",
                "original_sha256_intact": False,
                "committed_total": len(committed_batches),
                "total_batches": total_apply,
            }

    return 0, {
        "status": "ok",
        "plan_hash": plan_hash,
        "document_id": doc_id,
        "final_revision": rev,
        "undo_remaining": undo_rem,
        "committed_total": len(committed_batches),
        "committed_this_run": committed_this_run,
        "skipped_resumed": skipped_resumed,
        "total_batches": total_apply,
        "restarts": restarts,
        "static_restarts_skipped": static_restarts_skipped,
        "original_sha256_intact": orig_intact,
        "verify": verify_summary,
        "elapsed_sec": round(time.monotonic() - started, 2),
    }


def _parse_acks(items: list[str]) -> dict[str, str]:
    out: dict[str, str] = {}
    for raw in items:
        if "=" not in raw:
            raise ValueError(f"invalid --ack-unknown-batch {raw!r}; expected BATCH_ID=committed|not_applied")
        k, v = raw.split("=", 1)
        out[k.strip()] = v.strip()
    return out


def format_compact_summary(report: dict[str, Any]) -> str:
    lines = [
        f"STATUS: {report.get('status')} | batches={report.get('committed_total', 0)}/{report.get('total_batches', 0)} "
        f"(this_run={report.get('committed_this_run', 0)}, resumed={report.get('skipped_resumed', 0)})",
        f"CHECKPOINTS: restarts={report.get('restarts', 0)} (static_skipped={report.get('static_restarts_skipped', 0)}) "
        f"| undo_rem={report.get('undo_remaining')} | elapsed={report.get('elapsed_sec')}s",
    ]
    if report.get("final_revision"):
        lines.append(f"DOC: {report.get('document_id')} | rev={report.get('final_revision')}")
    if report.get("original_sha256_intact") is not None:
        lines.append(f"ORIGINAL_SHA256_INTACT: {report['original_sha256_intact']}")
    if report.get("status") != "ok":
        lines.append(
            f"ERROR: batch={report.get('failed_batch')} layer={report.get('error_layer')} "
            f"rollback={report.get('rollback_state')} msg={report.get('error')}"
        )
        if report.get("detail"):
            lines.append(f"DETAIL: {report['detail']}")
        if report.get("errors"):
            for e in report["errors"][:5]:
                lines.append(f"  - {e}")
    if isinstance(report.get("verify"), dict):
        v = report["verify"]
        lines.append(
            f"VERIFY: all_passed={v.get('all_passed')} jobs={v.get('jobs')} "
            f"cache_hits={v.get('cache_hits')}/{int(v.get('cache_hits', 0)) + int(v.get('cache_misses', 0))}"
        )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="GP8 MCP formal batch runner with journal, dynamic undo, and stop-on-first-error.")
    parser.add_argument("--plan", required=True, help="Compiled plan JSON from patch_compiler.py")
    parser.add_argument("--url", default="http://127.0.0.1:53125/mcp", help="GP8 MCP HTTP endpoint")
    parser.add_argument("--journal", required=True, help="Persistent JSONL journal file path")
    parser.add_argument("--document-id", default=None, help="Optional explicit GP8 document_id")
    parser.add_argument("--original-gp", default=None, help="Read-only original .gp path for SHA-256 guard")
    parser.add_argument("--track-meta", default=None, help="Optional track metadata JSON for preflight")
    parser.add_argument("--resume", action="store_true", help="Resume from existing journal")
    parser.add_argument("--ack-unknown-batch", action="append", default=[], help="Resolve timeout_unknown batch: BATCH_ID=committed|not_applied")
    parser.add_argument("--undo-reserve", type=int, default=12, help="Minimum undo_remaining buffer before dynamic checkpoint (default: 12)")
    parser.add_argument("--honor-static-checkpoints", action="store_true", help="Always execute static save_and_restart_gp8 steps")
    parser.add_argument("--no-final-save", action="store_true", help="Skip final gp8_save after last batch")
    parser.add_argument("--timeout", type=float, default=60.0, help="Per-request HTTP timeout in seconds")
    parser.add_argument("--verify-manifest", default=None, help="Optional post-run WAV export + compare-batch manifest JSON")
    parser.add_argument("--mir-python", default=None, help="Python executable for mir_probe.py compare-batch")
    parser.add_argument("--cache-mb", type=float, default=128.0, help="Bounded CQT cache size in MiB")
    parser.add_argument("--response-mode", choices=("compact", "full"), default="compact",
                        help="MCP response verbosity for summary/apply_edits (default: compact; auto-falls back on older servers)")
    parser.add_argument("--report", default=None, help="Optional JSON report output path")
    args = parser.parse_args()

    acks = _parse_acks(args.ack_unknown_batch)
    rc, report = run_plan(
        plan_path=Path(args.plan),
        url=args.url,
        journal_path=Path(args.journal),
        document_id=args.document_id,
        original_gp=Path(args.original_gp) if args.original_gp else None,
        track_meta_path=Path(args.track_meta) if args.track_meta else None,
        resume=args.resume,
        ack_unknown=acks,
        undo_reserve=args.undo_reserve,
        honor_static_checkpoints=args.honor_static_checkpoints,
        save_at_end=not args.no_final_save,
        request_timeout=args.timeout,
        verify_manifest=Path(args.verify_manifest) if args.verify_manifest else None,
        mir_python=args.mir_python,
        cache_mb=args.cache_mb,
        response_mode=args.response_mode,
    )
    if args.report:
        rp = Path(args.report)
        rp.parent.mkdir(parents=True, exist_ok=True)
        rp.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(format_compact_summary(report))
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
