#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_mcp_server.py - GP8 MCP server entry point and compatibility export layer.

Slimming step 2 split the original single file into:
  gp8_transport.py        named-pipe client + HTTP/JSON-RPC MCP transport
  gp8_lifecycle.py        process/session lifecycle + Step 1 strict-bool / reopen guards
  gp8_tool_schemas.py     35 tool declarations, instructions, op whitelists / key maps
  gp8_handlers_score.py   score read/write, validation, catalog/effects handlers
  gp8_handlers_mix_ui.py  mix/RSE/UI/diagnostics handlers + fail-closed automation guard

This entry keeps the original module name, CLI and public symbols for compatibility.
"""
from __future__ import annotations

import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_CATALOG_DIR = os.environ.get("GP8_CATALOG_DIR") or os.path.join(os.path.dirname(_HERE), "catalog")
for _p in (_HERE, _CATALOG_DIR):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import gp8_catalog_mcp as _catalog_mcp
import gp8_effects_catalog as _effects_catalog
import gp8_transport as _T
from gp8_transport import (
    SERVER_NAME, SERVER_VERSION, SUPPORTED_PROTOCOL_VERSIONS, DEFAULT_PROTOCOL_VERSION,
    DEFAULT_PORT, DEFAULT_PIPE_TIMEOUT, DEFAULT_WRITE_TIMEOUT, SERVER_HOST, SERVER_PORT,
    PIPE_TIMEOUT, RpcError, PipeFailure, Gp8PipeClient, PROCESSENTRY32W,
    PROCESSENTRY32W_FIELDS, TH32CS_SNAPPROCESS, ERROR_FILE_NOT_FOUND, ERROR_PIPE_BUSY,
    INVALID_HANDLE_VALUE, list_guitarpro_pids, pipe_name, pipe_listening, pipe_call,
    set_log_path, log_record, _now_iso, _resolve_pid, _tool_content, _tool_meta,
    Handler, Server, live_call, bind_entry as _bind_transport_entry,
)
from gp8_tool_schemas import (
    SERVER_INSTRUCTIONS, TOOLS, _READONLY_TOOLS, _WRITE_ANNOTATIONS, _ALLOWED_ARGS,
    _WRITE_TOOLS, _EDIT_OP_MAP, _EDIT_ALLOWED_KEYS, _STRUCT_ALLOWED_KEYS, _DOC_STRUCT_OPS,
    _RHYTHM_NAMES, _NOTE_REQUIRED_OPS, _TECH_EXTRA_ALLOWED, _FX_TOKENS, _FX_NOTE_OPS,
    _BEND_MODES, _SLIDE_TYPES, _W1_BAR_OPS, _W1_OPS, _TEMPO_UNIT_NAMES,
    _CHORD_TYPE_NAMES, _CHORD_TYPE_ALIASES, _DIRECTION_MARK_NAMES, _TRIPLET_FEEL_NAMES,
    _ACCENT_FLAG_NAMES, _ANTI_ACCENT_NAMES,
    CORE_TOOL_NAMES, READ_BARS_FIELD_GROUPS, compact_tool_schema, select_tools,
)
from gp8_lifecycle import (
    _require_strict_bool, _P0B_ROOT, _P0B_SESSION, _p0b_load_session, _p0b_save_session,
    _p0b_run_ps, _p0b_launch, _p0b_doc_flow,
)
from gp8_handlers_score import (
    SCORE_TOOL_NAMES, handle_score_tool, _validate_arguments, _build_apply_edits_args,
    _no_whitespace, _is_int, _scope_list, _chord_type_id, _chord_note_ok, _w1_norm,
    _w1_lookup_name, _w1_accent_mask, _w1_bits, _fmt_num, _tech_extra,
)
from gp8_handlers_mix_ui import (
    MIX_UI_TOOL_NAMES, handle_mix_ui_tool, _automation_guard, _automation_guard_error,
    tool_gp8_status,
)


def tool_call(name: str, args) -> dict:
    if name == "gp8_status":
        return handle_mix_ui_tool(name, args)
    # >>> GP8_CATALOG_V1 >>>
    if name in _catalog_mcp.CATALOG_TOOL_NAMES:
        return handle_score_tool(name, args)
    # <<< GP8_CATALOG_V1 <<<
    # >>> GP8_EFFECTS_CATALOG >>>
    if name in _effects_catalog.EFFECTS_TOOL_NAMES:
        return handle_score_tool(name, args)
    # <<< GP8_EFFECTS_CATALOG <<<
    if name in ("gp8_attach", "gp8_open", "gp8_reopen"):
        args = _validate_arguments(name, args)
        payload = _p0b_doc_flow(name, args)
        payload["tool"] = name
        return _tool_content(payload, payload.get("ok") is False)
    if name not in _ALLOWED_ARGS:
        raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))
    if name in SCORE_TOOL_NAMES:
        return handle_score_tool(name, args)
    if name in MIX_UI_TOOL_NAMES:
        return handle_mix_ui_tool(name, args)
    raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))


def _dispatch_tool(name: str, args) -> dict:
    return tool_call(name, args)


def apply_server_profile(toolset: str = "full", compact_schema: bool = False) -> list[dict]:
    selected = select_tools(TOOLS, toolset=toolset, compact_schema=compact_schema)
    _T.set_protocol_tools(selected, toolset=toolset, compact_schema=compact_schema)
    return selected


_T.configure_protocol(TOOLS, SERVER_INSTRUCTIONS, _dispatch_tool, tool_selector=apply_server_profile)


def handle_rpc(msg):
    return _T.handle_rpc(msg)


def main(argv=None) -> int:
    return _T.main(argv)


# Bind the live entry module so transport/lifecycle/handler live-lookup helpers see
# monkeypatches applied to this module (pipe_call, list_guitarpro_pids, _p0b_* ...).
_bind_transport_entry(sys.modules.get(__name__))

if __name__ == "__main__":
    raise SystemExit(main())
