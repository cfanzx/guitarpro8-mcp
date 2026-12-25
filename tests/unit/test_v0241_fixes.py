#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline unit tests for v0.24.1 improvements (revision dual-key & export_wav ensure_parent)."""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "mcp"))

import gp8_mcp_server as srv  # noqa: E402
import gp8_transport as transport  # noqa: E402


class TestV0241Fixes(unittest.TestCase):
    def test_post_process_mirrors_new_revision_and_newRevision(self):
        p1 = transport.post_process_pipe_payload(
            "gp8_apply_edits", {"ok": True, "new_revision": "rev3:abc"}, {}, 1234
        )
        self.assertEqual(p1["new_revision"], "rev3:abc")
        self.assertEqual(p1["newRevision"], "rev3:abc")

        p2 = transport.post_process_pipe_payload(
            "gp8_reopen", {"ok": True, "newRevision": "rev3:def"}, {}, 1234
        )
        self.assertEqual(p2["newRevision"], "rev3:def")
        self.assertEqual(p2["new_revision"], "rev3:def")

    def test_export_wav_ensure_parent_false_rejects_missing_dir(self):
        with tempfile.TemporaryDirectory() as td:
            missing = os.path.join(td, "no_such_dir", "out.wav")
            with mock.patch.object(srv, "_resolve_pid", return_value=9999):
                res = srv.tool_call("gp8_export_wav", {
                    "document_id": "doc1",
                    "output_path": missing,
                    "ensure_parent": False,
                })
            self.assertTrue(res["isError"])
            payload = json.loads(res["content"][0]["text"])
            self.assertEqual(payload["error"], "parent_dir_not_found")
            self.assertFalse(os.path.isdir(os.path.dirname(missing)))

    def test_export_wav_ensure_parent_default_true_creates_dir(self):
        with tempfile.TemporaryDirectory() as td:
            nested = os.path.join(td, "a", "b", "out.wav")
            with mock.patch.object(srv, "_resolve_pid", return_value=9999), \
                 mock.patch.object(srv, "pipe_call", return_value={"ok": True, "frames": 100}) as mpipe:
                res = srv.tool_call("gp8_export_wav", {
                    "document_id": "doc1",
                    "output_path": nested,
                    "bar_from": 1,
                    "bar_to": 2,
                    "track": 0,
                    "overwrite": True,
                })
            self.assertFalse(res["isError"])
            self.assertTrue(os.path.isdir(os.path.dirname(nested)))
            self.assertTrue(mpipe.called)
            cmd = mpipe.call_args[0][1]
            self.assertTrue(cmd.startswith("export_wav doc1 "))
            self.assertTrue(cmd.endswith(" 1 2 0"))

    def test_patch_compiler_lyrics_track_meta_and_cross_bar_tie(self):
        skill_scripts = REPO_ROOT / "skills" / "gp8-transcription" / "scripts"
        sys.path.insert(0, str(skill_scripts))
        import patch_compiler as pc  # noqa: E402

        with tempfile.TemporaryDirectory() as td:
            td_p = Path(td)
            p_file = td_p / "p.json"
            p_file.write_text(json.dumps({
                "patches": [
                    {
                        "id": "L1", "track": 7, "bar": 10,
                        "ops": [{"op": "set_lyrics", "line": 1, "bar_offset": 10, "text": "la la", "beat": 0}],
                    },
                    {
                        "id": "T1", "track": 5, "bar": 78,
                        "ops": [
                            {"op": "set_fret", "beat": 0, "stringNumber": 4, "fret": 2},
                            {"op": "tie", "beat": 8, "stringNumber": 4, "to": {"bar": 79, "beat": 0}},
                        ],
                    },
                ]
            }), encoding="utf-8")
            meta_file = td_p / "meta.json"
            meta_file.write_text(json.dumps({"tracks": [
                {"index": 5, "isStringed": True},
                {"index": 7, "isStringed": False},
            ]}), encoding="utf-8")

            plan = pc.compile_plan([p_file], track_meta_path=meta_file)
            self.assertEqual(plan["summary"]["isolated_cross_bar_ties"], 1)
            lyrics_batch = [s for s in plan["steps"] if s.get("track") == 7][0]
            le = lyrics_batch["payload"]["edits"][0]
            self.assertNotIn("bar", le)
            self.assertNotIn("beat", le)
            self.assertEqual(le["op"], "set_lyrics")

            tie_batch = [s for s in plan["steps"] if s.get("pass") == "pass2_cross_bar_tie"][0]
            self.assertEqual(tie_batch["bar_range"], [78, 79])
            self.assertEqual(len(tie_batch["payload"]["edits"]), 1)

            # Non-stringed track using stringNumber must fail validation
            bad_file = td_p / "bad.json"
            bad_file.write_text(json.dumps({
                "patches": [{"id": "B1", "track": 7, "bar": 1, "ops": [{"op": "add_note", "beat": 0, "stringNumber": 1, "fret": 0}]}]
            }), encoding="utf-8")
            with self.assertRaises(ValueError) as ctx:
                pc.compile_plan([bad_file], track_meta_path=meta_file)
            self.assertIn("non-stringed", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
