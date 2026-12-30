#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""check_catalog.py - static SSOT checks for the GP8 capability catalog v1.

Checks (no GP8 required):
  1. capabilities.registry.json validates against capability.schema.json
     (tiny JSON-Schema subset validator bundled here; no third-party deps).
  2. ids are unique; implemented=true entries are executable, bound to a real
     op or standalone workflow tool, carry >=1 test binding, >=1 example, and
     their examples pass verify_args or the standalone input schema;
     planned entries are implemented=false/executable=false/binding=null and
     verify_args returns not_implemented.
  3. Every bound test exists in catalog/test_catalog.py and references the id.
  4. Server contract sync (unless --no-server): catalog edit/structure ops equal
     the MCP server's registered ops minus test-only triggers. Check argument
     allowlists, workflow parameter schemas, rhythm enum and advertised DLL.
     Server baseline version/hash drift is reported as WARN.
Exit: 0 no errors, 1 errors.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib
import importlib.util
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import gp8_catalog as C  # noqa: E402

REGISTRY = os.path.join(HERE, "capabilities.registry.json")
SCHEMA = os.path.join(HERE, "capability.schema.json")
TEST_FILE = os.path.join(HERE, "test_catalog.py")
SERVER_FILE = os.path.join(os.path.dirname(HERE), "mcp", "gp8_mcp_server.py")
TEST_ONLY = {"seh", "seh_after_end", "sleep"}
STYLESHEET_FIELDS = ["header_diagrams", "score_diagrams", "header_chord_names",
                     "score_chord_names", "hide_empty_staves"]


# ------------------------------------------------- tiny JSON Schema validator

def _resolve_ref(root, ref):
    if not isinstance(ref, str) or not ref.startswith("#/"):
        raise ValueError("unsupported $ref %r" % (ref,))
    node = root
    for part in ref[2:].split("/"):
        node = node[part.replace("~1", "/").replace("~0", "~")]
    return node


def _type_matches(typ, value):
    if typ == "object":
        return isinstance(value, dict)
    if typ == "array":
        return isinstance(value, list)
    if typ == "string":
        return isinstance(value, str)
    if typ == "boolean":
        return isinstance(value, bool)
    if typ == "null":
        return value is None
    if typ == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if typ == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    return False


def validate_schema(instance, schema, root=None, path="$"):
    """Validate `instance` against a JSON-Schema subset used by capability.schema.json."""
    errors = []
    if root is None:
        root = schema
    if schema is True:
        return errors
    if schema is False:
        return ["%s: schema false (no value allowed)" % path]
    if not isinstance(schema, dict):
        return ["%s: invalid schema node %r" % (path, schema)]
    if "$ref" in schema:
        try:
            errors += validate_schema(instance, _resolve_ref(root, schema["$ref"]), root, path)
        except Exception as e:  # noqa: BLE001
            errors.append("%s: bad $ref %r: %s" % (path, schema["$ref"], e))
    for sub in schema.get("allOf", []) or []:
        errors += validate_schema(instance, sub, root, path)
    if "oneOf" in schema:
        valid = 0
        for sub in schema["oneOf"]:
            if not validate_schema(instance, sub, root, path):
                valid += 1
        if valid != 1:
            errors.append("%s: oneOf matched %d schemas (expected 1)" % (path, valid))
    if "anyOf" in schema:
        if not any(not validate_schema(instance, sub, root, path) for sub in schema["anyOf"]):
            errors.append("%s: anyOf matched no schema" % path)
    if "if" in schema:
        cond_ok = not validate_schema(instance, schema["if"], root, path)
        if cond_ok and "then" in schema:
            errors += validate_schema(instance, schema["then"], root, path)
        elif (not cond_ok) and "else" in schema:
            errors += validate_schema(instance, schema["else"], root, path)
    if "type" in schema:
        types = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(_type_matches(t, instance) for t in types):
            errors.append("%s: expected type %s, got %s" % (path, types, type(instance).__name__))
            return errors
    if "const" in schema and instance != schema["const"]:
        errors.append("%s: expected const %r, got %r" % (path, schema["const"], instance))
    if "enum" in schema:
        if not any(instance == v and type(instance) is type(v) for v in schema["enum"]):
            # int/float equality is fine; bool/int distinction is what matters
            if not any(instance == v for v in schema["enum"] if not isinstance(instance, bool)):
                errors.append("%s: value %r not in enum %r" % (path, instance, schema["enum"]))
    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < schema["minimum"]:
            errors.append("%s: %r < minimum %r" % (path, instance, schema["minimum"]))
        if "maximum" in schema and instance > schema["maximum"]:
            errors.append("%s: %r > maximum %r" % (path, instance, schema["maximum"]))
    if isinstance(instance, str):
        if "pattern" in schema and not re.search(schema["pattern"], instance):
            errors.append("%s: %r does not match pattern %r" % (path, instance, schema["pattern"]))
    if isinstance(instance, dict):
        for key in schema.get("required", []) or []:
            if key not in instance:
                errors.append("%s: missing required property %r" % (path, key))
        props = schema.get("properties", {}) or {}
        for key, sub in props.items():
            if key in instance:
                errors += validate_schema(instance[key], sub, root, "%s.%s" % (path, key))
        if schema.get("additionalProperties") is False:
            for key in instance:
                if key not in props:
                    errors.append("%s: additional property %r not allowed" % (path, key))
        elif isinstance(schema.get("additionalProperties"), dict):
            for key in instance:
                if key not in props:
                    errors += validate_schema(instance[key], schema["additionalProperties"], root,
                                              "%s.%s" % (path, key))
    if isinstance(instance, list):
        if "minItems" in schema and len(instance) < schema["minItems"]:
            errors.append("%s: %d items < minItems %d" % (path, len(instance), schema["minItems"]))
        if "maxItems" in schema and len(instance) > schema["maxItems"]:
            errors.append("%s: %d items > maxItems %d" % (path, len(instance), schema["maxItems"]))
        if schema.get("uniqueItems"):
            seen = []
            for v in instance:
                if v in seen:
                    errors.append("%s: duplicate item %r" % (path, v))
                    break
                seen.append(v)
        if "items" in schema:
            for i, v in enumerate(instance):
                errors += validate_schema(v, schema["items"], root, "%s[%d]" % (path, i))
    return errors


# ------------------------------------------------------------- semantic checks

def _read_test_source():
    try:
        with open(TEST_FILE, "r", encoding="utf-8") as fh:
            return fh.read()
    except OSError:
        return ""


def _function_block(src, name):
    m = re.search(r"^[ \t]*def %s\s*\(" % re.escape(name), src, re.M)
    if not m:
        return None
    start = m.start()
    rest = src[m.end():]
    nxt = re.search(r"^[ \t]*(?:def |class )", rest, re.M)
    return src[start:(m.end() + nxt.start()) if nxt else len(src)]


def workflow_capabilities(reg):
    """Only explicitly implemented standalone tools count as capabilities."""
    return [c for c in reg.get("workflow_tools", []) if c.get("implemented") is True]


def check_registry(reg, schema):
    errors = []
    warnings = []
    infos = []
    errors += ["schema: " + e for e in validate_schema(reg, schema)]

    cats = reg.get("categories", [])
    cat_ids = [c.get("id") for c in cats]
    if len(cat_ids) != len(set(cat_ids)):
        errors.append("categories: duplicate ids")
    caps = reg.get("capabilities", [])
    workflows = workflow_capabilities(reg)
    planned = reg.get("planned", [])
    if len(caps) + len(workflows) != 70:
        errors.append("expected 70 implemented capabilities, got %d" % (len(caps) + len(workflows)))
    if [c.get("id") for c in workflows] != ["set_stylesheet"]:
        errors.append("expected set_stylesheet as the standalone UI capability")
    all_ids = [c.get("id") for c in caps + workflows + planned]
    if len(all_ids) != len(set(all_ids)):
        errors.append("duplicate capability ids across capabilities/workflow_tools/planned")

    test_src = _read_test_source()
    for c in caps + workflows:
        cid = c.get("id")
        standalone = c in workflows
        if c.get("implemented") is not True or c.get("executable") is not True:
            errors.append("%s: capabilities[] entry must be implemented=true/executable=true" % cid)
        if c.get("status") != "implemented":
            errors.append("%s: status must be implemented" % cid)
        b = c.get("binding")
        if not isinstance(b, dict):
            errors.append("%s: implemented capability has no binding" % cid)
        elif standalone:
            if (c.get("category") != "ui" or c.get("target_level") != "score"
                    or c.get("mcp_tool") != "gp8_set_stylesheet"
                    or b != {"mcp_tool": "gp8_set_stylesheet", "pipe_token": "set_stylesheet"}):
                errors.append("%s: invalid standalone UI binding" % cid)
            if c.get("param_constraints") != [{"kind": "at_least_one", "fields": STYLESHEET_FIELDS}]:
                errors.append("%s: wrong stylesheet fields or pipe order" % cid)
            for key, spec in (("params", "param"), ("examples", "example"), ("tests", "test_ref")):
                errors.extend(validate_schema(c.get(key), {"type": "array", "minItems": 1,
                                             "items": {"$ref": "#/$defs/" + spec}}, schema, cid + "." + key))
        else:
            if b.get("op") != cid:
                errors.append("%s: binding.op %r != id" % (cid, b.get("op")))
            if b.get("array") not in ("edits", "structure_ops"):
                errors.append("%s: invalid binding array %r" % (cid, b.get("array")))
            if b.get("mcp_tool") != "gp8_apply_edits":
                errors.append("%s: binding.mcp_tool must be gp8_apply_edits" % cid)
        if c.get("category") not in cat_ids:
            errors.append("%s: category %r not in categories" % (cid, c.get("category")))
        params = c.get("params", [])
        names = [p.get("name") for p in params]
        if len(names) != len(set(names)):
            errors.append("%s: duplicate param names" % cid)
        for p in params:
            lo, hi = p.get("minimum"), p.get("maximum")
            if lo is not None and hi is not None and lo > hi:
                errors.append("%s.%s: minimum > maximum" % (cid, p.get("name")))
            if "enum" in p:
                if not isinstance(p["enum"], list) or not p["enum"]:
                    errors.append("%s.%s: enum must be a non-empty list" % (cid, p.get("name")))
                elif "default" in p and p["default"] not in p["enum"]:
                    errors.append("%s.%s: default not in enum" % (cid, p.get("name")))
            if p.get("required") and "default" in p:
                # server requires the field; a default is harmless but suspicious
                warnings.append("%s.%s: required param has default %r" % (cid, p.get("name"), p.get("default")))
        # examples pass verify_args
        if not c.get("examples"):
            errors.append("%s: no examples" % cid)
        for i, ex in enumerate(c.get("examples", [])):
            if standalone:
                args = ex.get("args", {})
                if not any(k in args for k in STYLESHEET_FIELDS):
                    errors.append("%s: example[%d] has no stylesheet fields" % (cid, i))
                errors.extend(validate_schema(args, {
                    "type": "object", "properties": {p["name"]: p for p in params},
                    "required": [p["name"] for p in params if p["required"]], "additionalProperties": False,
                }, path="%s.example[%d]" % (cid, i)))
                continue
            res = C.verify_args(cid, ex.get("args", {}))
            if not res.get("ok"):
                errors.append("%s: example[%d] rejected: %s" % (cid, i, res.get("errors")))
            elif res.get("normalized", {}).get("op") != cid:
                errors.append("%s: example[%d] normalized op mismatch" % (cid, i))
        # tests binding
        tests = c.get("tests") or []
        if not tests:
            errors.append("%s: implemented capability has no test binding" % cid)
        for t in tests:
            tf = t.get("file")
            tn = t.get("name")
            if tf != os.path.basename(TEST_FILE):
                errors.append("%s: test file %r is not %s" % (cid, tf, os.path.basename(TEST_FILE)))
            block = _function_block(test_src, tn or "")
            if block is None:
                errors.append("%s: bound test %r not found in %s" % (cid, tn, os.path.basename(TEST_FILE)))
            elif ('"%s"' % cid) not in block and ("'%s'" % cid) not in block:
                errors.append("%s: bound test %r does not reference the capability id" % (cid, tn))

    for p in planned:
        cid = p.get("id")
        if p.get("implemented") is not False or p.get("executable") is not False:
            errors.append("planned %s: must be implemented=false/executable=false" % cid)
        if p.get("status") != "planned":
            errors.append("planned %s: status must be planned" % cid)
        if p.get("binding") is not None:
            errors.append("planned %s: binding must be null" % cid)
        if p.get("tests") or p.get("examples"):
            errors.append("planned %s: must not carry tests/examples" % cid)
        if p.get("category") not in cat_ids:
            errors.append("planned %s: category %r not in categories" % (cid, p.get("category")))
        if not isinstance(p.get("planned_note"), str) or not p.get("planned_note", "").strip():
            errors.append("planned %s: planned_note must be a non-empty string" % cid)
        if p.get("category") == "technique":
            # task-58: technique planned entries are interface-only skeletons.
            for field in ("future_implementation", "future_function", "blocker"):
                if not isinstance(p.get(field), str) or not p.get(field, "").strip():
                    errors.append("planned technique %s: %s must be a non-empty string" % (cid, field))
            rvas = p.get("source_rva")
            if not isinstance(rvas, list) or not rvas:
                errors.append("planned technique %s: source_rva must be a non-empty list" % cid)
            else:
                for r in rvas:
                    if not isinstance(r, str) or not re.match(r"^0x[0-9A-Fa-f]+$", r):
                        errors.append("planned technique %s: bad source_rva %r" % (cid, r))
            refs = p.get("references")
            if not isinstance(refs, list) or not refs or not all(isinstance(x, str) and x.strip() for x in refs):
                errors.append("planned technique %s: references must be a non-empty list of strings" % cid)
            if not p.get("params"):
                errors.append("planned technique %s: params must be a non-empty interface list" % cid)
            if p.get("clear_mode") is None or not isinstance(p.get("clear_mode"), dict):
                errors.append("planned technique %s: clear_mode must be an object" % cid)
        res = C.verify_args(cid, {"op": cid})
        if res.get("ok") or not any(e.get("code") == "not_implemented" for e in res.get("errors", [])):
            errors.append("planned %s: verify_args must return not_implemented" % cid)

    for name in ("seh", "seh_after_end", "sleep"):
        if name in all_ids:
            errors.append("test-only op %r must not be registered in the catalog" % name)

    infos.append("registry: %d implemented (%d apply_edits, %d standalone), %d planned, %d categories"
                 % (len(caps) + len(workflows), len(caps), len(workflows), len(planned), len(cats)))
    return errors, warnings, infos


def _load_server_module(path=SERVER_FILE):
    if not os.path.isfile(path):
        return None
    spec = importlib.util.spec_from_file_location("gp8_server_for_catalog_check", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def check_server(reg, server_path=SERVER_FILE):
    errors = []
    warnings = []
    infos = []
    srv = _load_server_module(server_path)
    if srv is None:
        warnings.append("server not found at %s; server sync checks skipped" % server_path)
        return errors, warnings, infos
    # Slimming step 2: when the server is split into sibling modules, validate the
    # authoritative schema/handler modules themselves (and that the thin entry re-exports
    # they expose match), so a thin entry cannot silently bypass the checks.
    mcp_dir = os.path.dirname(os.path.abspath(server_path))
    split_modules = {}
    authoritative = None
    for _name in ("gp8_transport", "gp8_lifecycle", "gp8_tool_schemas",
                  "gp8_handlers_score", "gp8_handlers_mix_ui"):
        _path = os.path.join(mcp_dir, _name + ".py")
        if os.path.isfile(_path):
            if mcp_dir not in sys.path:
                sys.path.insert(0, mcp_dir)
            split_modules[_name] = importlib.import_module(_name)
    if "gp8_tool_schemas" in split_modules:
        authoritative = split_modules["gp8_tool_schemas"]
        for _k in ("TOOLS", "SERVER_INSTRUCTIONS", "_EDIT_OP_MAP", "_EDIT_ALLOWED_KEYS",
                   "_STRUCT_ALLOWED_KEYS", "_RHYTHM_NAMES", "_ALLOWED_ARGS"):
            if not hasattr(authoritative, _k):
                errors.append("split module gp8_tool_schemas missing %s" % _k)
        for _k in ("_EDIT_OP_MAP", "_EDIT_ALLOWED_KEYS", "_STRUCT_ALLOWED_KEYS", "_RHYTHM_NAMES",
                   "_ALLOWED_ARGS", "SERVER_INSTRUCTIONS"):
            if (hasattr(authoritative, _k) and hasattr(srv, _k)
                    and getattr(srv, _k) != getattr(authoritative, _k)):
                errors.append("entry re-export %s differs from gp8_tool_schemas" % _k)
        if hasattr(authoritative, "TOOLS"):
            _names = [t.get("name") for t in authoritative.TOOLS]
            if len(_names) != 39 or len(set(_names)) != 39:
                errors.append("gp8_tool_schemas TOOLS must contain 39 unique tools (got %d/%d)"
                              % (len(_names), len(set(_names))))
            if [t.get("name") for t in getattr(srv, "TOOLS", [])] != _names:
                errors.append("entry TOOLS differs from gp8_tool_schemas TOOLS")
        for _name, _need in (("gp8_transport", "Gp8PipeClient"),
                             ("gp8_lifecycle", "_require_strict_bool"),
                             ("gp8_handlers_score", "handle_score_tool"),
                             ("gp8_handlers_mix_ui", "handle_mix_ui_tool")):
            if _name in split_modules and not hasattr(split_modules[_name], _need):
                errors.append("split module %s missing %s" % (_name, _need))
        infos.append("modules: %s verified" % ", ".join(sorted(split_modules)))
    map_src = authoritative or srv
    tools = {t["name"]: t for t in map_src.TOOLS}
    advertised = {name: set(t["inputSchema"]["properties"]) for name, t in tools.items()}
    for name in sorted(advertised.keys() | map_src._ALLOWED_ARGS.keys()):
        if advertised.get(name) != map_src._ALLOWED_ARGS.get(name):
            errors.append("%s: inputSchema properties differ from _ALLOWED_ARGS" % name)
    for cap in workflow_capabilities(reg):
        name = cap["mcp_tool"]
        tool = tools.get(name, {})
        if (name not in srv.MIX_UI_TOOL_NAMES or name not in map_src._WRITE_TOOLS
                or tool.get("annotations", {}).get("readOnlyHint") is not False):
            errors.append("%s: expected an advertised UI write tool" % name)
        inputs = tool.get("inputSchema", {})
        props = {p["name"]: {k: v for k, v in p.items() if k not in ("name", "required")}
                 for p in cap["params"]}
        required = {p["name"] for p in cap["params"] if p["required"]}
        if props != inputs.get("properties") or required != set(inputs.get("required", [])):
            errors.append("%s: workflow params differ from full MCP input schema" % name)
        for i, ex in enumerate(cap["examples"]):
            errors.extend(validate_schema(ex["args"], inputs, path="%s.example[%d]" % (name, i)))
    listed = srv._catalog_mcp.call_catalog_tool("gp8_list_capabilities", {})
    if listed.get("count") != 70 or {c["id"] for c in listed.get("capabilities", [])} != {
            c["id"] for c in reg["capabilities"] + workflow_capabilities(reg)}:
        errors.append("MCP discovery differs from the 70 implemented registry capabilities")
    caps = reg.get("capabilities", [])
    edit_caps = {c["id"]: c for c in caps if (c.get("binding") or {}).get("array") == "edits"}
    struct_caps = {c["id"]: c for c in caps if (c.get("binding") or {}).get("array") == "structure_ops"}
    server_edit = set(getattr(map_src, "_EDIT_OP_MAP", {}).keys()) - TEST_ONLY
    server_struct = {"create_beat", "remove_beat", "add_bars", "remove_bars", "set_tempo", "set_time_signature", "set_key_signature", "set_section"}
    if edit_caps.keys() != server_edit:
        errors.append("server edit ops mismatch: catalog=%s server=%s"
                      % (sorted(edit_caps), sorted(server_edit)))
    if struct_caps.keys() != server_struct:
        errors.append("server structure ops mismatch: catalog=%s server=%s"
                      % (sorted(struct_caps), sorted(server_struct)))
    for p in reg.get("planned", []):
        if p.get("id") in server_edit or p.get("id") in {"create_beat", "remove_beat"}:
            errors.append("planned %s: id is exposed as an implemented server op; planned must stay unregistered"
                          % p.get("id"))
    allowed_edit_keys = set(getattr(map_src, "_EDIT_ALLOWED_KEYS", set()))
    allowed_struct_keys = set(getattr(map_src, "_STRUCT_ALLOWED_KEYS", set()))
    for cid, c in edit_caps.items():
        pnames = {p["name"] for p in c.get("params", [])} - {"op"}
        bad = pnames - allowed_edit_keys
        if bad:
            errors.append("%s: params %s not accepted by server _EDIT_ALLOWED_KEYS" % (cid, sorted(bad)))
    for cid, c in struct_caps.items():
        pnames = {p["name"] for p in c.get("params", [])} - {"op"}
        bad = pnames - allowed_struct_keys
        if bad:
            errors.append("%s: params %s not accepted by server _STRUCT_ALLOWED_KEYS" % (cid, sorted(bad)))
    server_rhythm = list(getattr(map_src, "_RHYTHM_NAMES", []))
    for cid in ("set_rhythm", "create_beat"):
        cap = next((c for c in caps if c.get("id") == cid), None)
        if cap:
            rp = next((p for p in cap["params"] if p["name"] == "rhythm"), None)
            if rp and rp.get("enum") != server_rhythm:
                errors.append("%s: rhythm enum mismatch with server _RHYTHM_NAMES" % cid)
    # baseline drift is informational (M3a is changing server/DLL in parallel)
    base = reg.get("baseline", {})
    dll_version = base.get("dll_version")
    if not dll_version or dll_version not in map_src.SERVER_INSTRUCTIONS:
        errors.append("DLL baseline %r missing from SERVER_INSTRUCTIONS" % dll_version)
    cur_ver = getattr(srv, "SERVER_VERSION", None)
    with open(server_path, "rb") as fh:
        cur_sha = hashlib.sha256(fh.read()).hexdigest()
    if base.get("mcp_server_version") != cur_ver:
        warnings.append("baseline drift: catalog mcp_server_version=%s current=%s"
                        % (base.get("mcp_server_version"), cur_ver))
    if str(base.get("mcp_server_sha256", "")).lower() != cur_sha.lower():
        warnings.append("baseline drift: catalog mcp_server_sha256 != current server sha256 (%s)" % cur_sha)
    with open(server_path, "r", encoding="utf-8", errors="replace") as fh:
        src = fh.read()
    uses_catalog = "gp8_catalog_mcp" in src or "verify_args" in src
    infos.append("server: version=%s ops: edit=%d struct=%d uses_catalog=%s"
                 % (cur_ver, len(server_edit), len(struct_caps), uses_catalog))
    if not uses_catalog:
        warnings.append("server does not import the catalog yet; apply catalog/patch/ to bind SSOT")
    return errors, warnings, infos


def run_all(server=True, server_path=SERVER_FILE):
    reg = C.load_registry(force=True)
    with open(SCHEMA, "r", encoding="utf-8") as fh:
        schema = json.load(fh)
    errors, warnings, infos = check_registry(reg, schema)
    if server:
        e2, w2, i2 = check_server(reg, server_path)
        errors += e2
        warnings += w2
        infos += i2
    return {"errors": errors, "warnings": warnings, "infos": infos}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Static SSOT checks for the GP8 capability catalog v1")
    ap.add_argument("--no-server", action="store_true", help="skip MCP server sync checks")
    ap.add_argument("--json", action="store_true", help="print JSON result")
    args = ap.parse_args(argv)
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    res = run_all(server=not args.no_server)
    if args.json:
        print(json.dumps(res, ensure_ascii=False, indent=2))
    else:
        for line in res["infos"]:
            print("[INFO] " + line)
        for line in res["warnings"]:
            print("[WARN] " + line)
        for line in res["errors"]:
            print("[FAIL] " + line)
        print("catalog check: %d error(s), %d warning(s), %d info"
              % (len(res["errors"]), len(res["warnings"]), len(res["infos"])))
    return 0 if not res["errors"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
