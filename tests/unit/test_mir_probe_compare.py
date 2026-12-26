#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline unit tests for mir_probe.py compare & compare-batch (missing/extra/truncation/cache)."""
from __future__ import annotations

import json
import math
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = REPO_ROOT / "skills" / "gp8-transcription" / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

try:
    import numpy as np
    import soundfile as sf
    import mir_probe
    HAS_MIR_DEPS = True
except Exception:
    HAS_MIR_DEPS = False


def _sine_bar(sr: int, bar_dur: float, freq: float, amp: float = 0.25) -> "np.ndarray":
    n = int(round(sr * bar_dur))
    t = np.arange(n, dtype=np.float32) / float(sr)
    return (amp * np.sin(2.0 * math.pi * freq * t)).astype(np.float32)


@unittest.skipUnless(HAS_MIR_DEPS, "optional MIR deps (librosa/soundfile/numpy) not installed in this Python")
class TestMirProbeCompare(unittest.TestCase):
    def setUp(self) -> None:
        self.sr = 22050
        self.bpm = 120.0
        self.bar_dur = 2.0  # 4 beats @ 120 BPM
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)

        bar1 = _sine_bar(self.sr, self.bar_dur, 440.0)
        bar2 = _sine_bar(self.sr, self.bar_dur, 554.37)
        silence = np.zeros(len(bar1), dtype=np.float32)

        self.ref_2bars = self.root / "ref_2bars.wav"
        sf.write(str(self.ref_2bars), np.concatenate([bar1, bar2]), self.sr)

        self.ref_bar1_only = self.root / "ref_bar1_only.wav"
        sf.write(str(self.ref_bar1_only), np.concatenate([bar1, silence]), self.sr)

        self.gp_exact = self.root / "gp_exact.wav"
        sf.write(str(self.gp_exact), np.concatenate([bar1, bar2]), self.sr)

        self.gp_missing_bar2 = self.root / "gp_missing_bar2.wav"
        sf.write(str(self.gp_missing_bar2), np.concatenate([bar1, silence]), self.sr)

        self.gp_truncated_bar2 = self.root / "gp_truncated_bar2.wav"
        sf.write(str(self.gp_truncated_bar2), bar1, self.sr)

    def tearDown(self) -> None:
        self.td.cleanup()

    def test_exact_match_passes(self) -> None:
        res = mir_probe.compare_pair(
            self.ref_2bars, self.gp_exact, bpm=self.bpm, bar_from=1, bar_to=2
        )
        self.assertTrue(res["passed"])
        self.assertEqual(res["flagged_bars"], [])
        self.assertEqual(res["missing_bars"], [])
        self.assertEqual(res["extra_bars"], [])
        self.assertEqual(res["truncated_bars"], [])
        self.assertGreater(res["active_mean_cqt"], 0.99)
        self.assertEqual(res["gp_coverage"], 1.0)

    def test_missing_bar_in_gp_is_flagged(self) -> None:
        res = mir_probe.compare_pair(
            self.ref_2bars, self.gp_missing_bar2, bpm=self.bpm, bar_from=1, bar_to=2
        )
        self.assertFalse(res["passed"])
        self.assertEqual(res["missing_bars"], [2])
        self.assertEqual([b["bar"] for b in res["flagged_bars"]], [2])
        self.assertEqual(res["flagged_bars"][0]["status"], "missing_in_gp")
        self.assertEqual(res["active_bars"], 2)
        self.assertLess(res["active_mean_cqt"], 0.6)

    def test_truncated_gp_wav_is_flagged(self) -> None:
        res = mir_probe.compare_pair(
            self.ref_2bars, self.gp_truncated_bar2, bpm=self.bpm, bar_from=1, bar_to=2
        )
        self.assertFalse(res["passed"])
        self.assertEqual(res["truncated_bars"], [2])
        self.assertEqual([b["bar"] for b in res["flagged_bars"]], [2])
        self.assertEqual(res["flagged_bars"][0]["status"], "truncated_in_gp")
        self.assertLess(res["gp_coverage"], 0.6)

    def test_extra_bar_in_gp_is_flagged(self) -> None:
        res = mir_probe.compare_pair(
            self.ref_bar1_only, self.gp_exact, bpm=self.bpm, bar_from=1, bar_to=2
        )
        self.assertFalse(res["passed"])
        self.assertEqual(res["extra_bars"], [2])
        self.assertEqual([b["bar"] for b in res["flagged_bars"]], [2])
        self.assertEqual(res["flagged_bars"][0]["status"], "extra_in_gp")

    def test_compare_batch_uses_cache_and_matches_single(self) -> None:
        manifest = self.root / "manifest.json"
        out_summary = self.root / "batch_summary.json"
        out_j1 = self.root / "j1.json"
        manifest.write_text(json.dumps({
            "jobs": [
                {"id": "exact1", "ref": str(self.ref_2bars), "gp_wav": str(self.gp_exact),
                 "bpm": self.bpm, "bar_from": 1, "bar_to": 2, "out": str(out_j1)},
                {"id": "exact2", "ref": str(self.ref_2bars), "gp_wav": str(self.gp_exact),
                 "bpm": self.bpm, "bar_from": 1, "bar_to": 2},
                {"id": "missing", "ref": str(self.ref_2bars), "gp_wav": str(self.gp_missing_bar2),
                 "bpm": self.bpm, "bar_from": 1, "bar_to": 2},
            ]
        }), encoding="utf-8")

        import argparse

        args = argparse.Namespace(
            manifest=str(manifest),
            cache_mb=32.0,
            out=str(out_summary),
        )
        rc = mir_probe.cmd_compare_batch(args)
        self.assertEqual(rc, 0)
        summary = json.loads(out_summary.read_text(encoding="utf-8"))
        self.assertEqual(summary["jobs"], 3)
        self.assertFalse(summary["all_passed"])
        self.assertGreater(summary["cache_hits"], 0)
        j1 = json.loads(out_j1.read_text(encoding="utf-8"))
        single = mir_probe.compare_pair(
            self.ref_2bars, self.gp_exact, bpm=self.bpm, bar_from=1, bar_to=2
        )
        self.assertEqual(j1["all_bars"], single["all_bars"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
