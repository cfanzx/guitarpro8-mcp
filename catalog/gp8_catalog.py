#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_catalog.py - GP8 能力目录 v1 的单一真相源（SSOT）读取/校验模块。

设计（三层分离的目录层）：
  1. 结构化注册表：capabilities.registry.json（本模块只读取，不硬编码能力清单）。
  2. 高层查询：list_capabilities(filters) / describe_capability(id)。
  3. 参数校验：verify_args(capability_id, args)，以及整请求校验
     validate_apply_edits_request(args)；供 MCP server 写前校验调用。

约束：
  - Python 3.12 标准库；不导入/不依赖 GP8、不启动任何进程。
  - implemented=true 的能力必须能绑定到 gp8_apply_edits 的已注册 op；
    planned 条目不可执行：verify_args 返回 not_implemented，list 默认不返回。
  - 同一份 registry 同时驱动描述、参数校验与（集成层的）MCP op 枚举。
"""
from __future__ import annotations

import argparse
import copy
import json
import os
import sys

CATALOG_DIR = os.path.dirname(os.path.abspath(__file__))
REGISTRY_PATH = os.path.join(CATALOG_DIR, "capabilities.registry.json")
SCHEMA_PATH = os.path.join(CATALOG_DIR, "capability.schema.json")

# 测试 DLL 专用触发器：故意不注册、不对外暴露；集成层放行需显式环境变量。
TEST_ONLY_OPS = frozenset({"seh", "seh_after_end", "sleep"})
ALLOW_TEST_OPS_ENV = "GP8_MCP_ALLOW_TEST_OPS"

_REGISTRY_CACHE: dict[str, dict] = {}
_INDEX_CACHE: dict[str, dict] = {}


class CatalogError(Exception):
    def __init__(self, code: str, message: str, **extra):
        super().__init__(message)
        self.code = code
        self.message = message
        self.extra = extra

    def to_dict(self) -> dict:
        d = {"ok": False, "error": self.code, "message": self.message}
        d.update(self.extra)
        return d


class CatalogValidationError(CatalogError):
    def __init__(self, message: str, errors: list | None = None):
        super().__init__("catalog_validation_failed", message)
        self.errors = list(errors or [])


def _is_int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _is_number(v) -> bool:
    return isinstance(v, (int, float)) and not isinstance(v, bool)


# --------------------------------------------------------------- registry

def load_registry(path: str | None = None, force: bool = False) -> dict:
    """Load and cache the SSOT registry JSON (read-only)."""
    p = os.path.abspath(path or REGISTRY_PATH)
    if force or p not in _REGISTRY_CACHE:
        with open(p, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        if not isinstance(data, dict) or not isinstance(data.get("capabilities"), list):
            raise CatalogError("invalid_registry", "registry file has no capabilities list: %s" % p)
        _REGISTRY_CACHE[p] = data
        _INDEX_CACHE.pop(p, None)
    return _REGISTRY_CACHE[p]


def _index(reg: dict, path: str | None = None) -> dict:
    key = os.path.abspath(path or REGISTRY_PATH)
    if key in _INDEX_CACHE:
        return _INDEX_CACHE[key]
    by_id: dict[str, dict] = {}
    edit_ops: dict[str, dict] = {}
    struct_ops: dict[str, dict] = {}
    for cap in list(reg.get("capabilities", [])) + list(reg.get("planned", [])):
        cid = cap.get("id")
        if cid in by_id:
            raise CatalogError("duplicate_capability_id", "duplicate capability id: %r" % (cid,))
        by_id[cid] = cap
        b = cap.get("binding")
        if isinstance(b, dict) and cap.get("implemented") is True:
            target = edit_ops if b.get("array") == "edits" else struct_ops
            if b.get("array") not in ("edits", "structure_ops"):
                raise CatalogError("invalid_binding", "capability %r has invalid binding array" % (cid,))
            target[b.get("op")] = cap
    idx = {"by_id": by_id, "edit_ops": edit_ops, "structure_ops": struct_ops}
    _INDEX_CACHE[key] = idx
    return idx


def catalog_info() -> dict:
    reg = load_registry()
    return {
        "ok": True,
        "name": reg.get("name"),
        "schema_version": reg.get("schema_version"),
        "catalog_version": reg.get("catalog_version"),
        "generated": reg.get("generated"),
        "baseline": reg.get("baseline"),
        "counts": {
            "implemented": len(reg.get("capabilities", [])),
            "planned": len(reg.get("planned", [])),
        },
        "categories": reg.get("categories", []),
    }


# ---------------------------------------------------------------- queries

_LIST_ITEM_FIELDS = (
    "id", "category", "title", "summary", "implemented", "status", "executable",
    "target_level", "applicable_track_types", "requires_existing_beat", "version",
)


def _public_item(cap: dict) -> dict:
    item = {k: copy.deepcopy(cap.get(k)) for k in _LIST_ITEM_FIELDS}
    # task-58: planned skeletons surface interface/function/blocker in the concise list
    # (implemented entries keep the same concise shape without these optional keys).
    for key in ("future_function", "source_rva", "blocker"):
        if key in cap:
            item[key] = copy.deepcopy(cap.get(key))
    return item


def _compact_cap_item(cap: dict) -> dict:
    item = {
        "id": cap.get("id"),
        "category": cap.get("category"),
        "target_level": cap.get("target_level"),
        "summary": cap.get("summary"),
    }
    if cap.get("implemented") is not True:
        item["implemented"] = False
    return item


def _compact_param(p: dict) -> dict:
    out = {}
    for k in ("name", "type", "required", "enum", "minimum", "maximum", "range", "default", "unit"):
        if k in p and p[k] is not None:
            if k == "required" and p[k] is False:
                continue
            out[k] = p[k]
    return out


def list_capabilities(filters: dict | None = None, include_planned: bool | None = None,
                      implemented_only: bool | None = None, compact: bool = False) -> dict:
    """Return the concise capability list.

    filters keys: category, target_level, track_type, query, include_planned.
    By default only implemented (executable) capabilities are returned; planned
    entries can be included with include_planned=True but stay implemented=false
    / executable=false. implemented_only=True is an explicit alias for the
    default (implemented_only=False includes planned entries).
    Pass compact=True for a token-lean list (~4-5 KB instead of ~29 KB).
    """
    reg = load_registry()
    idx = _index(reg)
    f = dict(filters or {})
    if implemented_only is not None:
        if not isinstance(implemented_only, bool):
            raise CatalogError("invalid_filter", "implemented_only must be a boolean")
        include_planned = not implemented_only
    allowed = {"category", "target_level", "track_type", "query", "include_planned"}
    unknown = set(f) - allowed
    if unknown:
        raise CatalogError("invalid_filter", "unknown filter key(s): %s" % ", ".join(sorted(unknown)))
    for key in ("category", "target_level", "track_type", "query"):
        if key in f and not isinstance(f[key], str):
            raise CatalogError("invalid_filter", "%s must be a string" % key)
    if "include_planned" in f and not isinstance(f["include_planned"], bool):
        raise CatalogError("invalid_filter", "include_planned must be a boolean")
    if include_planned is None:
        include_planned = bool(f.get("include_planned", False))
    category = f.get("category")
    level = f.get("target_level")
    track_type = f.get("track_type")
    query = (f.get("query") or "").strip().lower()

    caps = list(reg.get("capabilities", []))
    if include_planned:
        caps += list(reg.get("planned", []))
    out = []
    for cap in caps:
        if category is not None and cap.get("category") != category:
            continue
        if level is not None and cap.get("target_level") != level:
            continue
        if track_type is not None:
            types = cap.get("applicable_track_types") or []
            if "any" not in types and track_type not in types:
                continue
        if query:
            hay = " ".join(str(cap.get(k, "")) for k in ("id", "title", "summary")).lower()
            if query not in hay:
                continue
        out.append(_compact_cap_item(cap) if compact else _public_item(cap))
    if compact:
        return {
            "ok": True,
            "compact": True,
            "count": len(out),
            "capabilities": out,
        }
    return {
        "ok": True,
        "catalog_version": reg.get("catalog_version"),
        "filters": {
            "category": category, "target_level": level, "track_type": track_type,
            "query": query or None, "include_planned": include_planned,
        },
        "count": len(out),
        "available_categories": [c.get("id") for c in reg.get("categories", [])],
        "capabilities": out,
    }


def describe_capability(capability_id: str, compact: bool = False) -> dict:
    """Return the full description (params, examples, quirks, binding, tests).

    Pass compact=True to omit the duplicated nested `capability` copy and verbose
    test/readback boilerplate (~1.5-2.5 KB instead of ~15 KB).
    """
    if not isinstance(capability_id, str) or not capability_id:
        raise CatalogError("invalid_capability_id", "capability_id must be a non-empty string")
    reg = load_registry()
    idx = _index(reg)
    cap = idx["by_id"].get(capability_id)
    if cap is None:
        raise CatalogError("unknown_capability", "unknown capability id: %r" % (capability_id,),
                           capability_id=capability_id,
                           available=sorted(idx["by_id"].keys()))
    if compact:
        binding = cap.get("binding") or {}
        out = {
            "ok": True,
            "compact": True,
            "id": cap.get("id"),
            "category": cap.get("category"),
            "target_level": cap.get("target_level"),
            "summary": cap.get("summary"),
            "implemented": cap.get("implemented"),
            "executable": cap.get("executable"),
            "applicable_track_types": cap.get("applicable_track_types"),
            "requires_existing_beat": cap.get("requires_existing_beat"),
            "binding": {k: binding[k] for k in ("mcp_tool", "array", "op") if k in binding} if binding else None,
            "params": [_compact_param(p) for p in (cap.get("params") or []) if isinstance(p, dict)],
        }
        for opt_k in ("param_constraints", "clear_mode", "mutual_exclusions", "known_quirks"):
            v = cap.get(opt_k)
            if v:
                out[opt_k] = v
        return out
    out = copy.deepcopy(cap)
    # Flattened full description: top-level id/params/... plus ok/catalog_version so
    # callers (and MCP clients) can use the payload directly. `capability` keeps an
    # identical nested copy for wrapper-style callers.
    out["ok"] = True
    out["catalog_version"] = reg.get("catalog_version")
    out["capability_id"] = out.get("id")
    out["capability"] = copy.deepcopy(cap)
    return out


# --------------------------------------------------------------- validation

def _type_ok(typ: str, value) -> bool:
    if typ == "integer":
        return _is_int(value)
    if typ == "number":
        return _is_number(value)
    if typ == "string":
        return isinstance(value, str)
    if typ == "boolean":
        return isinstance(value, bool)
    if typ == "array":
        return isinstance(value, list)
    if typ == "object":
        return isinstance(value, dict)
    return False


def _verify_capability(cap: dict, args) -> dict:
    cid = cap["id"]
    binding = cap.get("binding") or {}
    expected_op = binding.get("op")
    errors: list[dict] = []
    warnings: list[dict] = []
    ignored: list[str] = []

    if args is None:
        args = {}
    if not isinstance(args, dict):
        return {
            "ok": False, "capability_id": cid, "op": expected_op,
            "errors": [{"code": "invalid_args", "field": None,
                        "message": "args must be an object (the single edits[]/structure_ops[] entry)"}],
            "warnings": [], "ignored_fields": [], "normalized": None,
        }
    a = dict(args)

    # `op` is optional for verify_args, but if given it must match the bound op.
    if "op" in a and a["op"] is not None:
        if not isinstance(a["op"], str):
            errors.append({"code": "invalid_op", "field": "op", "message": "op must be a string"})
        elif a["op"] != expected_op:
            errors.append({"code": "op_mismatch", "field": "op",
                           "message": "op %r does not match capability %r (expected %r)"
                                      % (a["op"], cid, expected_op)})

    params = {p["name"]: p for p in cap.get("params", [])}
    tolerated = set(cap.get("tolerated_extra_fields", []))
    for key in sorted(a):
        if key == "op" or key in params:
            continue
        if key in tolerated:
            ignored.append(key)
            warnings.append({"code": "ignored_field", "field": key,
                             "message": "field %r is accepted by the MCP transport for %s but ignored by the DLL"
                                        % (key, cid)})
            continue
        errors.append({"code": "unknown_field", "field": key,
                       "message": "unknown field %r for capability %s" % (key, cid)})

    normalized: dict = {"op": expected_op}
    for name, spec in params.items():
        present = name in a
        value = a.get(name) if present else None
        typ = spec.get("type")
        if value is None:
            if spec.get("required"):
                errors.append({"code": "required", "field": name,
                               "message": "%s is required for %s" % (name, cid)})
            elif "default" in spec:
                normalized[name] = copy.deepcopy(spec["default"])
            continue
        if not _type_ok(typ, value):
            errors.append({"code": "invalid_type", "field": name,
                           "message": "%s must be %s. got %r" % (name, typ, value)})
            continue
        if "enum" in spec and value not in spec["enum"]:
            errors.append({"code": "invalid_enum", "field": name,
                           "message": "%s must be one of %r" % (name, spec["enum"])})
            continue
        if typ == "array" and isinstance(value, list):
            if "maxItems" in spec and len(value) > spec["maxItems"]:
                errors.append({"code": "out_of_range", "field": name,
                               "message": "%s has more than maxItems %s" % (name, spec["maxItems"])})
                continue
            if "minItems" in spec and len(value) < spec["minItems"]:
                errors.append({"code": "out_of_range", "field": name,
                               "message": "%s has fewer than minItems %s" % (name, spec["minItems"])})
                continue
            items = spec.get("items")
            if isinstance(items, dict) and items.get("enum") is not None:
                bad_item = next((x for x in value if x not in items["enum"]), None)
                if bad_item is not None or any(not isinstance(x, str) for x in value):
                    errors.append({"code": "invalid_enum", "field": name,
                                   "message": "%s entries must be one of %r" % (name, items["enum"])})
                    continue
        if "minimum" in spec and value < spec["minimum"]:
            errors.append({"code": "out_of_range", "field": name,
                           "message": "%s must be >= %s (got %r)" % (name, spec["minimum"], value)})
            continue
        if "maximum" in spec and value > spec["maximum"]:
            errors.append({"code": "out_of_range", "field": name,
                           "message": "%s must be <= %s (got %r)" % (name, spec["maximum"], value)})
            continue
        normalized[name] = value

    for c in cap.get("param_constraints", []) or []:
        kind = c.get("kind")
        fields = c.get("fields") or []
        if kind == "one_of_required":
            present_fields = [f for f in fields if f in a and a.get(f) is not None]
            if not present_fields:
                errors.append({"code": "one_of_required", "field": "/".join(fields),
                               "message": "exactly one of %s is required" % " / ".join(fields)})
            elif len(present_fields) > 1:
                errors.append({"code": "one_of_conflict", "field": "/".join(fields),
                               "message": "give exactly one of %s (got %s)"
                                          % (" / ".join(fields), ", ".join(present_fields))})
        elif kind == "forbidden_if_present":
            for f in fields:
                if f in a:
                    errors.append({"code": "forbidden_field", "field": f,
                                   "message": "%s must not be present for %s" % (f, cid)})
        else:
            warnings.append({"code": "unknown_constraint", "field": None,
                             "message": "unknown param constraint kind %r ignored" % (kind,)})

    ok = not errors
    return {
        "ok": ok,
        "capability_id": cid,
        "op": expected_op,
        "binding": copy.deepcopy(binding),
        "errors": errors,
        "warnings": warnings,
        "ignored_fields": ignored,
        "normalized": normalized if ok else None,
    }


def verify_args(capability_id: str, args) -> dict:
    """Validate one edits[]/structure_ops[] entry against the registry.

    Returns {ok, capability_id, op, binding, errors[], warnings[],
    ignored_fields[], normalized}. Does not raise for unknown/planned ids;
    they are reported as errors (unknown_capability / not_implemented).
    """
    reg = load_registry()
    idx = _index(reg)
    cap = idx["by_id"].get(capability_id) if isinstance(capability_id, str) else None
    if cap is None:
        return {
            "ok": False, "capability_id": capability_id, "op": None, "binding": None,
            "errors": [{"code": "unknown_capability", "field": None,
                        "message": "unknown capability id: %r" % (capability_id,)}],
            "warnings": [], "ignored_fields": [], "normalized": None,
        }
    if cap.get("implemented") is not True or cap.get("executable") is not True:
        return {
            "ok": False, "capability_id": capability_id, "op": None, "binding": None,
            "errors": [{"code": "not_implemented", "field": None,
                        "message": "capability %r is planned and not executable" % (capability_id,)}],
            "warnings": [], "ignored_fields": [], "normalized": None,
        }
    return _verify_capability(cap, args)


def _allow_test_ops_default(allow_test_ops) -> bool:
    if allow_test_ops is not None:
        return bool(allow_test_ops)
    return os.environ.get(ALLOW_TEST_OPS_ENV) == "1"


def find_unregistered_ops(args: dict, allow_test_ops: bool | None = None) -> list[dict]:
    """Return op errors for edits[]/structure_ops[] entries not registered in the catalog.

    Test-only ops (seh/seh_after_end/sleep) are unregistered by design and are
    rejected unless allow_test_ops (or GP8_MCP_ALLOW_TEST_OPS=1) is set.
    """
    allow_test = _allow_test_ops_default(allow_test_ops)
    idx = _index(load_registry())
    errors: list[dict] = []
    if not isinstance(args, dict):
        return errors
    for array_name, allowed_map in (("edits", idx["edit_ops"]), ("structure_ops", idx["structure_ops"])):
        entries = args.get(array_name)
        if entries is None:
            continue
        if not isinstance(entries, list):
            continue  # the server's own validation reports the shape error
        for i, entry in enumerate(entries):
            if not isinstance(entry, dict):
                continue
            op = entry.get("op")
            if not isinstance(op, str) or not op:
                errors.append({"code": "missing_op", "array": array_name, "index": i, "op": op,
                               "message": "op is required (registered %s ops: %s)"
                                          % (array_name, ", ".join(sorted(allowed_map)))})
                continue
            if op in allowed_map:
                continue
            if allow_test and op in TEST_ONLY_OPS:
                continue
            errors.append({"code": "unregistered_op", "array": array_name, "index": i, "op": op,
                           "message": "op %r is not registered in the capability catalog (registered %s ops: %s)"
                                      % (op, array_name, ", ".join(sorted(allowed_map)))})
    return errors


def validate_apply_edits_request(args: dict, allow_test_ops: bool | None = None) -> dict:
    """Validate all edits[] and structure_ops[] entries of a gp8_apply_edits request.

    Top-level fields (document_id/expected_revision/target_scope/request_id/undo_policy)
    remain the MCP server's responsibility; this function validates the op entries
    against the SSOT registry via verify_args().
    """
    allow_test = _allow_test_ops_default(allow_test_ops)
    errors: list[dict] = []
    warnings: list[dict] = []
    normalized_edits: list = []
    normalized_struct: list = []
    if not isinstance(args, dict):
        return {"ok": False, "errors": [{"code": "invalid_args", "field": None,
                                         "message": "request args must be an object"}],
                "warnings": [], "normalized_edits": [], "normalized_structure_ops": []}

    bad = find_unregistered_ops(args, allow_test_ops=allow_test)
    errors.extend(bad)
    bad_edit_idx = {e["index"] for e in bad if e.get("array") == "edits"}
    bad_struct_idx = {e["index"] for e in bad if e.get("array") == "structure_ops"}

    edits = args.get("edits")
    if isinstance(edits, list):
        for i, entry in enumerate(edits):
            if i in bad_edit_idx:
                normalized_edits.append(None)
                continue
            if not isinstance(entry, dict):
                errors.append({"code": "invalid_entry", "array": "edits", "index": i,
                               "message": "edits[%d] must be an object" % i})
                normalized_edits.append(None)
                continue
            op = entry.get("op")
            if allow_test and op in TEST_ONLY_OPS:
                normalized_edits.append(None)
                continue
            res = verify_args(op, entry)
            if res["ok"]:
                normalized_edits.append(res["normalized"])
                warnings.extend({"array": "edits", "index": i, **w} for w in res["warnings"])
            else:
                for e in res["errors"]:
                    errors.append({"array": "edits", "index": i, "op": op, **e})
                normalized_edits.append(None)

    struct_ops = args.get("structure_ops")
    if isinstance(struct_ops, list):
        for i, entry in enumerate(struct_ops):
            if i in bad_struct_idx:
                normalized_struct.append(None)
                continue
            if not isinstance(entry, dict):
                errors.append({"code": "invalid_entry", "array": "structure_ops", "index": i,
                               "message": "structure_ops[%d] must be an object" % i})
                normalized_struct.append(None)
                continue
            op = entry.get("op")
            if allow_test and op in TEST_ONLY_OPS:
                normalized_struct.append(None)
                continue
            res = verify_args(op, entry)
            if res["ok"]:
                normalized_struct.append(res["normalized"])
                warnings.extend({"array": "structure_ops", "index": i, **w} for w in res["warnings"])
            else:
                for e in res["errors"]:
                    errors.append({"array": "structure_ops", "index": i, "op": op, **e})
                normalized_struct.append(None)

    return {
        "ok": not errors,
        "errors": errors,
        "warnings": warnings,
        "normalized_edits": normalized_edits,
        "normalized_structure_ops": normalized_struct,
    }


def _format_validation_error(err: dict) -> str:
    array = err.get("array")
    index = err.get("index")
    field = err.get("field")
    msg = err.get("message", err.get("code", "invalid"))
    loc = ""
    if array is not None and index is not None:
        loc = "%s[%d]" % (array, index)
        if field:
            loc += ".%s" % field
    elif field:
        loc = field
    return ("%s: %s" % (loc, msg)) if loc else msg


def validate_apply_edits_request_or_raise(args: dict, allow_test_ops: bool | None = None) -> dict:
    """Like validate_apply_edits_request but raises CatalogValidationError on errors."""
    res = validate_apply_edits_request(args, allow_test_ops=allow_test_ops)
    if not res["ok"]:
        first = res["errors"][0]
        msg = _format_validation_error(first)
        if len(res["errors"]) > 1:
            msg += " (+%d more)" % (len(res["errors"]) - 1)
        raise CatalogValidationError(msg, res["errors"])
    return res


# -------------------------------------------------------------------- CLI

def _print_json(obj) -> None:
    print(json.dumps(obj, ensure_ascii=False, indent=2))


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="GP8 capability catalog v1 (SSOT query/validate CLI)")
    sub = ap.add_subparsers(dest="cmd")
    p_list = sub.add_parser("list", help="list capabilities (concise)")
    p_list.add_argument("--category")
    p_list.add_argument("--target-level")
    p_list.add_argument("--track-type")
    p_list.add_argument("--query")
    p_list.add_argument("--include-planned", action="store_true")
    p_desc = sub.add_parser("describe", help="describe one capability (full)")
    p_desc.add_argument("id")
    p_verify = sub.add_parser("verify", help="verify one args entry against a capability")
    p_verify.add_argument("id")
    p_verify.add_argument("args_json", help="JSON object, or '-' to read stdin")
    sub.add_parser("info", help="catalog metadata")
    try:
        ns = ap.parse_args(argv)
        if ns.cmd == "list":
            filters = {}
            if ns.category:
                filters["category"] = ns.category
            if ns.target_level:
                filters["target_level"] = ns.target_level
            if ns.track_type:
                filters["track_type"] = ns.track_type
            if ns.query:
                filters["query"] = ns.query
            payload = list_capabilities(filters, include_planned=ns.include_planned)
            _print_json(payload)
            return 0
        if ns.cmd == "describe":
            _print_json(describe_capability(ns.id))
            return 0
        if ns.cmd == "verify":
            raw = sys.stdin.read() if ns.args_json == "-" else ns.args_json
            try:
                args = json.loads(raw)
            except json.JSONDecodeError as e:
                _print_json({"ok": False, "error": "invalid_json", "message": str(e)})
                return 2
            payload = verify_args(ns.id, args)
            _print_json(payload)
            return 0 if payload.get("ok") else 1
        if ns.cmd == "info":
            _print_json(catalog_info())
            return 0
        ap.print_help()
        return 2
    except CatalogError as e:
        _print_json(e.to_dict())
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
