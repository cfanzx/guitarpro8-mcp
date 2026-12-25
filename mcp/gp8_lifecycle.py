#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_lifecycle.py - GP8 process/session lifecycle and Step 1 safety guards.

Owns start-m25.ps1 / stop-m25.ps1 / inject.ps1 orchestration, managed-session state
(p0b-session.json), gp8_attach / gp8_open / gp8_reopen flows, strict boolean validation
and the reopen fail-closed checks. No GP8 is launched unless a tool is actually called.
"""
from __future__ import annotations

import json
import os
import subprocess
import time

import gp8_transport as _T
from gp8_transport import RpcError, PipeFailure, live_call



def _require_strict_bool(name, value):
    """Accept only a real Python bool; reject truthy strings/ints for safety switches."""
    if not isinstance(value, bool):
        raise RpcError(-32602, "Invalid params: %s must be a boolean" % name)
    return value


_P0B_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_P0B_SESSION = os.path.join(os.path.dirname(os.path.abspath(__file__)), "p0b-session.json")


def _p0b_load_session():
    try:
        with open(_P0B_SESSION, "r", encoding="utf-8") as fh:
            return json.load(fh)
    except Exception:
        return None


def _p0b_save_session(obj):
    try:
        with open(_P0B_SESSION, "w", encoding="utf-8") as fh:
            json.dump(obj, fh, ensure_ascii=False, indent=1)
    except Exception:
        pass


def _p0b_run_ps(script_name, extra_args, timeout=180):
    script = os.path.join(_P0B_ROOT, script_name)
    if not os.path.isfile(script):
        return False, "missing_script", script
    cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script] + extra_args
    try:
        cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False, "timeout", "script timed out: " + script_name
    if cp.returncode != 0:
        return False, "script_failed", (cp.stderr or cp.stdout or "")[-1500:]
    return True, "ok", (cp.stdout or "")[-500:]


def _p0b_launch(path, tag):
    dll = os.environ.get("GP8_HAND_DLL", "Gp8HandM25.dll")
    ok, code, detail = _live_run_ps("start-m25.ps1", ["-Sample", path, "-Tag", tag, "-DllName", dll], timeout=180)
    if not ok:
        return None, code, detail
    state_path = os.path.join(_P0B_ROOT, "logs", "gp8-run-%s.json" % tag)
    try:
        with open(state_path, "r", encoding="utf-8-sig") as fh:
            st = json.load(fh)
        pid = int(st.get("pid"))
    except Exception as e:
        return None, "start_state_unreadable", repr(e)
    working_copy = st.get("sample_copy") or ""
    last = None
    ping = None
    for _ in range(20):
        try:
            if _live_listening(pid):
                ping = _live_call_pipe(pid, "ping", _T.PIPE_TIMEOUT)
                if ping.get("ok") is True:
                    break
        except Exception as e:
            last = e
        ping = None
        time.sleep(0.25)
    if not ping or ping.get("ok") is not True:
        return None, "pipe_not_ready", repr(last) if last else ping
    try:
        s = _live_call_pipe(pid, "score_summary", _T.PIPE_TIMEOUT)
        if not working_copy:
            working_copy = s.get("path") or path
        save_path = s.get("path") or working_copy
        return {"pid": pid, "documentId": s.get("documentId"), "revision": s.get("revision"),
                "dllVersion": s.get("dllVersion"), "path": path, "tag": tag,
                "sourcePath": path, "workingCopyPath": working_copy,
                "savePath": save_path}, "ok", None
    except Exception as e:
        return None, "post_launch_pipe_failed", repr(e)


def _p0b_doc_flow(name, args):
    pids = _live_list_pids()
    if name == "gp8_attach":
        pid = args.get("pid")
        if not pids:
            if args.get("allow_launch") and args.get("path"):
                return _live_doc_flow("gp8_open", {"path": args["path"]})
            return {"ok": False, "tool": name, "error": "gp8_not_running", "guitarpro_pids": []}
        if pid is None:
            if len(pids) > 1:
                return {"ok": False, "tool": name, "error": "multiple_gp8_processes", "guitarpro_pids": pids}
            pid = pids[0]
        if int(pid) not in pids:
            return {"ok": False, "tool": name, "error": "gp8_pid_not_found", "pid": int(pid), "guitarpro_pids": pids}
        pid = int(pid)
        def _wait_pipe(cmd):
            last = None
            for _ in range(24):
                try:
                    if _live_listening(pid):
                        return _live_call_pipe(pid, cmd, _T.PIPE_TIMEOUT), None
                except Exception as e:
                    last = e
                time.sleep(0.25)
            return None, last
        ping, perr = _wait_pipe("ping")
        if ping is None:
            return {"ok": False, "tool": name, "error": "attach_pipe_missing" if not _live_listening(pid) else "attach_pipe_failed",
                    "pid": pid, "detail": repr(perr)}
        vg, verr = _wait_pipe("version_gate")
        if vg is None:
            return {"ok": False, "tool": name, "error": "attach_pipe_failed", "pid": pid, "stage": "version_gate", "detail": repr(verr)}
        ds, derr = _wait_pipe("doc_state")
        if ds is None:
            return {"ok": False, "tool": name, "error": "attach_pipe_failed", "pid": pid, "stage": "doc_state", "detail": repr(derr)}
        if vg.get("ok") is not True or vg.get("versionGateOk") is not True:
            return {"ok": False, "tool": name, "error": "version_gate_failed", "pid": pid, "versionGate": vg}
        req = args.get("document_id")
        if req and ds.get("documentId") != req:
            return {"ok": False, "tool": name, "error": "document_id_mismatch", "pid": pid,
                    "requestedDocumentId": req, "currentDocumentId": ds.get("documentId")}
        return {"ok": True, "tool": name, "pid": pid, "readOnly": True, "ping": ping, "versionGate": vg,
                "documentState": {k: ds.get(k) for k in ("documentId", "isDirty", "openedFilePath", "saveFilePath", "revision")},
                "note": "gp8_attach is read-only; no document is modified, no file is opened, no process is killed"}
    if name == "gp8_open":
        path = args.get("path")
        if not isinstance(path, str) or not path:
            return {"ok": False, "tool": name, "error": "invalid_path", "detail": "path is required"}
        path = os.path.realpath(os.path.abspath(path))
        if not os.path.isfile(path):
            return {"ok": False, "tool": name, "error": "path_not_found", "path": path}
        if not path.lower().endswith(".gp"):
            return {"ok": False, "tool": name, "error": "path_not_gp", "path": path}
        if pids:
            return {"ok": False, "tool": name, "error": "gp8_already_running", "guitarpro_pids": pids,
                    "note": "refusing to double-launch or kill an existing GP8; close cleanly or use gp8_attach"}
        tag = "p0b-" + time.strftime("%Y%m%d-%H%M%S") + "-" + str(os.getpid())
        launched, code, detail = _live_launch(path, tag)
        if not launched:
            if code != "script_failed":
                _live_run_ps("stop-m25.ps1", ["-Tag", tag], timeout=60)
            return {"ok": False, "tool": name, "error": code, "detail": detail, "path": path}
        launched = dict(launched)
        launched.setdefault("sourcePath", path)
        launched.setdefault("workingCopyPath", launched.get("savePath") or path)
        launched.setdefault("savePath", launched.get("workingCopyPath") or path)
        _live_save_session(launched)
        return {"ok": True, "tool": name, "opened": True, "path": path, **launched}
    if name == "gp8_reopen":
        sess = _live_load_session()
        if not sess or not sess.get("pid"):
            return {"ok": False, "tool": name, "error": "no_managed_instance", "note": "gp8_reopen only closes an instance opened by this MCP (gp8_open)"}
        old_pid = int(sess["pid"])
        if old_pid not in pids:
            return {"ok": False, "tool": name, "error": "managed_instance_not_running", "pid": old_pid}
        req = args.get("document_id")
        if "discard_unsaved" in args and not isinstance(args.get("discard_unsaved"), bool):
            return {"ok": False, "tool": name, "error": "invalid_parameter",
                    "parameter": "discard_unsaved", "message": "discard_unsaved must be a boolean"}
        discard = args.get("discard_unsaved") is True
        try:
            ds = _live_call_pipe(old_pid, "doc_state", _T.PIPE_TIMEOUT)
        except Exception as e:
            return {"ok": False, "tool": name, "error": "doc_state_unavailable", "pid": old_pid, "detail": repr(e)}
        if not isinstance(ds, dict) or ds.get("ok") is not True:
            return {"ok": False, "tool": name, "error": "doc_state_unavailable", "pid": old_pid,
                    "detail": (ds.get("error") if isinstance(ds, dict) else repr(ds))}
        if ds.get("isDirtyOk") is not True or not isinstance(ds.get("isDirty"), bool):
            return {"ok": False, "tool": name, "error": "dirty_state_unknown", "pid": old_pid,
                    "isDirtyOk": ds.get("isDirtyOk"), "isDirty": ds.get("isDirty"),
                    "note": "cannot confirm unsaved state; refusing to close the managed instance"}
        dirty = ds["isDirty"]
        cur_doc = ds.get("documentId")
        if req and cur_doc != req:
            return {"ok": False, "tool": name, "error": "document_id_mismatch", "requestedDocumentId": req,
                    "currentDocumentId": cur_doc}
        cur_path = ds.get("openedFilePath") or sess.get("workingCopyPath") or sess.get("savePath") or sess.get("path") or ""
        # Registered working-copy path of the managed instance (NOT the original sourcePath).
        # Legacy session files (pre-slimming) only have path; fall back to it fail-closed.
        sess_path = sess.get("workingCopyPath") or sess.get("savePath") or sess.get("path") or ""
        mismatched = []
        if sess.get("documentId") and cur_doc != sess.get("documentId"):
            mismatched.append("documentId")
        if sess_path:
            if not cur_path:
                mismatched.append("path")
            else:
                try:
                    if os.path.normcase(os.path.realpath(cur_path)) != os.path.normcase(os.path.realpath(sess_path)):
                        mismatched.append("path")
                except Exception:
                    mismatched.append("path")
        if mismatched and not (req and req == cur_doc):
            return {"ok": False, "tool": name, "error": "active_document_mismatch", "pid": old_pid,
                    "mismatched": sorted(set(mismatched)), "sessionDocumentId": sess.get("documentId"),
                    "currentDocumentId": cur_doc, "sessionPath": sess_path, "currentPath": cur_path,
                    "note": "active document does not match the managed session; refusing to close (pass the current document_id explicitly only after verifying it)"}
        if dirty and not discard:
            return {"ok": False, "tool": name, "error": "unsaved_changes", "pid": old_pid,
                    "note": "save first (gp8_save) or pass discard_unsaved=true with explicit document_id"}
        if dirty and discard and not req:
            return {"ok": False, "tool": name, "error": "discard_requires_document_id",
                    "note": "discard_unsaved=true requires explicit document_id"}
        path = cur_path or sess.get("path")
        if args.get("path"):
            if not path:
                return {"ok": False, "tool": name, "error": "reopen_path_mismatch", "requested": args["path"], "current": None}
            reqpath = os.path.realpath(os.path.abspath(args["path"]))
            if os.path.normcase(reqpath) != os.path.normcase(os.path.realpath(path)):
                return {"ok": False, "tool": name, "error": "reopen_path_mismatch", "requested": reqpath, "current": path}
        if not path or not os.path.isfile(path):
            return {"ok": False, "tool": name, "error": "active_document_path_unavailable", "path": path,
                    "note": "cannot reopen: the active document path is missing on disk; refusing to close"}
        old_doc = cur_doc
        source_path = sess.get("sourcePath") or sess.get("path") or path
        tag = sess.get("tag")
        ok, code, detail = _live_run_ps("stop-m25.ps1", ["-Tag", str(tag)], timeout=90)
        if not ok:
            return {"ok": False, "tool": name, "error": "clean_close_failed", "detail": detail}
        for _ in range(40):
            if not _live_list_pids():
                break
            time.sleep(0.5)
        if _live_list_pids():
            return {"ok": False, "tool": name, "error": "gp8_still_running_after_close", "pids": _live_list_pids()}
        newtag = "p0b-" + time.strftime("%Y%m%d-%H%M%S") + "-" + str(os.getpid())
        launched, code2, detail2 = _live_launch(path, newtag)
        if not launched:
            return {"ok": False, "tool": name, "error": code2, "detail": detail2}
        if launched.get("documentId") == old_doc:
            return {"ok": False, "tool": name, "error": "reopen_document_id_not_new", "old": old_doc,
                    "new": launched.get("documentId")}
        launched["sourcePath"] = source_path
        _live_save_session(launched)
        return {"ok": True, "tool": name, "reopened": True, "oldDocumentId": old_doc,
                "newDocumentId": launched.get("documentId"), "newRevision": launched.get("revision"),
                "new_revision": launched.get("revision"),
                "pid": launched.get("pid"), "path": path,
                "sourcePath": source_path, "workingCopyPath": launched.get("workingCopyPath"),
                "savePath": launched.get("savePath"), "discardedUnsaved": bool(dirty and discard)}
    return {"ok": False, "tool": name, "error": "unknown_doc_flow"}


# ---- live-lookup wrappers (entry module monkeypatch compatibility) ----
def _live_run_ps(script_name, extra_args, timeout=180):
    return live_call("_p0b_run_ps", _p0b_run_ps, script_name, extra_args, timeout)


def _live_list_pids():
    return live_call("list_guitarpro_pids", _T.list_guitarpro_pids)


def _live_listening(pid):
    return live_call("pipe_listening", _T.pipe_listening, pid)


def _live_call_pipe(pid, command, timeout):
    return live_call("pipe_call", _T.pipe_call, pid, command, timeout)


def _live_load_session():
    return live_call("_p0b_load_session", _p0b_load_session)


def _live_save_session(obj):
    return live_call("_p0b_save_session", _p0b_save_session, obj)


def _live_launch(path, tag):
    return live_call("_p0b_launch", _p0b_launch, path, tag)


def _live_doc_flow(name, args):
    return live_call("_p0b_doc_flow", _p0b_doc_flow, name, args)
