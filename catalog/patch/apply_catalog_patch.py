#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""apply_catalog_patch.py - idempotent integration of catalog v1 into gp8_mcp_server.py.

Why a script in addition to the unified diff: m2-core is actively editing
gp8_mcp_server.py (0.9.0 -> 0.10.0 -> ...), so a static diff can go stale. This
script locates structural anchors (not line numbers) and inserts marker-wrapped
blocks. It never writes unless --write is given; a backup is written next to the
server before modifying it.

Usage:
  python apply_catalog_patch.py                 # dry-run against ../mcp/gp8_mcp_server.py
  python apply_catalog_patch.py --write         # apply (creates *.bak-catalog-v1-<ts>)
  python apply_catalog_patch.py --server PATH --write
  python apply_catalog_patch.py --server PATH --check   # exit 0 only if already applied
"""
from __future__ import annotations

import argparse
import difflib
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SERVER = os.path.abspath(os.path.join(HERE, "..", "..", "mcp", "gp8_mcp_server.py"))
MARK_BEGIN = "# >>> GP8_CATALOG_V1 >>>"
MARK_END = "# <<< GP8_CATALOG_V1 <<<"
EXPECTED_BLOCKS = 7

IMPORT_BLOCK = """\
# >>> GP8_CATALOG_V1 >>>
# Capability catalog v1 (task-45): SSOT registry + list/describe tools +
# verify_args preflight validation of gp8_apply_edits entries.
_catalog_dir = os.environ.get("GP8_CATALOG_DIR") or os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "catalog")
if _catalog_dir not in sys.path:
    sys.path.insert(0, _catalog_dir)
import gp8_catalog_mcp as _catalog_mcp
# <<< GP8_CATALOG_V1 <<<
"""

TOOLS_BLOCK = """\
# >>> GP8_CATALOG_V1 >>>
# Expose registry-backed catalog tools and drive the op enums from the SSOT registry.
TOOLS.extend(_catalog_mcp.CATALOG_TOOLS)
_catalog_mcp.sync_apply_edits_schema(TOOLS)
# <<< GP8_CATALOG_V1 <<<
"""

READONLY_BLOCK = """\
# >>> GP8_CATALOG_V1 >>>
_READONLY_TOOLS |= set(_catalog_mcp.CATALOG_TOOL_NAMES)
# <<< GP8_CATALOG_V1 <<<
"""

ALLOWED_BLOCK = """\
# >>> GP8_CATALOG_V1 >>>
_ALLOWED_ARGS.update(_catalog_mcp.CATALOG_ALLOWED_ARGS)
# <<< GP8_CATALOG_V1 <<<
"""

VALIDATE_CATALOG_BLOCK = """\
    # >>> GP8_CATALOG_V1 >>>
    if tool in _catalog_mcp.CATALOG_TOOL_NAMES:
        _catalog_err = _catalog_mcp.validate_tool_args(tool, out)
        if _catalog_err:
            raise RpcError(-32602, "Invalid params: " + _catalog_err)
    # <<< GP8_CATALOG_V1 <<<
"""

APPLY_PREFLIGHT_BLOCK = """\
    # >>> GP8_CATALOG_V1 >>>
    if tool == "gp8_apply_edits":
        try:
            _catalog_mcp.validate_apply_edits_request_or_raise(out)
        except _catalog_mcp.CatalogValidationError as _catalog_ce:
            raise RpcError(-32602, "Invalid params: " + _catalog_ce.message) from None
        cmd, legacy_used = _build_apply_edits_args(out)
    # <<< GP8_CATALOG_V1 <<<
"""

TOOL_CALL_BLOCK = """\
    # >>> GP8_CATALOG_V1 >>>
    if name in _catalog_mcp.CATALOG_TOOL_NAMES:
        _catalog_args = _validate_arguments(name, args)
        _catalog_payload = _catalog_mcp.call_catalog_tool(name, _catalog_args)
        return _tool_content(_catalog_payload, _catalog_payload.get("ok") is False)
    # <<< GP8_CATALOG_V1 <<<
"""


class PatchError(Exception):
    pass


def _insert_before(text, anchor, block, what):
    idx = text.find(anchor)
    if idx < 0:
        raise PatchError("%s: anchor not found: %r" % (what, anchor[:60]))
    if text.find(anchor, idx + 1) >= 0:
        raise PatchError("%s: anchor is not unique: %r" % (what, anchor[:60]))
    return text[:idx] + block + text[idx:]


def _insert_after_block_end(text, start_anchor, block, what):
    idx = text.find(start_anchor)
    if idx < 0:
        raise PatchError("%s: start anchor not found: %r" % (what, start_anchor))
    end = text.find("\n}\n", idx)
    if end < 0:
        raise PatchError("%s: closing brace not found after %r" % (what, start_anchor))
    end += len("\n}\n")
    return text[:end] + block + text[end:]


def transform(text):
    """Return (new_text, applied_steps). Raises PatchError on missing anchors."""
    count = text.count(MARK_BEGIN)
    if count:
        if count == EXPECTED_BLOCKS and text.count(MARK_END) == EXPECTED_BLOCKS:
            return text, ["already-applied (%d blocks)" % count]
        raise PatchError("partial catalog patch detected (%d begin / %d end markers); fix manually"
                         % (count, text.count(MARK_END)))
    steps = []
    text = _insert_before(
        text,
        "from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer\n",
        IMPORT_BLOCK,
        "import block")
    steps.append("import 块")
    text = _insert_before(text, "# Read-only tools keep readOnlyHint=true",
                          TOOLS_BLOCK + "\n", "TOOLS extend")
    steps.append("TOOLS.extend + schema sync")
    text = _insert_after_block_end(text, "_READONLY_TOOLS = {", READONLY_BLOCK,
                                   "READONLY update")
    steps.append("_READONLY_TOOLS update")
    text = _insert_after_block_end(text, "_ALLOWED_ARGS = {", ALLOWED_BLOCK,
                                   "ALLOWED_ARGS update")
    steps.append("_ALLOWED_ARGS update")
    text = _insert_before(text, '    if tool == "gp8_read_bars":',
                          VALIDATE_CATALOG_BLOCK, "catalog tool validation")
    steps.append("_validate_arguments catalog 工具校验")
    old = ('    if tool == "gp8_apply_edits":\n'
           '        cmd, legacy_used = _build_apply_edits_args(out)\n')
    if text.count(old) != 1:
        raise PatchError("apply_edits validation block anchor count=%d (expected 1)" % text.count(old))
    text = text.replace(old, APPLY_PREFLIGHT_BLOCK, 1)
    steps.append("gp8_apply_edits 目录预校验")
    text = _insert_before(text, '    if name not in _ALLOWED_ARGS:\n',
                          TOOL_CALL_BLOCK, "tool_call catalog dispatch")
    steps.append("tool_call catalog 分发")
    if text.count(MARK_BEGIN) != EXPECTED_BLOCKS:
        raise PatchError("internal error: produced %d marker blocks (expected %d)"
                         % (text.count(MARK_BEGIN), EXPECTED_BLOCKS))
    return text, steps


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Apply catalog v1 integration to gp8_mcp_server.py")
    ap.add_argument("--server", default=DEFAULT_SERVER)
    ap.add_argument("--write", action="store_true", help="write changes (default: dry-run)")
    ap.add_argument("--check", action="store_true", help="exit 0 only if already applied")
    args = ap.parse_args(argv)
    path = os.path.abspath(args.server)
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    if not os.path.isfile(path):
        print("server not found: %s" % path, file=sys.stderr)
        return 2
    with open(path, "r", encoding="utf-8") as fh:
        text = fh.read()
    if args.check:
        ok = text.count(MARK_BEGIN) == EXPECTED_BLOCKS and text.count(MARK_END) == EXPECTED_BLOCKS
        print("catalog patch applied: %s (%d/%d blocks)" % (ok, text.count(MARK_BEGIN), EXPECTED_BLOCKS))
        return 0 if ok else 1
    try:
        new_text, steps = transform(text)
    except PatchError as e:
        print("PATCH ERROR: %s" % e, file=sys.stderr)
        return 1
    print("steps: " + ", ".join(steps))
    if new_text == text:
        print("no changes needed: %s" % path)
        return 0
    diff = "".join(difflib.unified_diff(text.splitlines(True), new_text.splitlines(True),
                                        fromfile=path, tofile=path + ".patched"))
    if not args.write:
        print(diff)
        print("dry-run only; re-run with --write to apply", file=sys.stderr)
        return 0
    backup = "%s.bak-catalog-v1-%s" % (path, time.strftime("%Y%m%d-%H%M%S"))
    with open(backup, "w", encoding="utf-8", newline="") as fh:
        fh.write(text)
    tmp = path + ".tmp-catalog-v1"
    with open(tmp, "w", encoding="utf-8", newline="") as fh:
        fh.write(new_text)
    os.replace(tmp, path)
    print("applied to %s (backup: %s)" % (path, backup))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
