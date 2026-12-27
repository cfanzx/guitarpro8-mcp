#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_effects_catalog.py - AMOverloud 71-effect / 336-parameter read-only catalog.

Read-only query layer over catalog/amoverloud-effects-catalog.json (copied verbatim
from research/next-wave, SHA256-pinned at
B6673CB229D1D45E7FC1392EDEDD8AAC773A6785BB697C3E0642213CCB267C69).

Provides:
  * list_effects(category=None, query=None) -> concise list + category summary
  * describe_effect(effect_id) -> full spec (params + quirks), unknown -> structured
    error with candidate suggestions
  * MCP integration surface: EFFECTS_TOOLS / EFFECTS_TOOL_NAMES /
    EFFECTS_ALLOWED_ARGS / validate_effects_tool_args / call_effects_tool

Never contacts Guitar Pro and never opens a pipe or a port.
"""
from __future__ import annotations

import json
import os

_HERE = os.path.dirname(os.path.abspath(__file__))
_CATALOG_PATH = os.environ.get("GP8_EFFECTS_CATALOG") or os.path.join(
    _HERE, "amoverloud-effects-catalog.json")

# 显式 quirks 提示（任务点名的两个特例）。
_QUIRKS = {
    "M16_ChannelStrip": [
        "XML 14 参 != GPIF ChannelStrip 16 浮点，轨混音条请走 `gp8_channelstrip_parameter` 0..15",
    ],
    "I01_VolumeAndPan": [
        "XML 根 id 误标 I00，以 `I01_VolumeAndPan` 为唯一键",
    ],
}

# describe_effect 暴露的 parameter 字段（不返回 range_map/default_source/snap 原始域）。
_PARAM_FIELDS = (
    "index", "name", "default", "min", "max", "unit", "type",
    "value_kind", "range", "display_min", "display_max", "description",
)

_LIST_FIELDS = ("id", "name", "category", "type", "parameter_count", "default_preset")


class EffectsCatalogError(Exception):
    def __init__(self, code: str, message: str, **extra):
        super().__init__(message)
        self.code = code
        self.message = message
        self.extra = extra

    def to_dict(self) -> dict:
        d = {"ok": False, "error": self.code, "message": self.message}
        d.update(self.extra)
        return d


_CACHE = {}


def load_effects_catalog(force: bool = False) -> dict:
    """Load and cache the effects catalog JSON (read-only)."""
    if force or _CATALOG_PATH not in _CACHE:
        with open(_CATALOG_PATH, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        if not isinstance(data, dict) or not isinstance(data.get("effects"), list):
            raise EffectsCatalogError(
                "invalid_catalog", "effects catalog has no effects list: %s" % _CATALOG_PATH)
        _CACHE[_CATALOG_PATH] = data
    return _CACHE[_CATALOG_PATH]


def _index(reg: dict) -> dict:
    by_id = {}
    for eff in reg.get("effects", []):
        eid = eff.get("id")
        if eid in by_id:
            raise EffectsCatalogError("duplicate_effect_id", "duplicate effect id: %r" % eid)
        by_id[eid] = eff
    return by_id


def _public_item(eff: dict) -> dict:
    return {k: eff.get(k) for k in _LIST_FIELDS}


def _public_param(p: dict) -> dict:
    return {k: p.get(k) for k in _PARAM_FIELDS}


def list_effects(category: str | None = None, query: str | None = None, compact: bool = False) -> dict:
    """Return the concise effect list, optionally filtered by category / keyword."""
    reg = load_effects_catalog()
    effects = reg.get("effects", [])
    q = (query or "").strip().lower()
    out = []
    for eff in effects:
        if category is not None and eff.get("category") != category:
            continue
        if q:
            hay = " ".join(str(eff.get(k, "")) for k in ("id", "name", "category", "description")).lower()
            if q not in hay:
                continue
        if compact:
            out.append({k: eff.get(k) for k in ("id", "name", "category", "parameter_count")})
        else:
            out.append(_public_item(eff))
    counts = reg.get("counts", {})
    if compact:
        return {
            "ok": True,
            "compact": True,
            "total": len(out),
            "effects": out,
        }
    return {
        "ok": True,
        "total": len(out),
        "total_in_catalog": int(counts.get("effects_extracted", len(effects))),
        "total_parameters": int(counts.get("total_parameters", 0)),
        "categories": dict(counts.get("categories", {})),
        "effects": out,
    }


def describe_effect(effect_id: str, compact: bool = False) -> dict:
    """Return one effect's full spec (params + quirks).

    Unknown/malformed effect_id returns a structured error dict (ok=false) with
    candidate suggestions instead of raising.
    """
    if not isinstance(effect_id, str) or not effect_id:
        return {"ok": False, "error": "invalid_effect_id",
                "message": "effect_id must be a non-empty string",
                "effect_id": effect_id}
    reg = load_effects_catalog()
    idx = _index(reg)
    eff = idx.get(effect_id)
    if eff is None:
        return {"ok": False, "error": "unknown_effect",
                "message": "unknown effect id: %r" % (effect_id,),
                "effect_id": effect_id, "candidates": _suggest(effect_id, idx)}
    if compact:
        slim_params = [
            {k: p.get(k) for k in ("index", "name", "min", "max", "default", "unit") if p.get(k) is not None}
            for p in (eff.get("parameters") or [])
        ]
        out = {
            "ok": True,
            "compact": True,
            "id": eff.get("id"),
            "name": eff.get("name"),
            "category": eff.get("category"),
            "parameter_count": eff.get("parameter_count"),
            "parameters": slim_params,
        }
        quirks = list(_QUIRKS.get(effect_id, []))
        if quirks:
            out["quirks"] = quirks
        return out
    return {
        "ok": True,
        "id": eff.get("id"),
        "name": eff.get("name"),
        "category": eff.get("category"),
        "type": eff.get("type"),
        "description": eff.get("description"),
        "parameter_count": eff.get("parameter_count"),
        "preset_count": eff.get("preset_count"),
        "default_preset": eff.get("default_preset"),
        "parameters": [_public_param(p) for p in (eff.get("parameters") or [])],
        "quirks": list(_QUIRKS.get(effect_id, [])),
    }


def _suggest(effect_id: str, idx: dict) -> list:
    q = effect_id.lower()
    pref = [k for k in idx if k.lower().startswith(q)]
    sub = [k for k in idx if q in k.lower() and k not in pref]
    return (sorted(pref) + sorted(sub))[:5]


# ------------------------------------------------------------- MCP integration

EFFECTS_TOOL_NAMES = ("gp8_list_effects", "gp8_describe_effect")

EFFECTS_ALLOWED_ARGS = {
    "gp8_list_effects": {"category", "query", "compact"},
    "gp8_describe_effect": {"effect_id", "compact"},
}

EFFECTS_TOOLS = [
    {
        "name": "gp8_list_effects",
        "description": (
            "List the 71 AMOverloud built-in effects as a concise JSON list: id, name, "
            "category, type, parameter_count, default_preset, plus a category summary and "
            "totals (total effects, total parameters). Filters: category (exact category "
            "name, e.g. Guitar Amp/Reverb/Compressor/Distortion/...), query (case-insensitive "
            "substring of id/name/category/description). Each item's id feeds "
            "gp8_describe_effect. Read-only; no Guitar Pro process is contacted."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "category": {"type": "string",
                             "description": "Optional exact category filter (e.g. Reverb, Distortion)."},
                "query": {"type": "string",
                          "description": "Optional case-insensitive substring on id/name/category/description."},
                "compact": {"type": "boolean", "default": False,
                            "description": "Return token-lean effect list (~4-5 KB instead of ~13 KB)."},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "gp8_describe_effect",
        "description": (
            "Describe one AMOverloud built-in effect in full: id, name, category, type, "
            "description, parameter_count, preset_count, default_preset, the complete "
            "parameters list (index/name/default/min/max/unit/type/value_kind/range/"
            "display_min/display_max/description), and explicit quirks. Use the id from "
            "gp8_list_effects. Read-only; no Guitar Pro process is contacted."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "effect_id": {"type": "string",
                              "description": "Effect id, e.g. A01_ComboTop30, M16_ChannelStrip, I01_VolumeAndPan."},
                "compact": {"type": "boolean", "default": False,
                            "description": "Return token-lean parameter spec."},
            },
            "required": ["effect_id"],
            "additionalProperties": False,
        },
    },
]


def validate_effects_tool_args(tool: str, args) -> str | None:
    """Validate effects tool arguments; returns an error string or None."""
    if tool not in EFFECTS_TOOL_NAMES:
        return "unknown effects tool %r" % (tool,)
    if args is None:
        args = {}
    if not isinstance(args, dict):
        return "arguments must be an object"
    allowed = EFFECTS_ALLOWED_ARGS[tool]
    unknown = set(args) - allowed
    if unknown:
        return "unknown argument(s) for %s: %s" % (tool, ", ".join(sorted(unknown)))
    if tool == "gp8_list_effects":
        for key in ("category", "query"):
            if key in args and not isinstance(args[key], str):
                return "%s must be a string" % key
        if "compact" in args and not isinstance(args["compact"], bool):
            return "compact must be a boolean"
        return None
    # gp8_describe_effect
    eid = args.get("effect_id")
    if not isinstance(eid, str) or not eid:
        return "effect_id must be a non-empty string"
    if "compact" in args and not isinstance(args["compact"], bool):
        return "compact must be a boolean"
    return None


def call_effects_tool(tool: str, args) -> dict:
    """Dispatch an effects MCP tool call to the catalog functions."""
    if args is None:
        args = {}
    try:
        if tool == "gp8_list_effects":
            payload = list_effects(
                category=args.get("category"),
                query=args.get("query"),
                compact=bool(args.get("compact", False)),
            )
            payload["tool"] = tool
            return payload
        if tool == "gp8_describe_effect":
            payload = describe_effect(args.get("effect_id"), compact=bool(args.get("compact", False)))
            payload["tool"] = tool
            return payload
    except EffectsCatalogError as e:
        out = e.to_dict()
        out["tool"] = tool
        return out
    return {"ok": False, "tool": tool, "error": "unknown_tool",
            "message": "unknown effects tool %r" % (tool,)}


__all__ = [
    "list_effects", "describe_effect", "load_effects_catalog", "EffectsCatalogError",
    "EFFECTS_TOOLS", "EFFECTS_TOOL_NAMES", "EFFECTS_ALLOWED_ARGS",
    "validate_effects_tool_args", "call_effects_tool",
]
