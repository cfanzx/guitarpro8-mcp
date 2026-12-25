#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Track C live acceptance test: RSE soundbank list/switch + headless WAV export."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import struct
import subprocess
import tempfile
import time
import urllib.request
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
M25_ROOT = HERE.parents[1]
DEFAULT_URL = "http://127.0.0.1:53133/mcp"
DEFAULT_SAMPLE = Path(os.environ.get("GP8_SAMPLE_PATH", ""))
STOP_SCRIPT = M25_ROOT / "stop-m25.ps1"


def sha256(p: Path):
    return hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None


def gp8_pids():
    try:
        out = subprocess.check_output(
            ["powershell", "-NoProfile", "-Command",
             "@(Get-Process GuitarPro -ErrorAction SilentlyContinue | ForEach-Object { $_.Id }) -join ','"],
            text=True, timeout=20)
        return [int(x) for x in out.strip().split(",") if x.strip().isdigit()]
    except Exception:
        return []


class McpClient:
    def __init__(self, url: str, timeout: float = 240.0):
        self.url = url
        self.timeout = timeout
        self._id = 0

    def post(self, msg, timeout=None):
        body = json.dumps(msg, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            self.url, data=body, method="POST",
            headers={"Content-Type": "application/json",
                     "Accept": "application/json, text/event-stream"})
        with urllib.request.urlopen(req, timeout=timeout or self.timeout) as resp:
            raw = resp.read()
        return json.loads(raw.decode("utf-8")) if raw else {}

    def rpc(self, method: str, params=None, timeout=None):
        self._id += 1
        msg = {"jsonrpc": "2.0", "id": self._id, "method": method}
        if params is not None:
            msg["params"] = params
        resp = self.post(msg, timeout=timeout)
        if "error" in resp:
            raise RuntimeError(f"JSON-RPC error: {resp['error']}")
        return resp.get("result")

    def initialize(self):
        self.rpc("initialize", {
            "protocolVersion": "2025-06-18",
            "capabilities": {},
            "clientInfo": {"name": "gp8-track-c-live", "version": "1.0"},
        })
        try:
            self.post({"jsonrpc": "2.0", "method": "notifications/initialized"})
        except Exception:
            pass

    def call(self, name: str, args=None):
        r = self.rpc("tools/call", {"name": name, "arguments": args or {}})
        content = r.get("content") or []
        text = content[0].get("text", "") if content else ""
        try:
            payload = json.loads(text) if text else {}
        except ValueError:
            payload = {"raw": text}
        return bool(r.get("isError")), payload


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default=DEFAULT_URL)
    ap.add_argument("--sample", default=str(DEFAULT_SAMPLE))
    args = ap.parse_args()

    sample = Path(args.sample)
    sample_hash_before = sha256(sample)
    if gp8_pids():
        print("FAIL: GuitarPro already running:", gp8_pids())
        return 2

    c = McpClient(args.url)
    c.initialize()
    results = []

    def check(name: str, ok: bool, detail: str = ""):
        results.append((name, ok, detail))
        print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f" :: {detail}" if detail else ""))

    pid = None
    tmp_wav = Path(tempfile.gettempdir()) / f"gp8_track_c_test_{os.getpid()}.wav"
    tmp_sub_dir = Path(tempfile.gettempdir()) / f"gp8_track_c_sub_{os.getpid()}"
    tmp_sub_wav = tmp_sub_dir / "nested" / "track2_b1_b2.wav"
    try:
        err, op = c.call("gp8_open", {"path": str(sample)})
        if err or not op.get("ok"):
            check("open_sample", False, str(op))
            return 1
        doc_id = op["documentId"]
        pid = op.get("pid")
        check("open_sample", True, f"pid={pid} doc={doc_id}")

        # 1. List installed piano soundbanks
        err_sb, sb = c.call("gp8_list_soundbanks", {"query": "piano", "installed_only": True, "limit": 50})
        patches = sb.get("soundbanks") or []
        check("list_soundbanks_piano", (not err_sb) and sb.get("ok") is True and len(patches) > 0,
              f"total={sb.get('total')} matched={sb.get('matched')} sample={[p['id'] for p in patches[:3]]}")

        # 2. Switch Acoustic Piano track (T2) sound to another installed piano patch, then undo
        if len(patches) >= 1:
            target_patch = patches[-1]["id"]
            err_sw, sw = c.call("gp8_set_track_sound", {
                "document_id": doc_id, "track": 2, "sound": 0, "patch_id": target_patch,
            })
            ok_sw = (not err_sw) and sw.get("ok") is True and sw.get("patchIdAfter") == target_patch
            check("set_track_sound_piano", ok_sw,
                  f"before={sw.get('patchIdBefore')} after={sw.get('patchIdAfter')} err={sw.get('error')} detail={sw.get('detail')}")
            if ok_sw and sw.get("patchIdBefore") != sw.get("patchIdAfter"):
                err_u, ur = c.call("gp8_undo", {"document_id": doc_id, "steps": 1})
                check("set_track_sound_undo", (not err_u) and ur.get("ok") is True, str(ur.get("error")))

        # 3. Headless WAV export (5 seconds)
        if tmp_wav.exists():
            tmp_wav.unlink()
        err_w, wr = c.call("gp8_export_wav", {
            "document_id": doc_id, "output_path": str(tmp_wav),
            "metronome": False, "countdown": False, "max_seconds": 5, "overwrite": True,
        })
        ok_w = (not err_w) and wr.get("ok") is True and tmp_wav.is_file()
        wdetail = f"err={wr.get('error')} detail={wr.get('detail')} frames={wr.get('frames')} bytes={wr.get('bytes')} sounding={wr.get('soundingLengthInFrames')}"
        if ok_w:
            with wave.open(str(tmp_wav), "rb") as wf:
                nch = wf.getnchannels()
                fr = wf.getframerate()
                nf = wf.getnframes()
                raw = wf.readframes(min(nf, fr * 5))
            samples = struct.unpack(f"<{len(raw)//2}h", raw) if raw else ()
            rms = math.sqrt(sum(s * s for s in samples) / max(1, len(samples))) / 32768.0 if samples else 0.0
            ok_w = (nch == 2 and fr == 44100 and nf > 0 and rms > 1e-5)
            wdetail = f"ch={nch} sr={fr} frames={nf} rms={rms:.5f} sounding={wr.get('soundingLengthInFrames')}"
        check("export_wav_headless", ok_w, wdetail)

        # 4. Headless WAV export with bar_from/bar_to + single track + ensure_parent
        err_r, wr2 = c.call("gp8_export_wav", {
            "document_id": doc_id, "output_path": str(tmp_sub_wav),
            "bar_from": 1, "bar_to": 2, "track": 2,
            "metronome": False, "countdown": False, "max_seconds": 30,
            "overwrite": True, "ensure_parent": True,
        })
        ok_r = (
            (not err_r)
            and wr2.get("ok") is True
            and tmp_sub_wav.is_file()
            and wr2.get("barRange") == [1, 2]
            and wr2.get("track") == 2
            and isinstance(wr2.get("rms"), (int, float))
        )
        rdetail = (
            f"err={wr2.get('error')} barRange={wr2.get('barRange')} "
            f"track={wr2.get('track')} rms={wr2.get('rms')} dur={wr2.get('durationSeconds')}"
        )
        if ok_r:
            with wave.open(str(tmp_sub_wav), "rb") as wf2:
                ok_r = (wf2.getnchannels() == 2 and wf2.getframerate() == 44100 and wf2.getnframes() > 0)
        check("export_wav_range_single_track", ok_r, rdetail)

    finally:
        for fp in (tmp_wav, tmp_sub_wav):
            if fp.exists():
                try:
                    fp.unlink()
                except Exception:
                    pass
        if tmp_sub_dir.exists():
            import shutil
            shutil.rmtree(tmp_sub_dir, ignore_errors=True)
        if pid:
            subprocess.run(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(STOP_SCRIPT),
                 "-ProcessId", str(pid)],
                check=False,
            )
            time.sleep(1)

    sample_hash_after = sha256(sample)
    check("sample_unmodified", sample_hash_before == sample_hash_after)
    check("no_stray_gp8", not gp8_pids(), f"pids={gp8_pids()}")

    passed = sum(1 for _, ok, _ in results if ok)
    total = len(results)
    print(f"\nSUMMARY: {passed}/{total} passed")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
