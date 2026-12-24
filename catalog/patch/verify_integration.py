#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_integration.py - offline check of the catalog integration patch.

Copies the current gp8_mcp_server.py to a temp directory, applies the catalog
patch there (never touching the original), imports the patched server with
GP8_CATALOG_DIR pointing at hand/m25/catalog, and exercises:
  * TOOLS contains gp8_list_capabilities / gp8_describe_capability (read-only)
  * gp8_apply_edits op enums are driven from the registry (no test-only/planned)
  * catalog tool dispatch works through tool_call()
  * gp8_apply_edits preflight rejects unregistered/test-only ops via RpcError
No GP8 process and no network are used. Exit 0 = PASS.
"""
from __future__ import annotations

import importlib.util
import json
import os
import py_compile
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CATALOG_DIR = os.path.dirname(HERE)
DEFAULT_SERVER = os.path.abspath(os.path.join(CATALOG_DIR, "..", "mcp", "gp8_mcp_server.py"))

sys.path.insert(0, HERE)
sys.path.insert(0, CATALOG_DIR)
import apply_catalog_patch as P  # noqa: E402
import gp8_catalog as C  # noqa: E402


def main(server_path=DEFAULT_SERVER) -> int:
    failures = []

    def check(name, cond, detail=""):
        print("[%s] %s%s" % ("PASS" if cond else "FAIL", name, (" :: " + str(detail)[:300]) if detail else ""))
        if not cond:
            failures.append(name)

    with open(server_path, "r", encoding="utf-8") as fh:
        src = fh.read()
    already_applied = src.count(P.MARK_BEGIN) == 7 and src.count(P.MARK_END) == 7
    if already_applied:
        new_text, steps = src, ["already-applied (7 blocks)"]
        check("server already patched (7 marker blocks)", True)
    else:
        new_text, steps = P.transform(src)
        check("transform applies 7 marker blocks", new_text != src and new_text.count(P.MARK_BEGIN) == 7, steps)
    tmpdir = tempfile.mkdtemp(prefix="gp8-catalog-integration-")
    dst = os.path.join(tmpdir, "gp8_mcp_server.py")
    with open(dst, "w", encoding="utf-8", newline="") as fh:
        fh.write(new_text)
    try:
        py_compile.compile(dst, doraise=True)
        check("patched server compiles", True)
    except Exception as e:  # noqa: BLE001
        check("patched server compiles", False, repr(e))
    # idempotence on the transformed text
    again, steps2 = P.transform(new_text)
    check("transform is idempotent", again == new_text and "already-applied" in steps2[0], steps2)

    os.environ["GP8_CATALOG_DIR"] = CATALOG_DIR
    spec = importlib.util.spec_from_file_location("gp8_patched_server_check", dst)
    srv = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(srv)
        check("patched server imports", True, "version=%s" % getattr(srv, "SERVER_VERSION", "?"))
    except Exception as e:  # noqa: BLE001
        check("patched server imports", False, repr(e))
        shutil.rmtree(tmpdir, ignore_errors=True)
        return 1

    names = [t["name"] for t in srv.TOOLS]
    check("catalog tools registered",
          "gp8_list_capabilities" in names and "gp8_describe_capability" in names, len(names))
    for t in srv.TOOLS:
        if t["name"] in ("gp8_list_capabilities", "gp8_describe_capability"):
            check("%s is readOnlyHint" % t["name"], t.get("annotations", {}).get("readOnlyHint") is True,
                  t.get("annotations"))

    reg = C.load_registry()
    expect_edit = [c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "edits"]
    expect_struct = [c["id"] for c in reg["capabilities"] if c["binding"]["array"] == "structure_ops"]
    apply_tool = next((t for t in srv.TOOLS if t.get("name") == "gp8_apply_edits"), None)
    props = ((apply_tool or {}).get("inputSchema") or {}).get("properties") or {}
    edit_enum = (((props.get("edits") or {}).get("items") or {}).get("properties") or {}).get("op", {}).get("enum")
    struct_enum = (((props.get("structure_ops") or {}).get("items") or {}).get("properties") or {}).get("op", {}).get("enum")
    check("gp8_apply_edits edits enum driven by registry", edit_enum == expect_edit, edit_enum)
    check("gp8_apply_edits structure enum driven by registry", struct_enum == expect_struct, struct_enum)
    leaked = [op for op in ("seh", "seh_after_end", "sleep") if op in (edit_enum or [])]
    planned_ids = [p["id"] for p in reg.get("planned", [])]
    planned_leaks = [op for op in planned_ids if op in (edit_enum or [])]
    check("no test-only/planned ops in edits enum", not leaked and not planned_leaks,
          {"test_only": leaked, "planned": planned_leaks})

    payload = srv.tool_call("gp8_list_capabilities", {"category": "note"})
    data = json.loads(payload["content"][0]["text"])
    check("gp8_list_capabilities call", data.get("ok") is True and data.get("count") == 5
          and payload.get("isError") is False, "count=%s" % data.get("count"))
    payload = srv.tool_call("gp8_describe_capability", {"id": "add_midi"})
    data = json.loads(payload["content"][0]["text"])
    check("gp8_describe_capability call", data.get("ok") is True and data.get("id") == "add_midi"
          and data.get("binding", {}).get("op") == "add_midi", "id=%s" % data.get("id"))
    payload = srv.tool_call("gp8_describe_capability", {"id": "no_such_capability"})
    data = json.loads(payload["content"][0]["text"])
    check("unknown capability -> structured error", data.get("ok") is False
          and data.get("error") == "unknown_capability" and payload.get("isError") is True, data.get("error"))

    base = {"document_id": "doc", "expected_revision": "rev", "request_id": "rid1",
            "target_scope": {"bar_from": 1, "bar_to": 99}, "undo_policy": "single_macro",
            "edits": [{"op": "add_midi", "track": 0, "staff": 1, "bar": 19, "voice": 1,
                       "beat": 4, "midi": 64, "accidental": -3}]}
    try:
        out = srv._validate_arguments("gp8_apply_edits", dict(base))
        check("valid apply_edits still builds pipe command",
              isinstance(out.get("_pipe_command"), str) and "addmidi" in out["_pipe_command"],
              out.get("_pipe_command", "")[:80])
    except Exception as e:  # noqa: BLE001
        check("valid apply_edits still builds pipe command", False, repr(e))
    for label, edit in (
        ("unregistered planned harmonic", {"op": "harmonic", "track": 0, "staff": 1, "bar": 1, "voice": 1, "beat": 0}),
        ("unregistered test-only seh", {"op": "seh", "track": 0, "staff": 1, "bar": 1, "voice": 1, "beat": 0}),
        ("out-of-range fret", {"op": "set_fret", "track": 0, "staff": 1, "bar": 1, "voice": 1,
                               "beat": 0, "note": 0, "stringNumber": 5, "fret": 99}),
    ):
        bad = dict(base)
        bad["edits"] = [edit]
        try:
            srv._validate_arguments("gp8_apply_edits", bad)
            check("preflight rejects %s" % label, False, "accepted")
        except srv.RpcError as e:
            check("preflight rejects %s" % label, e.code == -32602, e.message[:100])
    try:
        srv._validate_arguments("gp8_list_capabilities", {"bogus": 1})
        check("catalog tool unknown arg rejected", False, "accepted")
    except srv.RpcError as e:
        check("catalog tool unknown arg rejected", "unknown argument" in e.message, e.message[:100])

    shutil.rmtree(tmpdir, ignore_errors=True)
    print("integration check: %s" % ("PASS" if not failures else "FAIL (%d)" % len(failures)))
    return 0 if not failures else 1


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SERVER
    raise SystemExit(main(path))
