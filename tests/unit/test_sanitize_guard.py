#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline sanitize regression guard: ensures no personal paths or secrets enter tracked files."""
from __future__ import annotations

import os
import re
import subprocess
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

TEXT_EXTS = {
    ".py", ".cpp", ".h", ".inl", ".c", ".hpp", ".md", ".txt", ".json",
    ".ps1", ".bat", ".cmd", ".sh", ".yml", ".yaml", ".toml", ".ini", ".cfg",
    ".gitignore",
}

# Patterns that must never appear in tracked repository files.
# Placeholder forms like <user>, <DRIVE>, example, your_user are allowed.
FORBIDDEN_PATTERNS = [
    ("windows_user_path", re.compile(
        r"[A-Za-z]:[\\/]{1,2}Users[\\/]{1,2}(?!<user>|example|your[_-]?user|Public|Default)[A-Za-z0-9._-]+",
        re.IGNORECASE,
    )),
    ("macos_user_path", re.compile(
        r"/Users/(?!<user>|example|your[_-]?user|Shared)[A-Za-z0-9._-]+",
    )),
    ("hardcoded_local_tools_path", re.compile(
        r"[D-Zd-z]:[\\/]{1,2}(?:Tools|User|sauce|Download)[\\/]{1,2}",
    )),
    ("api_key_token", re.compile(
        r"\b(?:sk-[A-Za-z0-9]{20,}|ghp_[A-Za-z0-9]{20,}|AIza[0-9A-Za-z_-]{30,})\b",
    )),
]

FORBIDDEN_TRACKED_FILENAMES = (
    re.compile(r"^HANDOFF-.*\.md$", re.IGNORECASE),
    re.compile(r"^RELEASE-HANDOFF-.*\.md$", re.IGNORECASE),
)


def _list_tracked_files() -> list[Path]:
    try:
        out = subprocess.check_output(
            ["git", "ls-files", "-z"],
            cwd=str(REPO_ROOT),
            stderr=subprocess.DEVNULL,
        )
        rels = [p for p in out.decode("utf-8", errors="replace").split("\0") if p]
        return [REPO_ROOT / r for r in rels]
    except Exception:
        return []


class TestSanitizeGuard(unittest.TestCase):
    def test_no_handoff_files_tracked(self):
        tracked = _list_tracked_files()
        self.assertGreater(len(tracked), 0, "git ls-files returned no tracked files")
        bad = []
        for p in tracked:
            name = p.name
            for pat in FORBIDDEN_TRACKED_FILENAMES:
                if pat.match(name):
                    bad.append(str(p.relative_to(REPO_ROOT)))
        self.assertEqual(bad, [], f"Local handoff files must not be tracked: {bad}")

    def test_no_personal_paths_or_secrets_in_tracked_text_files(self):
        tracked = _list_tracked_files()
        self.assertGreater(len(tracked), 0, "git ls-files returned no tracked files")
        cur_user = os.environ.get("USERNAME") or os.environ.get("USER") or ""
        user_re = (
            re.compile(r"\b" + re.escape(cur_user) + r"\b", re.IGNORECASE)
            if len(cur_user) >= 4 else None
        )
        hits = []
        for p in tracked:
            if not p.is_file():
                continue
            if p.suffix.lower() not in TEXT_EXTS and p.name not in (".gitignore",):
                continue
            if p.resolve() == Path(__file__).resolve():
                continue
            try:
                text = p.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue
            rel = str(p.relative_to(REPO_ROOT))
            for label, pat in FORBIDDEN_PATTERNS:
                m = pat.search(text)
                if m:
                    hits.append(f"{rel}: [{label}] {m.group(0)!r}")
            if user_re is not None:
                m = user_re.search(text)
                if m:
                    hits.append(f"{rel}: [local_username] matched")
        self.assertEqual(hits, [], "Sanitize guard found forbidden patterns:\n  " + "\n  ".join(hits))


if __name__ == "__main__":
    unittest.main()
