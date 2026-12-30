#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_handlers_mix_ui.py - mix console, RSE effects, A-class UI switches and diagnostics.

Owns the Step 1 fail-closed _automation_guard (doc_state/path/GPIF unknown => refuse),
mix/channelstrip/effect handlers, UI visibility/playback/zoom/transport handlers and
diagnostic tools (status/ping/list_windows/dump_tree/dump_actions).
"""
from __future__ import annotations

import inspect
import os

import gp8_transport as _T
from gp8_transport import (RpcError, PipeFailure, live_call, _tool_content,
                           pipe_failure_result, post_process_pipe_payload, _resolve_pid)
from gp8_tool_schemas import _ALLOWED_ARGS, _STYLESHEET_FIELDS, _WRITE_TOOLS
from gp8_handlers_score import _no_whitespace, _validate_arguments



def _automation_guard(pid: int, doc: str, track=-1, master=False):
    """Classify DSPParam automation state in the opened GPIF copy as present/absent/unknown.

    Used as a fail-closed static-write guard for master I01 and ChannelStrip 11/12.
    Returns {"status": "present"|"absent"|"unknown", "types": [...], "reason": str}.
    doc_state failure, invalid/missing opened path, unreadable GPIF, missing MasterTrack or
    an out-of-range track index all yield status="unknown" (callers MUST refuse the write).
    """
    def _unknown(reason):
        return {"status": "unknown", "types": [], "reason": reason}

    try:
        command = "doc_state %s" % doc
        ds = _T.pipe_call_compat(pid, command + " lite", _T.PIPE_TIMEOUT, command)
    except Exception as e:
        return _unknown("doc_state_failed: %r" % (e,))
    if not isinstance(ds, dict) or ds.get("ok") is not True:
        return _unknown("doc_state_unavailable")
    path = ds.get("openedFilePath") or ds.get("path") or ""
    if not isinstance(path, str) or not path:
        return _unknown("opened_path_missing")
    if not os.path.isfile(path):
        return _unknown("opened_file_not_found")
    try:
        import zipfile
        import xml.etree.ElementTree as ET
        with zipfile.ZipFile(path) as z:
            root = ET.fromstring(z.read("Content/score.gpif"))
    except Exception as e:
        return _unknown("gpif_read_failed: %r" % (e,))
    try:
        types = []
        if master:
            mt = root.find("MasterTrack")
            if mt is None:
                return _unknown("master_track_missing")
            types = [(a.findtext("Type") or "").strip() for a in mt.findall(".//Automation")]
            wanted = {"DSPParam_00", "DSPParam_01"}
        else:
            tr = root.find("Tracks")
            if tr is None:
                return _unknown("tracks_missing")
            tracks = list(tr)
            if track < 0 or track >= len(tracks):
                return _unknown("track_index_out_of_range")
            t = tracks[track]
            cs = t.find(".//RSE/ChannelStrip")
            if cs is not None:
                types = [(a.findtext("Type") or "").strip() for a in cs.findall(".//Automation")]
            wanted = {"DSPParam_11", "DSPParam_12"}
        hits = sorted(set(x for x in types if x in wanted))
        return {"status": "present" if hits else "absent", "types": hits, "reason": "ok"}
    except Exception as e:
        return _unknown("gpif_parse_failed: %r" % (e,))


def _automation_guard_error(name, guard, message):
    return {"ok": False, "tool": name, "error": "automation_state_unknown",
            "detail": guard.get("reason"), "writes": 0,
            "message": message + " (automation state unknown; fail-closed, zero writes)"}


def tool_gp8_status(args: dict) -> dict:
    pids = [args["pid"]] if args.get("pid") is not None else live_call("list_guitarpro_pids", _T.list_guitarpro_pids)
    out = {
        "ok": True,
        "tool": "gp8_status",
        "server": {
            "name": _T.SERVER_NAME,
            "version": _T.SERVER_VERSION,
            "pid": os.getpid(),
            "host": _T.SERVER_HOST,
            "port": _T.SERVER_PORT,
        },
        "guitarpro_processes": [],
        "selected_pid": None,
        "pipe_listening": False,
        "ping": None,
    }
    inspect_process = _T.live_function("inspect_guitarpro_process", getattr(_T, "inspect_guitarpro_process", None))
    # Older inspector callbacks accept only pid. Check once, outside the PID loop.
    try:
        accepts_listening = "listening" in inspect.signature(inspect_process).parameters
    except (TypeError, ValueError):
        accepts_listening = False
    zombie_pids = []
    for pid in pids:
        listening = live_call("pipe_listening", _T.pipe_listening, pid)
        entry = {
            "pid": pid,
            "pipe": _T.pipe_name(pid),
            "pipe_listening": listening,
        }
        try:
            if accepts_listening:
                info = inspect_process(pid, listening=listening)
            else:
                info = inspect_process(pid) if inspect_process else {}
        except OSError as exc:
            entry["inspection_error"] = str(exc)
        else:
            if isinstance(info, dict):
                for key in ("has_visible_window", "window_title", "responding", "uptime_sec", "likely_zombie"):
                    if key in info:
                        entry[key] = info[key]
        if entry.get("likely_zombie") is True and not listening:
            zombie_pids.append(str(pid))
        out["guitarpro_processes"].append(entry)
    if not pids:
        out["message"] = "No GuitarPro.exe process is running."
    elif len(pids) == 1:
        pid = pids[0]
        out["selected_pid"] = pid
        out["pipe_listening"] = out["guitarpro_processes"][0]["pipe_listening"]
        if out["pipe_listening"]:
            try:
                out["ping"] = live_call("pipe_call", _T.pipe_call, pid, "ping", _T.PIPE_TIMEOUT)
            except PipeFailure as e:
                out["ping_error"] = e.to_dict()
        else:
            out["message"] = (
                "GuitarPro.exe pid %d is running but the gp8_hand_%d pipe is not listening; "
                "Gp8HandM25.dll may not be injected yet." % (pid, pid)
            )
    else:
        out["message"] = (
            "Multiple GuitarPro.exe processes are running; pass pid explicitly. "
            "Use gp8_status with pid to inspect one."
        )
    if zombie_pids:
        out["message"] = (
            "Possible windowless zombie GuitarPro.exe (PID %s) with no listening pipe. "
            "Check manually before cleanup. No process was terminated." % ", ".join(zombie_pids)
        )
        if len(pids) > 1:
            out["message"] += " Pass pid explicitly to select a process."
    return out


MIX_UI_TOOL_NAMES = {
    "gp8_status", "gp8_ping", "gp8_list_windows", "gp8_dump_actions", "gp8_dump_tree",
    "gp8_get_ui_state", "gp8_set_track_visibility", "gp8_set_track_playback_state",
    "gp8_transport_control", "gp8_set_view_zoom", "gp8_set_stylesheet", "gp8_channelstrip_parameter",
    "gp8_effect_parameter", "gp8_master_volume_pan", "gp8_effect_bypass", "gp8_set_track_meta",
    "gp8_list_soundbanks", "gp8_set_track_sound", "gp8_export_wav",
}


def _validate_stylesheet(args: dict) -> None:
    doc = args.get("document_id")
    if not isinstance(doc, str) or not _no_whitespace(doc) or "\x00" in doc:
        raise RpcError(-32602, "Invalid params: document_id must be a non-empty token")
    if "pid" in args and args["pid"] is None:
        raise RpcError(-32602, "Invalid params: pid must be a positive integer")
    if _STYLESHEET_FIELDS.keys().isdisjoint(args):
        raise RpcError(-32602, "Invalid params: at least one stylesheet field is required")
    for field, values in _STYLESHEET_FIELDS.items():
        if field in args and args[field] not in values:
            raise RpcError(-32602, "Invalid params: %s must be one of %s" % (field, ", ".join(values)))


def handle_mix_ui_tool(name: str, raw_args) -> dict:
    """Dispatch mix/RSE/UI/diagnostic tools. Contract identical to the original tool_call."""
    if name == "gp8_status":
        args = live_call("_validate_arguments", _validate_arguments, name, raw_args)
        payload = tool_gp8_status(args)
        payload["tool"] = name
        return live_call("_tool_content", _tool_content, payload, False)
    try:
        if name not in _ALLOWED_ARGS:
            raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))
        args = live_call("_validate_arguments", _validate_arguments, name, raw_args)
        if name == "gp8_set_stylesheet":
            _validate_stylesheet(args)
        pid = live_call("_resolve_pid", _resolve_pid, args.get("pid"))
        if name == "gp8_ping":
            cmd = "ping"
        elif name == "gp8_list_windows":
            cmd = "list_windows"
        elif name == "gp8_dump_actions":
            cmd = "dump_actions"
        elif name == "gp8_dump_tree":
            cmd = "dump_tree %d" % int(args.get("depth", 2))
        elif name == "gp8_get_ui_state":
            did = args.get("document_id")
            cmd = "ui_state" + ((" " + did) if did else "")
        elif name == "gp8_set_stylesheet":
            cmd = "set_stylesheet %s %s %s %s %s %s" % (
                args["document_id"], *(args.get(field, "-") for field in _STYLESHEET_FIELDS))
        elif name == "gp8_set_track_visibility":
            scope = args.get("scope", "active_view")
            cmd = "set_track_visibility %s %d %d %s" % (
                args["document_id"], int(args["track"]), 1 if args["visible"] else 0, scope)
            if scope == "view_index":
                cmd += " %d" % int(args["view_index"])
        elif name == "gp8_set_track_playback_state":
            cmd = "set_track_playback_state %s %d %s" % (
                args["document_id"], int(args["track"]), args["state"])
        elif name == "gp8_set_view_zoom":
            zv = "-" if "zoom" not in args else repr(float(args["zoom"]))
            zp = "-" if "zoom_policy" not in args else str(args["zoom_policy"])
            cmd = "set_view_zoom %s %s %s" % (args["document_id"], zv, zp)
        elif name == "gp8_transport_control":
            act = args["action"]
            if act in ("play", "stop"):
                cmd = "transport_control %s %s" % (args["document_id"], act)
            elif act in ("set_loop", "set_metronome"):
                cmd = "transport_control %s %s %d" % (args["document_id"], act, 1 if args["enabled"] else 0)
            elif act == "set_metronome_volume":
                cmd = "transport_control %s set_metronome_volume %s" % (args["document_id"], repr(float(args["volume"])))
            elif act == "seek":
                bar_tok = "-" if "bar" not in args else str(int(args["bar"]))
                pos_tok = str(int(args.get("position", 0)))
                cmd = "transport_control %s seek %s %s" % (args["document_id"], bar_tok, pos_tok)
            elif act == "set_countdown":
                en_tok = "-" if "enabled" not in args else ("1" if args["enabled"] else "0")
                bars_tok = "-" if "countdown_bars" not in args else str(int(args["countdown_bars"]))
                loop_tok = "-" if "countdown_loop" not in args else ("1" if args["countdown_loop"] else "0")
                cmd = "transport_control %s set_countdown %s %s %s" % (args["document_id"], en_tok, bars_tok, loop_tok)
            else:
                raise RpcError(-32602, "Invalid params: unknown transport action")
        elif name == "gp8_channelstrip_parameter":
            if not args.get("allow_automation"):
                guard = live_call("_automation_guard", _automation_guard, pid, args["document_id"],
                                  track=int(args["track"]), master=False)
                if guard.get("status") == "unknown":
                    payload = _automation_guard_error(name, guard, "ChannelStrip automation check unavailable")
                    return live_call("_tool_content", _tool_content, payload, True)
                if guard.get("types"):
                    payload = {"ok": False, "tool": name, "error": "automation_present",
                               "automation": guard["types"], "writes": 0}
                    return live_call("_tool_content", _tool_content, payload, True)
            cmd = "channelstrip_param %s %d %d %s" % (
                args["document_id"], int(args["track"]), int(args["index"]), repr(float(args["value"])))
        elif name == "gp8_effect_parameter":
            cmd = "effect_param %s %d %d %d %d %s" % (
                args["document_id"], int(args["track"]), int(args.get("sound", 0)),
                int(args["effect"]), int(args["param"]), repr(float(args["value"])))
        elif name == "gp8_master_volume_pan":
            if not args.get("allow_automation"):
                guard = live_call("_automation_guard", _automation_guard, pid, args["document_id"], master=True)
                if guard.get("status") == "unknown":
                    payload = _automation_guard_error(name, guard, "master I01 automation check unavailable")
                    return live_call("_tool_content", _tool_content, payload, True)
                if guard.get("types"):
                    payload = {"ok": False, "tool": name, "error": "automation_present",
                               "automation": guard["types"], "writes": 0,
                               "message": "master I01 automation exists; static write refused (pass allow_automation=true only for explicit override)"}
                    return live_call("_tool_content", _tool_content, payload, True)
            cmd = "master_volpan %s %s %s" % (args["document_id"], args["control"], repr(float(args["value"])))
        elif name == "gp8_effect_bypass":
            cmd = "effect_bypass %s %d %d %d %d" % (
                args["document_id"], int(args["track"]), int(args.get("sound", 0)),
                int(args["effect"]), 1 if args["bypass"] else 0)
        elif name == "gp8_set_track_meta":
            if (args.get("volume") is not None or args.get("pan") is not None) and not args.get("allow_automation"):
                guard = live_call("_automation_guard", _automation_guard, pid, args["document_id"],
                                  track=int(args["track"]), master=False)
                if guard.get("status") == "unknown":
                    payload = _automation_guard_error(name, guard, "ChannelStrip automation check unavailable")
                    return live_call("_tool_content", _tool_content, payload, True)
                if guard.get("types"):
                    payload = {"ok": False, "tool": name, "error": "automation_present",
                               "automation": guard["types"], "writes": 0,
                               "message": "ChannelStrip DSPParam_11/12 automation exists; static volume/pan write refused"}
                    return live_call("_tool_content", _tool_content, payload, True)
            nm = args.get("name")
            sn = args.get("short_name")
            nh = nm.encode("utf-8").hex() if nm else "-"
            sh = sn.encode("utf-8").hex() if sn else "-"
            color = "-"
            if args.get("color") is not None:
                cv = args["color"]
                if isinstance(cv, str):
                    parts = cv.replace(" ", ",").split(",")
                    if len(parts) == 3 and all(p.isdigit() for p in parts):
                        color = "".join("%02x" % int(p) for p in parts)
                    elif len(cv) == 6 and all(c in "0123456789abcdefABCDEF" for c in cv):
                        color = cv.lower()
                    else:
                        raise RpcError(-32602, "Invalid params: color must be 'r,g,b' or 6 hex digits")
                else:
                    raise RpcError(-32602, "Invalid params: color must be a string")
            icon = "-" if args.get("icon") is None else str(int(args["icon"]))
            vol = "-" if args.get("volume") is None else str(float(args["volume"]))
            pan = "-" if args.get("pan") is None else str(float(args["pan"]))
            midi_fields = [args.get("midi_port"), args.get("midi_primary"), args.get("midi_secondary"), args.get("midi_force")]
            if any(v is not None for v in midi_fields):
                midi = ",".join("-" if v is None else (("1" if v else "0") if isinstance(v, bool) else str(int(v))) for v in midi_fields)
            else:
                midi = "-"
            cmd = "track_meta %s %d %s %s %s %s %s %s %s" % (
                args["document_id"], int(args["track"]), nh, sh, color, icon, midi, vol, pan)
        elif name == "gp8_list_soundbanks":
            q = args.get("query")
            qh = q.encode("utf-8").hex() if q else "-"
            io = 1 if args.get("installed_only", True) else 0
            lim = int(args.get("limit", 200))
            cmd = "list_soundbanks %s %d %d" % (qh, io, lim)
        elif name == "gp8_set_track_sound":
            ph = args["patch_id"].encode("utf-8").hex()
            nh = args["name"].encode("utf-8").hex() if args.get("name") else "-"
            lh = args["label"].encode("utf-8").hex() if args.get("label") else "-"
            cmd = "set_track_sound %s %d %d %s %s %s" % (
                args["document_id"], int(args["track"]), int(args.get("sound", 0)), ph, nh, lh)
        elif name == "gp8_export_wav":
            out_path = args["output_path"]
            if not out_path.lower().endswith(".wav"):
                raise RpcError(-32602, "Invalid params: output_path must end with .wav")
            parent = os.path.dirname(os.path.abspath(out_path))
            if not os.path.isdir(parent):
                if args.get("ensure_parent", True):
                    try:
                        os.makedirs(parent, exist_ok=True)
                    except OSError as exc:
                        payload = {"ok": False, "tool": name, "error": "parent_dir_create_failed",
                                   "path": out_path, "detail": str(exc)}
                        return live_call("_tool_content", _tool_content, payload, True)
                else:
                    payload = {"ok": False, "tool": name, "error": "parent_dir_not_found", "path": out_path,
                               "detail": "parent directory does not exist; create it or pass ensure_parent=true"}
                    return live_call("_tool_content", _tool_content, payload, True)
            if os.path.exists(out_path) and args.get("overwrite") is not True:
                payload = {"ok": False, "tool": name, "error": "output_exists", "path": out_path,
                           "message": "pass overwrite=true to replace an existing .wav file"}
                return live_call("_tool_content", _tool_content, payload, True)
            ph = out_path.encode("utf-8").hex()
            met = 1 if args.get("metronome", False) else 0
            cd = 1 if args.get("countdown", False) else 0
            ms = int(args.get("max_seconds", 300))
            bf = args.get("bar_from")
            bt = args.get("bar_to")
            tr = args.get("track")
            if bf is not None or bt is not None or tr is not None:
                cmd = "export_wav %s %s %d %d %d %s %s %s" % (
                    args["document_id"], ph, met, cd, ms,
                    "-" if bf is None else str(int(bf)),
                    "-" if bt is None else str(int(bt)),
                    "-" if tr is None else str(int(tr)),
                )
            else:
                cmd = "export_wav %s %s %d %d %d" % (args["document_id"], ph, met, cd, ms)
        else:
            raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))
        timeout = max(180.0, float(args.get("max_seconds", 300))) if name == "gp8_export_wav" else (_T.DEFAULT_WRITE_TIMEOUT if name in _WRITE_TOOLS else _T.PIPE_TIMEOUT)
        compact_style = name == "gp8_set_stylesheet" and args.get("compact")
        if compact_style:
            payload = _T.pipe_call_compat(pid, cmd + " compact", timeout, cmd)
        else:
            payload = live_call("pipe_call", _T.pipe_call, pid, cmd, timeout)
        payload = post_process_pipe_payload(name, payload, args, pid)
        if compact_style and payload.get("ok") is True:
            payload.pop("before", None)
            payload.pop("isDirtyBefore", None)
        is_error = payload.get("ok") is not True
        return live_call("_tool_content", _tool_content, payload, is_error)
    except PipeFailure as e:
        return live_call("_tool_content", _tool_content, pipe_failure_result(name, e), True)
