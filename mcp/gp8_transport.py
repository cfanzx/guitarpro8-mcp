#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_transport.py - GP8 named-pipe client and MCP HTTP/JSON-RPC transport.

Extracted from gp8_mcp_server.py (slimming step 2). Owns:
  * Gp8PipeClient / pipe_call (serial named-pipe client + timeout/logging),
  * GuitarPro process discovery (list_guitarpro_pids),
  * RpcError and the HTTP/JSON-RPC MCP protocol (handle_rpc, Handler, Server, main).
The tool registry / dispatcher is injected via configure_protocol() by the entry module.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import sys
import threading
import time
import traceback
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

SERVER_NAME = "gp8-m25-mcp"
SERVER_VERSION = "0.24.3"
SUPPORTED_PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
DEFAULT_PROTOCOL_VERSION = "2025-06-18"

DEFAULT_PORT = 53125
DEFAULT_PIPE_TIMEOUT = 45.0
DEFAULT_WRITE_TIMEOUT = 90.0

# Entry-module override bridge: preserves monkeypatch compatibility for
# gp8_mcp_server.pipe_call / list_guitarpro_pids / _p0b_* in offline tests.
_ENTRY_MODULE = None


def bind_entry(entry) -> None:
    global _ENTRY_MODULE
    _ENTRY_MODULE = entry


def live_function(name, fallback):
    ent = _ENTRY_MODULE
    if ent is not None:
        fn = getattr(ent, name, None)
        if fn is not None:
            return fn
    return fallback


def live_call(name, fallback, *args, **kwargs):
    return live_function(name, fallback)(*args, **kwargs)



# --------------------------------------------------------------- MCP core

class RpcError(Exception):
    def __init__(self, code: int, message: str, data=None):
        super().__init__(message)
        self.code = code
        self.message = message
        self.data = data



# --------------------------------------------------------------- logging

_log_lock = threading.Lock()
_log_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mcp-server-log.jsonl")


def set_log_path(path: str) -> None:
    global _log_path
    _log_path = path


def _now_iso() -> str:
    now = time.time()
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(now)) + ".%03d" % int((now % 1) * 1000)


def log_record(rec: dict) -> None:
    rec = {"t": _now_iso(), **rec}
    line = json.dumps(rec, ensure_ascii=False, separators=(",", ":"))
    try:
        with _log_lock:
            with open(_log_path, "a", encoding="utf-8") as f:
                f.write(line + "\n")
    except Exception:
        # Logging must never break request handling.
        pass



# ------------------------------------------------------- process discovery

_k32 = ctypes.WinDLL("kernel32", use_last_error=True)

PROCESSENTRY32W_FIELDS = [
    ("dwSize", wintypes.DWORD),
    ("cntUsage", wintypes.DWORD),
    ("th32ProcessID", wintypes.DWORD),
    ("th32DefaultHeapID", ctypes.c_void_p),
    ("th32ModuleID", wintypes.DWORD),
    ("cntThreads", wintypes.DWORD),
    ("th32ParentProcessID", wintypes.DWORD),
    ("pcPriClassBase", wintypes.LONG),
    ("dwFlags", wintypes.DWORD),
    ("szExeFile", wintypes.WCHAR * 260),
]


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = PROCESSENTRY32W_FIELDS


_k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
_k32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
_k32.Process32FirstW.restype = wintypes.BOOL
_k32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
_k32.Process32NextW.restype = wintypes.BOOL
_k32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
_k32.CloseHandle.restype = wintypes.BOOL
_k32.CloseHandle.argtypes = [wintypes.HANDLE]
_k32.OpenProcess.restype = wintypes.HANDLE
_k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
_k32.GetProcessTimes.restype = wintypes.BOOL
_k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4

_u32 = ctypes.WinDLL("user32", use_last_error=True)
_EnumWindowsProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
_u32.EnumWindows.restype = wintypes.BOOL
_u32.EnumWindows.argtypes = [_EnumWindowsProc, wintypes.LPARAM]
_u32.GetWindowThreadProcessId.restype = wintypes.DWORD
_u32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
_u32.IsWindowVisible.restype = wintypes.BOOL
_u32.IsWindowVisible.argtypes = [wintypes.HWND]
_u32.GetWindowTextW.restype = ctypes.c_int
_u32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
_u32.SendMessageTimeoutW.restype = ctypes.c_ssize_t
_u32.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
                                     wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)]

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
WM_NULL = 0
SMTO_ABORTIFHUNG = 0x0002

_WaitNamedPipeW = ctypes.WinDLL("kernel32", use_last_error=True).WaitNamedPipeW
_WaitNamedPipeW.restype = wintypes.BOOL
_WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]

TH32CS_SNAPPROCESS = 0x00000002
ERROR_FILE_NOT_FOUND = 2
ERROR_PIPE_BUSY = 231
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value


def list_guitarpro_pids() -> list[int]:
    """Enumerate running GuitarPro.exe PIDs with the Toolhelp snapshot API."""
    snap = _k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        return []
    pids: list[int] = []
    try:
        entry = PROCESSENTRY32W()
        entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
        ok = _k32.Process32FirstW(snap, ctypes.byref(entry))
        while ok:
            if entry.szExeFile.lower() == "guitarpro.exe":
                pids.append(int(entry.th32ProcessID))
            ok = _k32.Process32NextW(snap, ctypes.byref(entry))
    finally:
        _k32.CloseHandle(snap)
    return sorted(pids)


def _process_uptime(pid: int) -> float | None:
    handle = _k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return None
    try:
        times = [wintypes.FILETIME() for _ in range(4)]
        if not _k32.GetProcessTimes(handle, *(ctypes.byref(t) for t in times)):
            return None
        # FILETIME counts 100 ns ticks since 1601, time.time() uses the Unix epoch.
        ticks = (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
        return max(0.0, time.time() - (ticks - 116444736000000000) / 10_000_000)
    finally:
        _k32.CloseHandle(handle)


def inspect_guitarpro_process(pid: int, *, listening: bool | None = None) -> dict:
    """Collect independent, best-effort diagnostics. Never terminate a process."""
    pid = int(pid)
    hwnd, title, responding = None, "", None

    @_EnumWindowsProc
    def visit(window, _):
        nonlocal hwnd, title
        owner = wintypes.DWORD()
        try:
            _u32.GetWindowThreadProcessId(window, ctypes.byref(owner))
            if owner.value == pid and _u32.IsWindowVisible(window):
                hwnd = window
                buf = ctypes.create_unicode_buffer(1024)
                _u32.GetWindowTextW(window, buf, len(buf))
                title = buf.value
                # Prefer a titled window, but even an untitled splash counts.
                return not title
        except OSError:
            pass
        return True

    try:
        _u32.EnumWindows(visit, 0)
        if hwnd:
            result = ctypes.c_size_t()
            responding = bool(_u32.SendMessageTimeoutW(
                hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 500, ctypes.byref(result)))
    except OSError:
        pass
    try:
        uptime = _process_uptime(pid)
    except OSError:
        uptime = None
    if listening is None:
        try:
            listening = bool(pipe_listening(pid))
        except OSError:
            listening = False
    return {"pid": pid, "pipe": pipe_name(pid), "pipe_listening": listening,
            "has_visible_window": bool(hwnd), "window_title": title,
            "responding": responding, "uptime_sec": uptime,
            "likely_zombie": not listening and not hwnd and (uptime is None or uptime >= 20.0)}



# ---------------------------------------------------------- pipe transport


class PipeFailure(Exception):
    def __init__(self, code: str, message: str, **extra):
        super().__init__(message)
        self.code = code
        self.message = message
        self.extra = extra

    def to_dict(self) -> dict:
        out = {"ok": False, "error": self.code, "message": self.message}
        out.update(self.extra)
        return out


def pipe_name(pid: int) -> str:
    return "\\\\.\\pipe\\gp8_hand_%d" % int(pid)


def pipe_listening(pid: int) -> bool:
    r"""True if a \\.\pipe\gp8_hand_<pid> instance exists (and is connectable)."""
    ok = _WaitNamedPipeW(pipe_name(pid), 0)
    if ok:
        return True
    return ctypes.get_last_error() == ERROR_PIPE_BUSY


def _pipe_call_sync(pid: int, command: str, connect_timeout_ms: int = 2500) -> dict:
    name = pipe_name(pid)
    if not pipe_listening(pid):
        raise PipeFailure(
            "pipe_missing",
            "Named pipe %s not found (GuitarPro pid %d is not running or Gp8HandM25.dll is not injected)."
            % (name, pid),
            pid=pid,
            pipe=name,
        )
    deadline = time.monotonic() + connect_timeout_ms / 1000.0
    handle = None
    while True:
        try:
            handle = open(name, "r+b", buffering=0)
            break
        except OSError as e:
            winerr = getattr(e, "winerror", None)
            if winerr == ERROR_PIPE_BUSY and time.monotonic() < deadline:
                _WaitNamedPipeW(name, 100)
                continue
            # Python's open() on a missing named pipe raises FileNotFoundError
            # with winerror=None, so also match FileNotFoundError/errno 2.
            if winerr == ERROR_FILE_NOT_FOUND or isinstance(e, FileNotFoundError) or getattr(e, "errno", None) == 2:
                raise PipeFailure(
                    "pipe_missing",
                    "Named pipe %s not found (GuitarPro pid %d is not running or Gp8HandM25.dll is not injected)."
                    % (name, pid),
                    pid=pid,
                    pipe=name,
                ) from e
            if winerr == ERROR_PIPE_BUSY:
                raise PipeFailure(
                    "pipe_busy",
                    "Named pipe %s stayed busy for %.1fs." % (name, connect_timeout_ms / 1000.0),
                    pid=pid,
                    pipe=name,
                ) from e
            raise PipeFailure(
                "pipe_connect_failed",
                "Could not connect to %s: %s" % (name, e),
                pid=pid,
                pipe=name,
                winerror=winerr,
            ) from e
    try:
        handle.write((command + "\n").encode("utf-8"))
        handle.flush()
        buf = b""
        while b"\n" not in buf:
            chunk = handle.read(65536)
            if not chunk:
                break
            buf += chunk
    except OSError as e:
        raise PipeFailure(
            "pipe_io_failed",
            "Named pipe I/O failed for %s: %s" % (name, e),
            pid=pid,
            pipe=name,
            winerror=getattr(e, "winerror", None),
        ) from e
    finally:
        try:
            handle.close()
        except OSError:
            pass
    line = buf.split(b"\n", 1)[0].decode("utf-8", "replace").strip()
    if not line:
        raise PipeFailure("empty_response", "Named pipe %s returned no line." % name, pid=pid, pipe=name)
    try:
        parsed = json.loads(line)
    except ValueError as e:
        raise PipeFailure(
            "invalid_json_from_pipe",
            "Named pipe %s returned non-JSON: %s" % (name, e),
            pid=pid,
            pipe=name,
            raw=line[:2000],
        ) from e
    if not isinstance(parsed, dict):
        raise PipeFailure(
            "invalid_json_from_pipe",
            "Named pipe %s returned a non-object JSON value." % name,
            pid=pid,
            pipe=name,
        )
    return parsed


# The DLL pipe server is serial; the MCP also serializes its own callers so
# several Codex Desktop sessions hitting the same 53125 server queue cleanly
# instead of racing for the single pipe instance.
_PIPE_SERIAL_LOCK = threading.Lock()


class Gp8PipeClient:
    """Serial named-pipe client for gp8_hand_<pid> (one JSON line per command)."""

    def __init__(self, default_timeout: float = DEFAULT_PIPE_TIMEOUT):
        self.default_timeout = default_timeout

    def listening(self, pid: int) -> bool:
        return pipe_listening(pid)

    def call(self, pid: int, command: str, timeout: float | None = None) -> dict:
        with _PIPE_SERIAL_LOCK:
            return _pipe_call_locked(pid, command, self.default_timeout if timeout is None else timeout)


_DEFAULT_PIPE_CLIENT = Gp8PipeClient()


def pipe_call(pid: int, command: str, timeout: float = DEFAULT_PIPE_TIMEOUT) -> dict:
    """Run one pipe command with an overall wall-clock timeout (globally serial)."""
    return _DEFAULT_PIPE_CLIENT.call(pid, command, timeout)


def flags_rejected(reply, command: str) -> bool:
    """Distinguish an unsupported syntax from a real document guard failure."""
    if not isinstance(reply, dict) or reply.get("ok") is not False:
        return False
    if reply.get("error") == "invalid_argument":
        return True
    # Pre-0.19.3 readers compared the entire argument tail to the active ID.
    # Only the exact echoed tail proves that the flags were parsed as part of it.
    verb, _, tail = command.partition(" ")
    echo = {"doc_state": "requestedDocumentId", "score_summary": "expected"}.get(verb)
    return (echo is not None and " " in tail and reply.get("error") == "document_id_mismatch"
            and reply.get(echo) == tail)


def pipe_call_compat(pid: int, command: str, timeout: float, legacy_command: str | None = None) -> dict:
    """Retry only explicit flag rejections. Never replay a timeout or partial write."""
    reply = live_call("pipe_call", pipe_call, pid, command, timeout)
    if legacy_command and legacy_command != command and flags_rejected(reply, command):
        return live_call("pipe_call", pipe_call, pid, legacy_command, timeout)
    return reply


def _pipe_call_locked(pid: int, command: str, timeout: float = DEFAULT_PIPE_TIMEOUT) -> dict:
    box: dict = {}

    def worker() -> None:
        try:
            box["response"] = _pipe_call_sync(pid, command)
        except BaseException as e:  # noqa: BLE001 - transported to caller
            box["error"] = e

    th = threading.Thread(target=worker, name="gp8-pipe-%d" % pid, daemon=True)
    started = time.monotonic()
    th.start()
    th.join(timeout)
    elapsed_ms = round((time.monotonic() - started) * 1000.0, 1)
    if th.is_alive():
        failure = PipeFailure(
            "pipe_timeout",
            "Named pipe command %r to pid %d did not finish within %.1fs."
            % (command, pid, timeout),
            pid=pid,
            pipe=pipe_name(pid),
            timeout_sec=timeout,
        )
        log_record({"kind": "pipe", "pid": pid, "cmd": command, "ok": False,
                    "error": failure.code, "ms": elapsed_ms})
        raise failure
    if "error" in box:
        err = box["error"]
        if isinstance(err, PipeFailure):
            log_record({"kind": "pipe", "pid": pid, "cmd": command, "ok": False,
                        "error": err.code, "ms": elapsed_ms})
            raise err
        failure = PipeFailure("pipe_internal_error", "Unexpected pipe client error: %r" % (err,),
                              pid=pid, pipe=pipe_name(pid))
        log_record({"kind": "pipe", "pid": pid, "cmd": command, "ok": False,
                    "error": failure.code, "ms": elapsed_ms})
        raise failure
    response = box["response"]
    ok = response.get("ok") is True
    log_record({
        "kind": "pipe",
        "pid": pid,
        "cmd": command,
        "ok": ok,
        "error": response.get("error") if not ok else None,
        "ms": elapsed_ms,
        "resp_bytes": len(json.dumps(response, ensure_ascii=False)),
    })
    return response



def _resolve_pid(pid_arg) -> int:
    if pid_arg is not None:
        return int(pid_arg)
    pids = live_call("list_guitarpro_pids", list_guitarpro_pids)
    if not pids:
        raise PipeFailure(
            "gp8_not_running",
            "No GuitarPro.exe process is running. Start Guitar Pro 8 and inject Gp8HandM25.dll, then retry.",
            guitarpro_pids=[],
        )
    if len(pids) > 1:
        raise PipeFailure(
            "multiple_gp8_processes",
            "Multiple GuitarPro.exe processes are running; pass the pid argument explicitly.",
            guitarpro_pids=pids,
        )
    return pids[0]


def _tool_content(payload: dict, is_error: bool) -> dict:
    text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    return {"content": [{"type": "text", "text": text}], "isError": bool(is_error)}


def pipe_failure_result(name, e):
    err = e.to_dict()
    err["tool"] = name
    if "hint" not in err:
        err["hint"] = (
            "Start Guitar Pro 8, inject Gp8HandM25.dll into GuitarPro.exe, then retry. "
            "Use gp8_status to inspect process/pipe availability."
        )
    return err


def post_process_pipe_payload(name, payload, args, pid):
    payload = dict(payload)
    payload.setdefault("tool", name)
    payload.setdefault("pid", pid)
    bpath = payload.get("backup_path")
    if isinstance(bpath, str) and bpath and not payload.get("backup_sha256") and os.path.isfile(bpath):
        try:
            h = hashlib.sha256()
            with open(bpath, "rb") as fh:
                for chunk in iter(lambda: fh.read(1 << 20), b""):
                    h.update(chunk)
            payload["backup_sha256"] = h.hexdigest()
        except OSError:
            pass
    payload.pop("_pipe_command", None)
    if name == "gp8_get_cursor_state" and args.get("document_id"):
        cur = payload.get("documentId")
        if cur and cur != args["document_id"]:
            payload = {"ok": False, "cmd": "cursor_state", "error": "document_id_mismatch",
                       "requestedDocumentId": args["document_id"], "currentDocumentId": cur,
                       "tool": name, "pid": pid}
    if name == "gp8_apply_edits" and args.get("_legacy_string_used") and payload.get("ok") is True:
        warnings = payload.get("warnings")
        if not isinstance(warnings, list):
            warnings = []
            payload["warnings"] = warnings
        warnings.append(
            "legacy_string_index_used: edit field 'string' is the GPIF 0-based stringIndex "
            "(deprecated); prefer 1-based 'stringNumber' on stringed tracks")
    if "new_revision" in payload and "newRevision" not in payload:
        payload["newRevision"] = payload["new_revision"]
    elif "newRevision" in payload and "new_revision" not in payload:
        payload["new_revision"] = payload["newRevision"]
    return payload


# ------------------------------------------------------------ MCP protocol
_PROTOCOL_TOOLS = None
_PROTOCOL_INSTRUCTIONS = None
_PROTOCOL_TOOL_CALL = None
_PROTOCOL_TOOL_SELECTOR = None
_ACTIVE_TOOLSET = "full"
_ACTIVE_COMPACT_SCHEMA = False


def configure_protocol(tools, instructions, tool_call_fn, tool_selector=None) -> None:
    global _PROTOCOL_TOOLS, _PROTOCOL_INSTRUCTIONS, _PROTOCOL_TOOL_CALL, _PROTOCOL_TOOL_SELECTOR
    _PROTOCOL_TOOLS = tools
    _PROTOCOL_INSTRUCTIONS = instructions
    _PROTOCOL_TOOL_CALL = tool_call_fn
    _PROTOCOL_TOOL_SELECTOR = tool_selector


def set_protocol_tools(tools, *, toolset: str = "full", compact_schema: bool = False) -> None:
    global _PROTOCOL_TOOLS, _ACTIVE_TOOLSET, _ACTIVE_COMPACT_SCHEMA
    _PROTOCOL_TOOLS = tools
    _ACTIVE_TOOLSET = toolset
    _ACTIVE_COMPACT_SCHEMA = bool(compact_schema)



def _tool_meta(msg: dict) -> dict:
    method = msg.get("method")
    out = {"method": method}
    if "id" in msg:
        out["id"] = msg.get("id")
    if method == "tools/call":
        params = msg.get("params") or {}
        out["tool"] = params.get("name")
        args = params.get("arguments")
        if isinstance(args, dict):
            out["arguments"] = args
    return out


def handle_rpc(msg) -> dict | None:
    """Handle one JSON-RPC message. Returns response object, or None for notifications."""
    if not isinstance(msg, dict):
        return {"jsonrpc": "2.0", "id": None,
                "error": {"code": -32600, "message": "Invalid Request"}}
    method = msg.get("method")
    has_id = "id" in msg
    mid = msg.get("id")
    if not isinstance(method, str):
        if not has_id:
            return None
        return {"jsonrpc": "2.0", "id": mid,
                "error": {"code": -32600, "message": "Invalid Request: missing method"}}
    try:
        if method == "initialize":
            params = msg.get("params") or {}
            requested = params.get("protocolVersion") if isinstance(params, dict) else None
            version = requested if requested in SUPPORTED_PROTOCOL_VERSIONS else DEFAULT_PROTOCOL_VERSION
            result = {
                "protocolVersion": version,
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {
                    "name": SERVER_NAME,
                    "title": "GP8 Hand MCP",
                    "version": SERVER_VERSION,
                },
                "instructions": _PROTOCOL_INSTRUCTIONS,
            }
            return {"jsonrpc": "2.0", "id": mid, "result": result}
        if method.startswith("notifications/"):
            if has_id:
                return {"jsonrpc": "2.0", "id": mid, "result": {}}
            return None
        if method == "ping":
            return {"jsonrpc": "2.0", "id": mid, "result": {}}
        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": mid, "result": {"tools": _PROTOCOL_TOOLS}}
        if method == "tools/call":
            params = msg.get("params")
            if not isinstance(params, dict):
                raise RpcError(-32602, "Invalid params: params must be an object")
            name = params.get("name")
            if not isinstance(name, str) or not name:
                raise RpcError(-32602, "Invalid params: tool name is required")
            result = _PROTOCOL_TOOL_CALL(name, params.get("arguments"))
            return {"jsonrpc": "2.0", "id": mid, "result": result}
        if not has_id:
            return None
        raise RpcError(-32601, "Method not found: %s" % method)
    except RpcError as e:
        if not has_id:
            return None
        err = {"code": e.code, "message": e.message}
        if e.data is not None:
            err["data"] = e.data
        return {"jsonrpc": "2.0", "id": mid, "error": err}
    except Exception as e:  # noqa: BLE001 - never crash the server on a bad request
        traceback.print_exc()
        if not has_id:
            return None
        return {"jsonrpc": "2.0", "id": mid,
                "error": {"code": -32603, "message": "Internal error: %s" % e}}



# ------------------------------------------------------------- HTTP server

SERVER_HOST = "127.0.0.1"
SERVER_PORT = DEFAULT_PORT
PIPE_TIMEOUT = DEFAULT_PIPE_TIMEOUT


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "gp8-hand-mcp/" + SERVER_VERSION
    sys_version = ""

    def log_message(self, fmt, *args):  # silence default stderr access log; we log JSONL
        return

    def _send_bytes(self, status: int, body: bytes, content_type: str | None) -> None:
        self.send_response(status)
        if content_type:
            self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)
        self.close_connection = True

    def _send_json(self, status: int, obj, extra_headers: dict | None = None) -> bytes:
        body = json.dumps(obj, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.send_header("Connection", "close")
        self.end_headers()
        if body:
            self.wfile.write(body)
        self.close_connection = True
        return body

    def _common_log_fields(self) -> dict:
        interesting = {}
        for k in ("accept", "user-agent", "mcp-protocol-version", "mcp-session-id",
                  "content-type", "content-length"):
            v = self.headers.get(k)
            if v is not None:
                interesting[k] = v
        return interesting

    def do_GET(self):
        started = time.monotonic()
        if self.path.split("?", 1)[0] != "/mcp":
            body = self._send_json(404, {"error": "not_found", "path": self.path})
            status = 404
        else:
            body = self._send_json(405, {"error": "method_not_allowed",
                                         "message": "This MCP server is stateless POST-only; GET SSE is not offered."},
                                   {"Allow": "POST"})
            status = 405
        log_record({
            "kind": "http", "client": "%s:%s" % self.client_address,
            "http_method": "GET", "path": self.path,
            "headers": self._common_log_fields(), "status": status,
            "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            "resp_head": body[:300].decode("utf-8", "replace"),
        })

    def do_DELETE(self):
        self._reject_method()

    def do_PUT(self):
        self._reject_method()

    def do_OPTIONS(self):
        self._send_bytes(204, b"", None)

    def _reject_method(self):
        body = self._send_json(405, {"error": "method_not_allowed", "message": "Use POST /mcp."},
                               {"Allow": "POST"})
        log_record({
            "kind": "http", "client": "%s:%s" % self.client_address,
            "http_method": self.command, "path": self.path,
            "headers": self._common_log_fields(), "status": 405,
            "resp_bytes": len(body), "elapsed_ms": 0.0,
        })

    def do_POST(self):
        started = time.monotonic()
        if self.path.split("?", 1)[0] != "/mcp":
            body = self._send_json(404, {"error": "not_found", "path": self.path})
            log_record({
                "kind": "http", "client": "%s:%s" % self.client_address,
                "http_method": "POST", "path": self.path,
                "headers": self._common_log_fields(), "status": 404,
                "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            })
            return
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            length = -1
        if length <= 0:
            body = self._send_json(400, {"jsonrpc": "2.0", "id": None,
                                         "error": {"code": -32700, "message": "Parse error: empty request body"}})
            log_record({
                "kind": "http", "client": "%s:%s" % self.client_address,
                "http_method": "POST", "path": self.path,
                "headers": self._common_log_fields(), "status": 400,
                "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            })
            return
        if length > 32 * 1024 * 1024:
            body = self._send_json(413, {"error": "payload_too_large"})
            log_record({
                "kind": "http", "client": "%s:%s" % self.client_address,
                "http_method": "POST", "path": self.path,
                "headers": self._common_log_fields(), "status": 413,
                "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            })
            return
        raw = self.rfile.read(length)
        try:
            parsed = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, ValueError) as e:
            body = self._send_json(400, {"jsonrpc": "2.0", "id": None,
                                         "error": {"code": -32700, "message": "Parse error: %s" % e}})
            log_record({
                "kind": "http", "client": "%s:%s" % self.client_address,
                "http_method": "POST", "path": self.path,
                "headers": self._common_log_fields(), "status": 400,
                "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            })
            return

        batch = isinstance(parsed, list)
        messages = parsed if batch else [parsed]
        if batch and not messages:
            body = self._send_json(400, {"jsonrpc": "2.0", "id": None,
                                         "error": {"code": -32600, "message": "Invalid Request: empty batch"}})
            log_record({
                "kind": "http", "client": "%s:%s" % self.client_address,
                "http_method": "POST", "path": self.path,
                "headers": self._common_log_fields(), "status": 400,
                "resp_bytes": len(body), "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
            })
            return

        responses = []
        rpc_meta = []
        for m in messages:
            try:
                rpc_meta.append(_tool_meta(m) if isinstance(m, dict) else {"method": None})
            except Exception:
                rpc_meta.append({"method": None})
            resp = handle_rpc(m)
            if resp is not None:
                responses.append(resp)

        if not responses:
            # Notification only (e.g. notifications/initialized): 202 Accepted, empty body.
            self._send_bytes(202, b"", None)
            status = 202
            resp_len = 0
            resp_head = ""
        elif batch:
            out = json.dumps(responses, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(out)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(out)
            self.close_connection = True
            status = 200
            resp_len = len(out)
            resp_head = out[:500].decode("utf-8", "replace")
        else:
            status = 200
            body = self._send_json(200, responses[0])
            resp_len = len(body)
            resp_head = body[:500].decode("utf-8", "replace")

        log_record({
            "kind": "http",
            "client": "%s:%s" % self.client_address,
            "http_method": "POST",
            "path": self.path,
            "headers": self._common_log_fields(),
            "rpc": rpc_meta,
            "status": status,
            "resp_bytes": resp_len,
            "resp_head": resp_head,
            "elapsed_ms": round((time.monotonic() - started) * 1000.0, 1),
        })


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def main(argv=None) -> int:
    global SERVER_HOST, SERVER_PORT, PIPE_TIMEOUT
    env_compact = os.environ.get("GP8_MCP_COMPACT_SCHEMA", "").strip().lower() in ("1", "true", "yes", "on")
    env_toolset = os.environ.get("GP8_MCP_TOOLSET", "full").strip().lower() or "full"
    if env_toolset not in ("full", "core"):
        env_toolset = "full"
    ap = argparse.ArgumentParser(description="Streamable HTTP MCP facade for the GP8 M2.5 handler named pipe.")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--log", default=None, help="JSONL log path (default: mcp-server-log.jsonl next to this script)")
    ap.add_argument("--pipe-timeout", type=float, default=DEFAULT_PIPE_TIMEOUT)
    ap.add_argument("--compact-schema", action="store_true", default=env_compact,
                    help="Advertise token-lean tool schemas on tools/list (env: GP8_MCP_COMPACT_SCHEMA=1)")
    ap.add_argument("--toolset", choices=("full", "core"), default=env_toolset,
                    help="Advertised tools/list profile: 'full' (38 tools, default) or 'core' (20 core tools; "
                         "all 38 remain callable on tools/call) (env: GP8_MCP_TOOLSET)")
    args = ap.parse_args(argv)
    SERVER_HOST = args.host
    SERVER_PORT = args.port
    PIPE_TIMEOUT = args.pipe_timeout
    if args.log:
        set_log_path(args.log)
    if _PROTOCOL_TOOL_SELECTOR is not None:
        _PROTOCOL_TOOL_SELECTOR(toolset=args.toolset, compact_schema=args.compact_schema)
    tools_bytes = len(json.dumps(_PROTOCOL_TOOLS or [], ensure_ascii=False, separators=(",", ":")).encode("utf-8"))
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    httpd = Server((SERVER_HOST, SERVER_PORT), Handler)
    print("%s %s listening on http://%s:%d/mcp (pid=%d, toolset=%s, compact_schema=%s, tools=%d, schema_bytes=%d, log=%s)"
          % (SERVER_NAME, SERVER_VERSION, SERVER_HOST, SERVER_PORT, os.getpid(),
             _ACTIVE_TOOLSET, _ACTIVE_COMPACT_SCHEMA, len(_PROTOCOL_TOOLS or []), tools_bytes, _log_path), flush=True)
    log_record({"kind": "server", "event": "start", "pid": os.getpid(),
                "host": SERVER_HOST, "port": SERVER_PORT, "version": SERVER_VERSION,
                "toolset": _ACTIVE_TOOLSET, "compact_schema": _ACTIVE_COMPACT_SCHEMA,
                "advertised_tools": len(_PROTOCOL_TOOLS or []), "schema_bytes": tools_bytes,
                "log_path": _log_path})
    try:
        httpd.serve_forever(poll_interval=0.2)
    except KeyboardInterrupt:
        pass
    finally:
        log_record({"kind": "server", "event": "stop", "pid": os.getpid()})
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
