#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_lifecycle.py - GP8 process/session lifecycle and Step 1 safety guards.

Owns start-m25.ps1 / stop-m25.ps1 / inject.ps1 orchestration, managed-session state
(p0b-session.json), gp8_attach / gp8_open / gp8_reopen flows, strict boolean validation
and the reopen fail-closed checks. No GP8 is launched unless a tool is actually called.
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import threading
import time
from dataclasses import dataclass

import gp8_transport as _T
from gp8_transport import RpcError, PipeFailure, live_call


# A pipe call is serialized by the transport. A snapshot/open/poll/session update
# must also be atomic with respect to another lifecycle request on this server.
_lifecycle_lock = threading.RLock()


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
    # Readers must see either the previous session or the complete replacement.
    tmp = tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", delete=False,
                                      dir=os.path.dirname(_P0B_SESSION), prefix="p0b-", suffix=".tmp")
    try:
        with tmp as fh:
            json.dump(obj, fh, ensure_ascii=False, indent=1)
        os.replace(tmp.name, _P0B_SESSION)
    finally:
        if os.path.exists(tmp.name):
            os.unlink(tmp.name)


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
                "savePath": save_path, "exe": st.get("exe")}, "ok", None
    except Exception as e:
        return None, "post_launch_pipe_failed", repr(e)


def _resolve_gp_exe(session):
    candidates = [os.environ.get("GP8_EXE"), session.get("exe"), session.get("gpExe"),
                  session.get("gp8Exe"), session.get("exePath")]
    for base in (os.environ.get("ProgramW6432"), os.environ.get("ProgramFiles"),
                 r"C:\Program Files", r"D:\Program Files"):
        if base:
            for vendor in ("Arobas Music", ""):
                candidates.append(os.path.join(base, vendor, "Guitar Pro 8", "GuitarPro.exe"))
    return next((os.path.abspath(p) for p in candidates if isinstance(p, str) and os.path.isfile(p)), None)


def _sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


_UNSUPPORTED_COMMANDS = ("unknown_cmd", "unknown_command", "unsupported_command", "unsupported")


def _list_documents(pid, timeout):
    """None means an older DLL explicitly rejected the command. All other errors matter."""
    try:
        reply = _live_call_pipe(pid, "list_documents", timeout)
    except PipeFailure as exc:
        if exc.code in _UNSUPPORTED_COMMANDS:
            return None
        raise
    if isinstance(reply, dict) and reply.get("ok") is False and reply.get("error") in _UNSUPPORTED_COMMANDS:
        return None
    return _parse_document_list(reply)


def _parse_document_list(reply):
    """Validate embedded and standalone tab snapshots identically."""
    if not isinstance(reply, dict):
        raise PipeFailure("invalid_document_list", "Expected a list_documents response")
    if reply.get("ok") is not True:
        raise PipeFailure("list_documents_failed", str(reply.get("error")))
    docs = reply.get("documents")
    if (not isinstance(docs, list) or reply.get("count", len(docs)) != len(docs)
            or any(not isinstance(d, dict) or not isinstance(d.get("documentId"), str)
                   or not d["documentId"] for d in docs)):
        raise PipeFailure("invalid_document_list", "Incomplete list_documents response")
    return docs


def _current_document(pid, timeout):
    state = _live_call_pipe(pid, "doc_state", timeout)
    if not isinstance(state, dict) or state.get("ok") is not True or not state.get("documentId"):
        raise PipeFailure("doc_state_unavailable", str(state))
    return state


def _matches_copy(doc, working_copy):
    # Never register a tab that reports the original file as its save target.
    paths = [doc[key] for key in ("openedFilePath", "saveFilePath") if doc.get(key)]
    return bool(paths) and all(isinstance(p, str) and os.path.normcase(os.path.realpath(p)) ==
                               os.path.normcase(working_copy) for p in paths)


def _wait_for_tab(pid, existing, working_copy, legacy, *, require_revision=False):
    deadline = time.monotonic() + 20.0
    for attempt in range(80):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        try:
            timeout = min(remaining, _T.PIPE_TIMEOUT)
            docs = [_current_document(pid, timeout)] if legacy else _list_documents(pid, timeout)
            for doc in docs or []:
                if doc["documentId"] in existing or not _matches_copy(doc, working_copy):
                    continue
                # list_documents normally omits revision. Never use another tab's revision.
                remaining = deadline - time.monotonic()
                if (not legacy and doc.get("isCurrent", require_revision)
                        and not doc.get("revision") and remaining > 0):
                    try:
                        state = _current_document(pid, min(remaining, _T.PIPE_TIMEOUT))
                    except (OSError, PipeFailure):
                        state = None
                    if state and state["documentId"] == doc["documentId"]:
                        if ((state.get("openedFilePath") or state.get("saveFilePath"))
                                and not _matches_copy(state, working_copy)):
                            continue
                        doc = {**doc, "revision": state.get("revision"), "dllVersion": state.get("dllVersion")}
                if require_revision and not doc.get("revision"):
                    continue
                return doc
        except (OSError, PipeFailure):
            # GP8 may be busy loading the score. Never repeat the --open request.
            pass
        delay = 0.05 if attempt < 10 else 0.10 if attempt < 25 else 0.25
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(delay, remaining))
    return None


def _launch_open_forwarder(exe, working_copy):
    """Forward a .gp open request to a running GP8 instance via Windows shell open."""
    if os.name == "nt" and hasattr(os, "startfile"):
        os.startfile(working_copy)
        return 0
    proc = subprocess.Popen([exe, "--open", working_copy], cwd=os.path.dirname(exe))
    return proc.poll()


def _live_open_in_existing_window(pid, exe, working_copy, existing, legacy, *, require_revision=False):
    # QtSingleApplication forwards to the running instance. Only that PID's
    # pipe can confirm success; ShellExecuteW matches Explorer's open path.
    try:
        launch_rc = _launch_open_forwarder(exe, working_copy)
    except OSError as exc:
        return None, {"error": "new_tab_launch_failed", "detail": str(exc), "workingCopyPath": working_copy}
    doc = _wait_for_tab(pid, existing, working_copy, legacy, require_revision=require_revision)
    if not doc:
        return None, {"error": "new_tab_timeout", "workingCopyPath": working_copy, "forwarderExitCode": launch_rc,
                      "note": "Open was sent once. Check the running tabs before retrying."}
    return doc, None


def _save_managed_tab(entry, tabs=()):
    # Keep the process launch tag at the top level: stop-m25 resolves it to a PID.
    session = dict(entry)
    session["managedTabs"] = [*tabs, dict(entry)]
    try:
        _live_save_session(session)
    except OSError as exc:
        return {"ok": False, "error": "session_write_failed", "detail": str(exc),
                "opened": True, **entry}
    return None


def _open_tab(pid, path):
    error = {"ok": False, "tool": "gp8_open", "pid": pid, "path": path}
    session = _live_load_session() or {}
    exe = _resolve_gp_exe(session)
    if not exe:
        return {**error, "error": "gp8_exe_not_found", "note": "Set GP8_EXE to GuitarPro.exe"}
    try:
        docs = _list_documents(pid, _T.PIPE_TIMEOUT)
        legacy = docs is None
        if legacy:
            docs = [_current_document(pid, _T.PIPE_TIMEOUT)]
        existing = {doc["documentId"] for doc in docs}
    except (OSError, PipeFailure) as exc:
        return {**error, "error": "document_snapshot_failed", "detail": str(exc)}

    try:
        try:
            st_before = os.stat(path)
        except OSError:
            st_before = None
        digest = _sha256(path)
        directory = tempfile.mkdtemp(prefix="gp8-m25-", dir=os.environ.get("TEMP"))
        working_copy = os.path.realpath(os.path.join(directory, "00-" + os.path.basename(path)))
        shutil.copyfile(path, working_copy)
        if _sha256(working_copy) != digest:
            return {**error, "error": "working_copy_hash_mismatch", "workingCopyPath": working_copy}
        try:
            st_after = os.stat(path)
        except OSError:
            st_after = None
        unchanged = (st_before is not None and st_after is not None
                     and st_before.st_size == st_after.st_size
                     and st_before.st_mtime_ns == st_after.st_mtime_ns)
        if not unchanged and _sha256(path) != digest:
            return {**error, "error": "working_copy_hash_mismatch", "workingCopyPath": working_copy}
    except OSError as exc:
        return {**error, "error": "working_copy_failed", "detail": str(exc)}

    doc, failure = _live_open_in_existing_window(pid, exe, working_copy, existing, legacy)
    if failure:
        return {**error, **failure}

    # A tab we opened in someone else's process does not grant us permission
    # to close that process. Only carry forward the original managed launch tag.
    tabs = []
    if session.get("pid") == pid:
        tabs = session.get("managedTabs") or ([session] if session.get("documentId") else [])
        if not legacy:
            tabs = [tab for tab in tabs if tab.get("documentId") in existing]
    entry = {"pid": pid, "exe": exe, "tag": session.get("tag") if tabs else None,
             "documentId": doc["documentId"], "revision": doc.get("revision"),
             "dllVersion": doc.get("dllVersion") or (session.get("dllVersion") if tabs else None),
             "path": path, "sourcePath": path, "workingCopyPath": working_copy,
             "savePath": doc.get("saveFilePath") or working_copy, "sourceSha256": digest}
    failure = _save_managed_tab(entry, tabs)
    if failure:
        return {**failure, "tool": "gp8_open"}
    return {"ok": True, "tool": "gp8_open", "opened": True, "newTab": True, **entry}


def _reopen_snapshot(pid, doc_id, path, allow_discard, *, restarting=False, state=None):
    """Recheck the target by ID, independently of tab order or other tabs' dirty flags."""
    try:
        if state is not None and "tabs" in state:
            docs = _parse_document_list(state["tabs"])
        else:
            docs = _list_documents(pid, _T.PIPE_TIMEOUT)
    except (OSError, PipeFailure) as exc:
        return None, False, {"error": "list_documents_failed", "detail": str(exc)}
    if docs is None:
        return None, False, None
    if restarting and len(docs) > 1:
        return docs, False, {"error": "other_tabs_open", "documents": docs}
    matches = [d for d in docs if d["documentId"] == doc_id]
    if (len(matches) != 1 or matches[0].get("isCurrent") is False
            or any(d.get("isCurrent") and d["documentId"] != doc_id for d in docs)):
        return docs, False, {"error": "active_document_mismatch", "documents": docs}
    target = matches[0]
    if (target.get("openedFilePath") or target.get("saveFilePath")) and not _matches_copy(target, path):
        return docs, False, {"error": "active_document_mismatch", "documents": docs}
    if target.get("isDirtyOk", True) is not True or not isinstance(target.get("isDirty", False), bool):
        return docs, False, {"error": "dirty_state_unknown"}
    dirty = target.get("isDirty") is True
    if dirty and not allow_discard:
        return docs, dirty, {"error": "unsaved_changes"}
    return docs, dirty, None


def _close_managed_tab(pid, doc_id, discard):
    """Only an explicit unknown-command reply permits considering a process restart."""
    command = "close_document " + doc_id + (" discard" if discard else "")
    try:
        reply = _live_call_pipe(pid, command, _T.PIPE_TIMEOUT)
    except PipeFailure as exc:
        reply = exc.to_dict()
    except (OSError, RuntimeError) as exc:
        return {"ok": False, "error": "close_document_failed", "detail": str(exc)}
    if (isinstance(reply, dict) and reply.get("ok") is True and reply.get("closed") is True
            and reply.get("documentId", doc_id) == doc_id):
        return reply
    if isinstance(reply, dict) and reply.get("ok") is False and not reply.get("closed"):
        return {"ok": False, "error": reply.get("error") or "close_document_failed", "detail": reply}
    return {"ok": False, "error": "close_document_failed", "detail": reply}


def _after_tab_close(session, remaining):
    # Leave process ownership intact, even when the last managed tab is gone.
    # Never promote an unregistered user tab to the managed document.
    updated = {key: session[key] for key in ("pid", "exe", "dllVersion") if key in session}
    updated["tag"] = session.get("tag")
    if remaining:
        primary = next((t for t in remaining if t.get("documentId") == session.get("documentId")), remaining[-1])
        updated = {**primary, **updated}
    updated["managedTabs"] = remaining
    return updated


def _finish_reopen(entry, old_doc, path, source_path, discarded, *, same_window, tabs=()):
    if not entry.get("documentId") or entry["documentId"] == old_doc:
        return {"ok": False, "tool": "gp8_reopen", "error": "reopen_document_id_not_new",
                "old": old_doc, "new": entry.get("documentId")}
    entry["sourcePath"] = source_path
    failure = _save_managed_tab(entry, tabs)
    if failure:
        return {**failure, "tool": "gp8_reopen"}
    return {"ok": True, "tool": "gp8_reopen", "reopened": True, "sameWindow": same_window,
            "oldDocumentId": old_doc, "newDocumentId": entry["documentId"],
            "newRevision": entry.get("revision"), "new_revision": entry.get("revision"),
            "pid": entry["pid"], "path": path, "sourcePath": source_path,
            "workingCopyPath": entry.get("workingCopyPath"), "savePath": entry.get("savePath"),
            "discardedUnsaved": discarded}


def _attach_failure(pid, stage, exc):
    info = _live_inspect_process(pid)
    code = "attach_pipe_failed" if info["pipe_listening"] else "attach_pipe_missing"
    if info["likely_zombie"]:
        code = "gp8_zombie_process_detected"
    return {"ok": False, "tool": "gp8_attach", "pid": pid, "error": code,
            "stage": stage, "detail": repr(exc), "guitarpro_processes": [info]}


def _p0b_doc_flow(name, args):
    with _lifecycle_lock:
        return _doc_flow_locked(name, args)


def _doc_flow_locked(name, args):
    if name == "gp8_open":
        new_tab = _require_strict_bool("new_tab", args.get("new_tab", False))
    if name == "gp8_reopen":
        return _reopen(args)
    if name == "gp8_attach":
        activate = _require_strict_bool("activate", args.get("activate", False))
        req = args.get("document_id")
        if activate and (not isinstance(req, str) or not req or "\0" in req or any(c.isspace() for c in req)):
            raise RpcError(-32602, "Invalid params: activate requires a single non-empty document_id")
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
            return _attach_failure(pid, "ping", perr)
        vg, verr = _wait_pipe("version_gate")
        if vg is None:
            return _attach_failure(pid, "version_gate", verr)
        if vg.get("ok") is not True or vg.get("versionGateOk") is not True:
            return {"ok": False, "tool": name, "error": "version_gate_failed", "pid": pid, "versionGate": vg}
        if activate:
            try:
                # Do not retry a command that may already have switched the UI.
                result = _live_call_pipe(pid, "activate_document " + req, _T.PIPE_TIMEOUT)
            except (OSError, PipeFailure) as exc:
                return _attach_failure(pid, "activate_document", exc)
            if result.get("ok") is not True or result.get("isCurrent") is False:
                return {"ok": False, "tool": name, "error": "activate_document_failed",
                        "pid": pid, "activation": result}
        ds, derr = _wait_pipe("doc_state")
        if ds is None:
            return _attach_failure(pid, "doc_state", derr)
        if ds.get("ok") is not True or not ds.get("documentId"):
            return {"ok": False, "tool": name, "error": "doc_state_unavailable", "pid": pid, "detail": ds}
        if req and ds.get("documentId") != req:
            return {"ok": False, "tool": name, "error": "document_id_mismatch", "pid": pid,
                    "requestedDocumentId": req, "currentDocumentId": ds.get("documentId")}
        return {"ok": True, "tool": name, "pid": pid, "readOnly": not activate, "activated": activate,
                "ping": ping, "versionGate": vg,
                "documentState": {k: ds.get(k) for k in ("documentId", "isDirty", "openedFilePath", "saveFilePath",
                                                        "revision", "mixRevision", "undoCount", "maximumUndo")},
                "note": "Requested tab activated and verified" if activate else "Read-only attach"}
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
            processes = [_live_inspect_process(pid) for pid in pids]
            listening = [p for p in processes if p["pipe_listening"]]
            if not listening and any(p["likely_zombie"] for p in processes):
                return {"ok": False, "tool": name, "error": "gp8_zombie_process_detected",
                        "guitarpro_processes": processes, "guitarpro_pids": pids,
                        "note": "No listening pipe. Inspect the reported processes manually. No process was stopped."}
            if new_tab and len(listening) == 1:
                return _open_tab(listening[0]["pid"], path)
            return {"ok": False, "tool": name, "error": "gp8_already_running", "guitarpro_pids": pids,
                    "guitarpro_processes": processes,
                    "note": "Use gp8_attach or pass new_tab=true with a single listening instance"}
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
        failure = _save_managed_tab(launched)
        if failure:
            return {**failure, "tool": name}
        return {"ok": True, "tool": name, "opened": True, "path": path, **launched}
    return {"ok": False, "tool": name, "error": "unknown_doc_flow"}


@dataclass(frozen=True)
class _ReopenPlan:
    pid: int
    session: dict
    tabs: list
    tab: dict
    documents: list | None
    path: str
    source_path: str
    dirty: bool
    discard: bool


def _reopen(args):
    name = "gp8_reopen"
    same_window = _require_strict_bool("same_window", args.get("same_window", True))
    close_only = _require_strict_bool("close_only", args.get("close_only", False))
    discard = _require_strict_bool("discard_unsaved", args.get("discard_unsaved", False))
    if close_only and not same_window:
        return {"ok": False, "tool": name, "error": "invalid_parameter", "parameter": "close_only",
                "message": "close_only=true requires same_window=true"}
    if discard and not args.get("document_id"):
        return {"ok": False, "tool": name, "error": "discard_requires_document_id",
                "note": "discard_unsaved=true requires explicit document_id"}
    plan = _reopen_preflight(args, same_window=same_window, discard=discard)
    if not isinstance(plan, _ReopenPlan):
        return plan
    if same_window:
        return _reopen_same_window(plan, close_only=close_only)
    return _reopen_restart(plan)


def _reopen_document_state(pid):
    command = "doc_state - tabs"
    try:
        state = _live_call_pipe(pid, command, _T.PIPE_TIMEOUT)
    except PipeFailure as exc:
        if exc.code not in _UNSUPPORTED_COMMANDS:
            raise
    except KeyError as exc:
        # Legacy command-map adapters only know the unflagged spelling.
        if exc.args != (command,):
            raise
    else:
        unsupported = (isinstance(state, dict) and state.get("ok") is False
                       and state.get("error") in _UNSUPPORTED_COMMANDS)
        if not unsupported and not _T.flags_rejected(state, command):
            return state
    return _live_call_pipe(pid, "doc_state", _T.PIPE_TIMEOUT)


def _reopen_preflight(args, *, same_window, discard):
    name = "gp8_reopen"
    pids = _live_list_pids()
    sess = _live_load_session()
    if not sess or not sess.get("pid") or not (sess.get("documentId") or sess.get("managedTabs")):
        return {"ok": False, "tool": name, "error": "no_managed_instance",
                "note": "gp8_reopen only closes tabs opened by this MCP (gp8_open)"}
    old_pid = int(sess["pid"])
    if old_pid not in pids:
        return {"ok": False, "tool": name, "error": "managed_instance_not_running", "pid": old_pid}
    req = args.get("document_id")
    error = {"ok": False, "tool": name, "pid": old_pid}
    try:
        ds = _reopen_document_state(old_pid)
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
    if not isinstance(cur_doc, str) or not cur_doc or "\0" in cur_doc or any(c.isspace() for c in cur_doc):
        return {**error, "error": "doc_state_unavailable", "detail": "Invalid active documentId"}
    if req is not None and cur_doc != req:
        return {"ok": False, "tool": name, "error": "document_id_mismatch", "requestedDocumentId": req,
                "currentDocumentId": cur_doc}
    # Older session files have a single top-level document and no managedTabs.
    tabs = sess.get("managedTabs", [sess])
    tab = next((t for t in tabs if t.get("documentId") == cur_doc), None)
    if not tab:
        return {**error, "error": "active_document_mismatch", "mismatched": ["documentId"],
                "sessionDocumentId": sess.get("documentId"), "currentDocumentId": cur_doc}
    if sess.get("documentId") == cur_doc:
        # Some sessions store the primary tab's paths only at the top level.
        tab = {**sess, **tab}
        tab.pop("managedTabs", None)
    sess_path = tab.get("workingCopyPath") or tab.get("savePath") or tab.get("path")
    path = ds.get("openedFilePath") or ds.get("saveFilePath") or sess_path
    if not isinstance(path, str) or not path or not isinstance(sess_path, str) or not sess_path:
        return {**error, "error": "active_document_path_unavailable", "path": path}
    path = os.path.realpath(path)
    if os.path.normcase(path) != os.path.normcase(os.path.realpath(sess_path)) or (
            ds.get("saveFilePath") and not _matches_copy(ds, path)):
        return {**error, "error": "active_document_mismatch", "mismatched": ["path"],
                "sessionPath": sess_path, "currentPath": path, "currentDocumentId": cur_doc}
    if dirty and not discard:
        return {"ok": False, "tool": name, "error": "unsaved_changes", "pid": old_pid,
                "note": "save first (gp8_save) or pass discard_unsaved=true with explicit document_id"}
    if args.get("path"):
        reqpath = os.path.realpath(os.path.abspath(args["path"]))
        if os.path.normcase(reqpath) != os.path.normcase(path):
            return {"ok": False, "tool": name, "error": "reopen_path_mismatch", "requested": reqpath, "current": path}
    if not os.path.isfile(path):
        return {**error, "error": "active_document_path_unavailable", "path": path,
                "note": "The active document path is missing on disk; refusing to close"}
    source_path = tab.get("sourcePath") or tab.get("path") or path
    documents, latest_dirty, failure = _reopen_snapshot(
        old_pid, cur_doc, path, discard, restarting=not same_window, state=ds)
    if failure:
        return {**error, **failure}
    return _ReopenPlan(pid=old_pid, session=sess, tabs=tabs, tab=tab, documents=documents,
                       path=path, source_path=source_path, dirty=dirty or latest_dirty, discard=discard)


def _reopen_same_window(plan, *, close_only):
    pid, cur_doc, path = plan.pid, plan.tab["documentId"], plan.path
    error = {"ok": False, "tool": "gp8_reopen", "pid": pid}
    # Resolve the forwarder before closing. A close-only operation needs no executable.
    exe = None if close_only else _resolve_gp_exe(plan.session)
    if not close_only and not exe:
        return {**error, "error": "gp8_exe_not_found", "note": "Set GP8_EXE to GuitarPro.exe"}
    discarded = plan.dirty and plan.discard
    closed = _close_managed_tab(pid, cur_doc, discarded)
    if not closed["ok"]:
        if close_only or closed["error"] not in ("unknown_cmd", "unknown_command"):
            return {**error, **closed}
        return _reopen_restart(plan, recheck=True)

    remaining = [t for t in plan.tabs if t.get("documentId") != cur_doc]
    result = {"tool": "gp8_reopen", "pid": pid, "sameWindow": True, "closed": True,
              "closedDocumentId": cur_doc, "reopened": False,
              "remainingDocuments": closed.get("remainingDocuments"), "discardedUnsaved": discarded}
    # A failed or unconfirmed --open must never leave a stale active ID on disk.
    try:
        _live_save_session(_after_tab_close(plan.session, remaining))
    except OSError as exc:
        return {**result, "ok": False, "error": "session_write_failed", "detail": str(exc)}
    if close_only:
        return {**result, "ok": True}
    # The pre-close snapshot includes the old ID, even if it reappears transiently.
    existing = {d.get("documentId") for d in (plan.documents or plan.tabs)}
    doc, failure = _live_open_in_existing_window(
        pid, exe, path, existing, plan.documents is None, require_revision=True)
    if failure:
        return {**result, "ok": False, "path": path, **failure}
    entry = {**plan.tab, "pid": pid, "tag": plan.session.get("tag"), "exe": exe,
             "documentId": doc["documentId"], "revision": doc["revision"],
             "dllVersion": doc.get("dllVersion") or plan.tab.get("dllVersion"),
             "path": path, "workingCopyPath": path, "savePath": doc.get("saveFilePath") or path}
    return _finish_reopen(entry, cur_doc, path, plan.source_path, discarded, same_window=True, tabs=remaining)


def _reopen_restart(plan, *, recheck=False):
    name = "gp8_reopen"
    error = {"ok": False, "tool": name, "pid": plan.pid}
    cur_doc, path, tag = plan.tab["documentId"], plan.path, plan.session.get("tag")
    documents, dirty = plan.documents, plan.dirty
    if recheck and documents is not None:
        # Old DLL rejected close_document. Never use stale evidence to stop a process.
        if len(documents) > 1:
            return {**error, "error": "other_tabs_open", "documents": documents}
        documents, latest_dirty, failure = _reopen_snapshot(plan.pid, cur_doc, path, plan.discard, restarting=True)
        if failure:
            return {**error, **failure}
        dirty = dirty or latest_dirty
    if documents is None and len(plan.tabs) > 1:
        return {**error, "error": "other_tabs_open", "documents": plan.tabs}
    if not tag:
        return {"ok": False, "tool": name, "error": "no_managed_instance",
                "note": "Only a tab was opened by this MCP. The running process is unmanaged."}
    if documents is None:
        return {**error, "error": "list_documents_failed",
                "note": "Cannot prove this is the only open tab. Refusing to stop GP8."}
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
    return _finish_reopen(launched, cur_doc, path, plan.source_path, dirty and plan.discard, same_window=False)


# ---- live-lookup wrappers (entry module monkeypatch compatibility) ----
def _live_run_ps(script_name, extra_args, timeout=180):
    return live_call("_p0b_run_ps", _p0b_run_ps, script_name, extra_args, timeout)


def _live_list_pids():
    return live_call("list_guitarpro_pids", _T.list_guitarpro_pids)


def _live_inspect_process(pid):
    return live_call("inspect_guitarpro_process", _T.inspect_guitarpro_process, pid)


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
