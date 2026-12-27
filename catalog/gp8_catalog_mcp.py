#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_catalog_mcp.py - MCP integration layer for the capability catalog v1.

This module is imported by gp8_mcp_server.py (see patch/). It provides:
  * CATALOG_TOOLS / CATALOG_TOOL_NAMES / CATALOG_ALLOWED_ARGS
        two read-only MCP tools: gp8_list_capabilities, gp8_describe_capability
  * validate_tool_args(tool, args) -> error string | None
  * call_catalog_tool(tool, args) -> JSON-serialisable payload dict
  * sync_apply_edits_schema(tools)
        drives gp8_apply_edits' op enums from the SSOT registry so that
        unregistered ops (incl. test-only seh/seh_after_end/sleep) are not exposed
  * validate_apply_edits_request_or_raise(args)
        pre-write validation of edits[]/structure_ops[] against the registry
  * find_unregistered_ops(args) (re-exported from gp8_catalog)

The module never imports the MCP server (no circular import) and never touches
Guitar Pro. The server wraps CatalogValidationError into RpcError(-32602).
"""
from __future__ import annotations

import copy
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from gp8_catalog import (  # noqa: E402
    CatalogError,
    CatalogValidationError,
    TEST_ONLY_OPS,
    find_unregistered_ops,
    list_capabilities,
    describe_capability,
    verify_args,
    load_registry,
    _index,
    validate_apply_edits_request,
    validate_apply_edits_request_or_raise,
)

CATALOG_TOOL_NAMES = ("gp8_list_capabilities", "gp8_describe_capability")

CATALOG_ALLOWED_ARGS = {
    "gp8_list_capabilities": {"category", "target_level", "track_type", "query", "include_planned", "compact"},
    "gp8_describe_capability": {"id", "compact"},
}

_CATEGORY_ENUM = [
    "note", "beat", "drum", "pitch", "structure", "technique", "bar", "context",
]
_TRACK_TYPE_ENUM = [
    "guitar", "bass", "piano", "vocal", "drum", "other_pitched", "unpitched", "any",
]

CATALOG_TOOLS = [
    {
        "name": "gp8_list_capabilities",
        "description": (
            "List the registered GP8 capability catalog (v1) as a concise JSON list. "
            "By default only implemented/executable capabilities are returned; planned "
            "entries are included only with include_planned=true and stay "
            "implemented=false/executable=false. Filters: category (note/beat/drum/pitch/"
            "structure/technique/bar/context), target_level (note/beat/bar), track_type "
            "(guitar/bass/piano/vocal/drum/other_pitched/unpitched/any), query (substring "
            "of id/title/summary). Each item names the capability id to pass to "
            "gp8_describe_capability. The catalog is the single source of truth: the same "
            "registry drives descriptions, verify_args parameter validation, and the "
            "gp8_apply_edits op schema. Read-only; no Guitar Pro process is contacted."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "category": {"type": "string", "enum": _CATEGORY_ENUM,
                             "description": "Optional category filter."},
                "target_level": {"type": "string", "enum": ["note", "beat", "bar"],
                                 "description": "Optional target level filter."},
                "track_type": {"type": "string", "enum": _TRACK_TYPE_ENUM,
                               "description": "Optional track-type filter; 'any' matches capabilities valid on any track."},
                "query": {"type": "string",
                          "description": "Optional case-insensitive substring match on id/title/summary."},
                "include_planned": {"type": "boolean", "default": False,
                                    "description": "Include planned (not implemented) capabilities; they are never executable."},
                "compact": {"type": "boolean", "default": False,
                            "description": "Return token-lean list (~4-5 KB instead of ~29 KB)."},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "gp8_describe_capability",
        "description": (
            "Describe one capability from the GP8 capability catalog in full: id, category, "
            "title, summary, implemented/executable, target_level (note/beat/bar), "
            "applicable_track_types, params (type/unit/range/enum/default), param_constraints, "
            "clear_mode, mutual_exclusions, readback_fields, response_fields, known_quirks, "
            "binding (MCP tool/array/op/pipe token/DLL kind), version, examples and bound "
            "tests. Use the id from gp8_list_capabilities. Planned capabilities are returned "
            "with implemented=false/executable=false and binding=null; they cannot be "
            "executed. Read-only; no Guitar Pro process is contacted."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "id": {"type": "string",
                       "description": "Capability id, e.g. set_fret, set_note, add_note, delete_note, replace_note, set_rhythm, set_dots, add_drum, add_midi, create_beat, remove_beat."},
                "compact": {"type": "boolean", "default": False,
                            "description": "Return token-lean spec without duplicate nested capability object (~1.5-2.5 KB)."},
            },
            "required": ["id"],
            "additionalProperties": False,
        },
    },
]
for _tool in CATALOG_TOOLS:
    _tool["annotations"] = {
        "readOnlyHint": True,
        "destructiveHint": False,
        "idempotentHint": True,
        "openWorldHint": False,
    }


def validate_tool_args(tool: str, args) -> str | None:
    """Validate catalog tool arguments; returns an error string or None."""
    if tool not in CATALOG_TOOL_NAMES:
        return "unknown catalog tool %r" % (tool,)
    if args is None:
        args = {}
    if not isinstance(args, dict):
        return "arguments must be an object"
    allowed = CATALOG_ALLOWED_ARGS[tool]
    unknown = set(args) - allowed
    if unknown:
        return "unknown argument(s) for %s: %s" % (tool, ", ".join(sorted(unknown)))
    if tool == "gp8_list_capabilities":
        for key in ("category", "target_level", "track_type", "query"):
            if key in args and not isinstance(args[key], str):
                return "%s must be a string" % key
        if "include_planned" in args and not isinstance(args["include_planned"], bool):
            return "include_planned must be a boolean"
        if "compact" in args and not isinstance(args["compact"], bool):
            return "compact must be a boolean"
        return None
    # gp8_describe_capability
    cid = args.get("id")
    if not isinstance(cid, str) or not cid:
        return "id must be a non-empty string"
    if "compact" in args and not isinstance(args["compact"], bool):
        return "compact must be a boolean"
    return None


def call_catalog_tool(tool: str, args) -> dict:
    """Dispatch a catalog MCP tool call to the registry functions."""
    if args is None:
        args = {}
    try:
        if tool == "gp8_list_capabilities":
            filters = {k: v for k, v in args.items() if k in ("category", "target_level", "track_type", "query")}
            payload = list_capabilities(
                filters,
                include_planned=bool(args.get("include_planned", False)),
                compact=bool(args.get("compact", False)),
            )
            payload["tool"] = tool
            return payload
        if tool == "gp8_describe_capability":
            payload = describe_capability(args.get("id"), compact=bool(args.get("compact", False)))
            payload["tool"] = tool
            return payload
    except CatalogError as e:
        out = e.to_dict()
        out["tool"] = tool
        return out
    return {"ok": False, "tool": tool, "error": "unknown_tool",
            "message": "unknown catalog tool %r" % (tool,)}


def sync_apply_edits_schema(tools) -> bool:
    """Drive gp8_apply_edits' edits[]/structure_ops[] op enums from the registry.

    Returns True when the gp8_apply_edits tool was found and updated. Test-only ops
    are not in the registry and therefore disappear from the advertised schema.
    """
    reg = load_registry()
    idx = _index(reg)
    edit_ops: list[str] = []
    struct_ops: list[str] = []
    for cap in reg.get("capabilities", []):
        b = cap.get("binding") or {}
        if cap.get("implemented") is not True:
            continue
        if b.get("array") == "edits" and b.get("op") not in edit_ops:
            edit_ops.append(b.get("op"))
        elif b.get("array") == "structure_ops" and b.get("op") not in struct_ops:
            struct_ops.append(b.get("op"))
    for tool in tools:
        if not isinstance(tool, dict) or tool.get("name") != "gp8_apply_edits":
            continue
        props = (tool.get("inputSchema") or {}).get("properties") or {}
        edits_op = (((props.get("edits") or {}).get("items") or {}).get("properties") or {}).get("op")
        struct_op = (((props.get("structure_ops") or {}).get("items") or {}).get("properties") or {}).get("op")
        if isinstance(edits_op, dict) and edit_ops:
            edits_op["enum"] = list(edit_ops)
        if isinstance(struct_op, dict) and struct_ops:
            struct_op["enum"] = list(struct_ops)
        return bool(edit_ops and struct_ops)
    return False


__all__ = [
    "CATALOG_TOOLS", "CATALOG_TOOL_NAMES", "CATALOG_ALLOWED_ARGS",
    "validate_tool_args", "call_catalog_tool", "sync_apply_edits_schema",
    "find_unregistered_ops", "verify_args", "list_capabilities", "describe_capability",
    "validate_apply_edits_request", "validate_apply_edits_request_or_raise",
    "CatalogError", "CatalogValidationError", "TEST_ONLY_OPS",
]
