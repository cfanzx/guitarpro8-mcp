---
name: gp8-transcription
description: >-
  Official companion Guitar Pro 8 MCP (v0.24.1+) transcription, score auditing,
  and revision workflow. Covers read-only working copies & SHA256 checks, batch
  patch compilation with Undo checkpoints, single-track/bar-range headless WAV
  export, optional acoustic probing & CQT residual verification, and DAW A/B
  review.
---

# Guitar Pro 8 MCP — Companion Transcription & Score Audit Guide

> Language / 语言：[中文](SKILL.md) | **English**

This is the official companion skill for **Guitar Pro 8 MCP (`v0.24.1+`)**. It provides a reproducible, token-lean workflow for auditing/refining existing `.gp` scores and transcribing blank sections from scratch.

---

## 0. Core Safety & Protocol Rules (Always Apply)

1. **Never edit the original `.gp` file**:
   - Record the original file's SHA256, copy it to a working copy (e.g., `*-v2.gp`), and verify the original SHA256 is unchanged after saving.
2. **GP8 Process & Undo Stack Hygiene**:
   - If `GuitarPro.exe` is already running, reuse the active session via `gp8_get_score_summary` / `gp8_attach` rather than calling `gp8_open` again.
   - Monitor `undo_remaining` / `undo_low_warning` from `gp8_apply_edits`. Guitar Pro 8's native Undo stack caps at **69 steps**; run a `gp8_save` → `gp8_reopen` checkpoint every ~45 Undo steps.
   - After `gp8_reopen`, synchronize `newDocumentId`, `newRevision` (also mirrored as `new_revision`), and `workingCopyPath`.
3. **GP8 MCP Writing Pitfalls to Avoid**:
   - **Empty bars (0 beats)**: Use `structure_ops` with `create_beat` (not `insert_beat`) before writing notes.
   - **Pass-1 / Pass-2 split**: Write notes and rhythms in Pass 1; place techniques (`slide`, `tie`, `bend`, `hammer_on_pull_off`, `vibrato` with required `mode: "slight"|"wide"`, `palm_mute`, `let_ring`) in Pass 2 so target notes already exist.
   - **Cross-bar `tie`**: Isolate any `tie` where `to.bar != bar` into its own Pass-2 batch and expand `target_scope.bar_from` / `bar_to` to cover both bars.
   - **Stringed vs. non-stringed tracks**:
     - Stringed tracks (guitar/bass): prefer 1-based `stringNumber`;
     - Non-stringed tracks (piano/organ/vocals): use 0-based `string` (`stringCount - stringNumber`).
   - **Lyrics (`set_lyrics`)**: Only pass `{op, track, line, bar_offset, text}` (plus optional `visible`); never include `bar`. Use distinct `line` indices when writing later sections so earlier bars remain intact.
   - **RSE velocity trap**: Stray `FF` / `FFF` dynamics on bass or clean guitar can trigger GP8 RSE fret-buzz/slap noise layers, hurting acoustic match even when pitches are accurate.
   - **Drum MIDI hygiene**: Scan drum track XML to verify all notes fall within the intended kit MIDI map.

---

## 1. Recommended Agent Role Split (Model-Agnostic)

- **Coordinator / Executor (fast, lightweight model)**: Runs CLI scripts, audio probing, JSON slicing, `patch_compiler.py`, `gp8_apply_edits`, `gp8_export_wav`, and CQT residual comparisons. Keep each session focused on 30–50 bars.
- **Track Auditors (strong reasoning subagents, up to 3 in parallel)**: Grouped by instrument family (Vocals/Lyrics, Bass/Drums, Guitar/Keys). Receive only compact sliced evidence, write full reports and patch JSONs to scratch disk, and reply to the coordinator in ≤ 10 lines.

---

## 2. Mode A — Auditing & Refining an Existing Score (4-Step Funnel)

### Step 1: Single-Track WAV + Active-Bar CQT Triage (0 LLM Tokens)
1. Export isolated single-track, bar-range WAVs via `gp8_export_wav` (without mutating Score solo/mute):
   ```json
   {
     "document_id": "<doc_id>",
     "output_path": "<scratch>/audit_wav/track5_b1_47.wav",
     "bar_from": 1,
     "bar_to": 47,
     "track": 5,
     "overwrite": true,
     "ensure_parent": true
   }
   ```
   Verify `rms` is non-zero (or `0.0` for empty tracks).
2. Run per-bar CQT comparison against each reference stem:
   ```bash
   ${GP8_MIR_PYTHON:-python} <skill-dir>/scripts/mir_probe.py compare \
     --ref "<stem.wav>" --gp-wav "<scratch>/audit_wav/track5_b1_47.wav" \
     --bpm 120 --offset 0.0 --bar-from 1 --bar-to 47 --threshold 0.72 \
     --out "<scratch>/audit/cqt_track5.json"
   ```
   Compute mean and P10 CQT similarity **only over active (non-empty) bars**, and check XML hygiene (drum MIDI set, lyric line offsets, `FF/FFF` velocity spikes, duration overflows).

### Step 2: Targeted Acoustic Probe + Compact Slicing
1. Probe **only flagged bar ranges (±1 bar context)**:
   ```bash
   ${GP8_MIR_PYTHON:-python} <skill-dir>/scripts/mir_probe.py probe \
     --audio "<stem.wav>" --role guitar --bpm 120 --offset 0.0 \
     --bar-from 75 --bar-to 92 --f0 \
     --out "<scratch>/prescreen/guitar_b75_92.json"
   ```
   - Pass `--no-basic-pitch` for drums (optionally run a drum separator first).
   - **Overdriven Guitar / High-Density Solo Rule**: Source separation models often fragment distorted lead guitars and leak notes into the `other` stem. Always probe **the full song mix** and **`other` stem** alongside the guitar stem and cross-check all three.
2. Build compact `<100 KB` audit packets with `build_audit_slice.py` (reads exact 0-based beat indexes including rests directly from `.gp` XML):
   ```bash
   python <skill-dir>/scripts/build_audit_slice.py \
     --gp "<working_copy.gp>" --track 2 --bar-from 75 --bar-to 92 \
     --probe "<scratch>/prescreen/guitar_b75_92.json" \
     --out "<scratch>/prescreen/slice_t2_b75_92.json"
   ```
3. Dispatch up to 3 parallel track auditor subagents to generate `<group>_report.md` and `<group>_patches.json`.

### Step 3: Patch Compilation & Batched GP8 Writes
Compile and validate patches with `patch_compiler.py` (Python stdlib only):
```bash
python <skill-dir>/scripts/patch_compiler.py \
  --inputs "<scratch>/audit/vox_patches.json" "<scratch>/audit/rhythm_patches.json" "<scratch>/audit/harmony_patches.json" \
  --out "<scratch>/audit/compiled_plan.json" \
  --bars-per-batch 8 --undo-checkpoint 45
```
- Optionally pass `--track-meta <track_meta.json>` to catch `stringNumber` misuse on non-stringed tracks before writing.
- Automatically filters `set_lyrics` fields, folds `add_note + dead_note`, and isolates cross-bar `tie` ops into dedicated Pass-2 batches.
- Execute the compiled `gp8_apply_edits` steps and `save_and_restart_gp8` checkpoints in order.

### Step 4: Before/After CQT Verification & Optional DAW A/B
1. Re-export modified tracks/ranges with `gp8_export_wav` and re-run `mir_probe.py compare` for a before/after CQT comparison table.
2. Save the working copy and assert the original `.gp` SHA256 is unchanged.
3. **Human Ear Boundary**: Automated probing + LLM auditing reliably solves **~80–85%** (structure, chords, bass groove, drums, vocals/lyrics, octave/ghost-note cleanup). For the final **10–15%** (heavily distorted vibrato/bends, live micro-timing feel), import single-track WAVs into a DAW for L/R panned A/B listening and manual polish.

---

## 3. Mode B — Transcribing Blank Sections from Scratch

When transcribing empty bars from scratch, work in 30–50 bar sections starting at **Step 2** (using `create_beat` in `structure_ops`), then run **Step 3** and **Step 4** to close the loop.
