# Personal Workflow Showcase: Multi-Track Transcription with GP8 MCP, Local Audio Models & DAW

> Language / 语言：[中文](WORKFLOW_SHOWCASE.md) | **English**  
> **Disclaimer**: This document is a **personal workflow showcase** shared by the author for community inspiration and is **not part of the core GP8 MCP product**. The core product is the GP8 MCP server, native DLL, and the portable companion skill in [`skills/gp8-transcription/`](../skills/gp8-transcription/SKILL.en.md).

---

## 1. Why Combine Local Audio Models + LLMs + GP8 MCP + DAW?

In real-world multi-track band transcription, single-tool approaches hit clear limits:
- **LLMs on raw audio or naive MIDI**: Either blow up token budgets or lose continuous expressive details (bends, slides, palm mutes, harmonics, stem bleed);
- **Standalone separation/transcription models**: Frequently fragment distorted guitar solos, leak lead notes into the `other` stem, and cannot output playable Guitar Pro fingerings (≤ 4-fret hand spans).

Tested across two full audit rounds on a fast (~132 BPM) 9-track J-Rock arrangement (98 bars), chaining **local GPU acoustic probing (0 LLM tokens)**, **multi-role LLM auditing**, **GP8 MCP headless single-track WAV export**, and **DAW L/R A/B listening** cut token usage by 80%+ while maintaining high musical accuracy.

---

## 2. Architecture & Data Flow

```text
Reference Audio Stems (+ Full Mix)
        │
        ▼
[1. Local GPU MIR Layer — 0 LLM Tokens]
  • Source / Drum separation (BS-RoFormer / DrumSep)
  • Polyphonic note & pitch-bend candidates (Spotify Basic Pitch)
  • 10 ms continuous F0 pitch/bend contours (torchfcpe)
  • 16th-note RMS / Onset / Spectral Centroid / Decay / Mid-Side ratio (librosa)
  • Optional word-level lyric alignment (faster-whisper)
        │  Compact <100 KB sliced JSON packets (flagged bars ±1 context only)
        ▼
[2. Multi-Role LLM Layer]
  • Coordinator (fast/lightweight model): CLI, probing, slicing, patch compilation, MCP writes, WAV export
  • Track Auditors (up to 3 strong reasoning subagents in parallel):
      - Vocals & Lyrics Auditor
      - Bass & Drums Auditor
      - Guitar & Keys Auditor
        │  Auditors output gp8-compact-patches-1.0 (-60%–83% output tokens), compiled via patch_compiler.py
        ▼
[3. GP8 MCP Layer — v0.24.3 (Single-Window Tabs + Native Compact + Partial Snapshot)]
  • Launch with --compact-schema --toolset core (~13.2 KB / ~3.3k tokens menu; all 39 tools callable)
  • Single-window tabs (new_tab=true), gp8_save(clear_undo=true) to reset the 69-step stack without restarting, include_lint checks & live gp8_set_stylesheet
  • Formal gp8_batch_runner.py execution (response_mode="compact" ~250 tokens, 2.5 ms partial snapshot, stop-on-first-error)
  • 1–3s isolated single-track / bar-range headless WAV export (gp8_export_wav)
        │  Single-process cached batch CQT comparison (mir_probe.py compare-batch, ~6× faster, flags missing/extra/truncated bars)
        ▼
[4. Human Ear + DAW A/B Layer — Final 10–15%]
  • Load reference stem (Pan L) vs. GP8 exported WAV (Pan R) in a DAW (e.g., Cakewalk Sonar)
  • Use markers / selection ranges or NeuralNote v2 VST3 for interactive final polish
```

---

## 3. Key Field Lessons & Honest Boundaries

1. **Funnel Triage Beats Full-Song Dumping**:
   - Export single-track WAVs via `gp8_export_wav(bar_from, bar_to, track)` and run `mir_probe.py compare-batch` (~6× faster with bounded CQT cache) **only over active (non-empty) bars** to flag weak, missing, extra, or truncated bars.
   - Probe only flagged ranges (±1 bar context) with `mir_probe.py probe-batch` (single-process GPU model reuse), pack `<100 KB` slices (`build_audit_slice.py`) with exact 0-based `.gp` XML beat indexes, have auditors emit `gp8-compact-patches-1.0`, and execute via `patch_compiler.py` + `gp8_batch_runner.py`.
2. **Overdriven Guitar Solos Need 3-Way Cross-Probing**:
   - In a 16-bar distorted solo test, the guitar stem yielded 38 F0 contours, while the **full mix** recovered **62 contours (+63%)** and **29 contours** had leaked into the `other` stem. Always cross-check guitar stem + full mix + `other` stem on distorted solos.
3. **GP8 RSE Velocity Noise Trap**:
   - Two bass bars with 100% accurate pitches scored poorly on CQT because stray `FF` dynamics triggered GP8's aggressive fret-buzz/slap RSE sample layer. Normalizing them to `MF` boosted single-bar CQT similarity by **`+0.10` to `+0.175`**.
4. **Realistic AI vs. Human Ear Split**:
   - **AI + MIR reliably delivers ~80–85%**: structure, chords, bass groove & velocity cleanup, drum kit mapping & fills, vocal/harmony coverage & lyric alignment, octave/ghost-note fixes.
   - **The final 10–15% belongs to human ears + DAW**: heavily distorted vibrato/bend nuances and live drummer micro-timing (30–40 ms push/pull). Switching to L/R panned DAW A/B listening is far faster than forcing pure AI loops.

---

## 4. Open-Source Projects & Acknowledgments

This personal workflow builds on outstanding open-source audio, MIR, and music tools. None of these third-party projects are bundled in this repository; please install them from their official repositories and follow their respective licenses:

| Open-Source Project | Role in Workflow | Upstream Repository / Credit |
| :--- | :--- | :--- |
| **Basic Pitch** (Spotify) | Lightweight polyphonic audio-to-MIDI note & pitch-bend candidate extraction | [spotify/basic-pitch](https://github.com/spotify/basic-pitch) |
| **torchfcpe** | Fast, high-resolution 10 ms continuous F0 pitch contour extraction | [CNChTu/FCPE](https://github.com/CNChTu/FCPE) (`torchfcpe`) |
| **librosa** | CQT spectral similarity, onset strength, spectral centroid, and audio DSP | [librosa/librosa](https://github.com/librosa/librosa) |
| **python-audio-separator** | CLI wrapper for BS-RoFormer source separation and DrumSep drum-kit splitting | [nomadkaraoke/python-audio-separator](https://github.com/nomadkaraoke/python-audio-separator) |
| **faster-whisper** | Fast CTranslate2-based Whisper inference for word-level lyric alignment | [SYSTRAN/faster-whisper](https://github.com/SYSTRAN/faster-whisper) |
| **NeuralNote** | Free, open-source VST3/AU audio-to-MIDI plugin for interactive DAW refinement | [DamRsn/NeuralNote](https://github.com/DamRsn/NeuralNote) |
| **PyTorch** & **ONNX Runtime** | GPU/CPU inference backends for local MIR models | [pytorch/pytorch](https://github.com/pytorch/pytorch) / [microsoft/onnxruntime](https://github.com/microsoft/onnxruntime) |

Warm thanks to all authors and maintainers behind these projects for making high-precision local music analysis accessible to creators!
