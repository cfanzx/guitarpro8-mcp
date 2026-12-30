# Guitar Pro 8 MCP — Code Map & Token-Lean Dev Guide

> Purpose: Give new development sessions instant line-level navigation into the largest files (`Gp8HandM25.cpp`, `gp8_snapshot_diff.inl`, `gp8_tool_schemas.py`, `capabilities.registry.json`) so agents locate targets in 1 step instead of paging through thousands of lines.

---

## 1. Repository Layout & Line Counts

| Path | Lines | Role |
| :--- | ---: | :--- |
| `src/Gp8HandM25.cpp` | 11,768 | Native DLL core: pipe server, JSON parser, `apply_edits` planner/executor/verifier, undo/redo, backup, native `score_summary` compact/lint |
| `src/slices/gp8_snapshot_diff.inl` | 3,773 | Snapshot capture (`rev3`, partial snapshot) and post-write diff verification |
| `src/slices/gp8_mix_rse.inl` | 1,137 | Mixer faders, multi-sound effects, `mix_state`/`mixRevision`, RSE soundbank listing/switch, WAV export |
| `src/slices/gp8_ui_window.inl` | 1,055 | Window/UI helpers, dialogs, stylesheet readback, headless export hooks |
| `src/slices/gp8_rva_8_1_5_31.h` | 563 | GP 8.1.5.31 x64 unified RVA table (`kDllVersion = "m25-0.19.3"`) |
| `src/slices/gp8_documents.inl` | 359 | Multi-tab document enumeration, native tab switching, no-modal close (`QPointer` fast check) |
| `src/slices/gp8_save_undo.inl` | 291 | Composite `doc_state` (`lite`/`mix`/`tabs`/`compact`) and `save` (`clear_undo`/`compact`) |
| `src/slices/gp8_stylesheet.inl` | 196 | Live 5-field stylesheet editing, `emitStyleSheetChanged` redraw/dirty, no-op fast path |
| `mcp/gp8_tool_schemas.py` | 2,185 | JSON Schema definitions for all 39 MCP tools + `compact_tool_schema` (`core` 13.2 KB) |
| `mcp/gp8_handlers_score.py` | 2,097 | Score read/write/edit/structure MCP handlers, composite IPC & legacy DLL fallback |
| `mcp/gp8_transport.py` | 888 | Named-pipe client, protocol framing, retries, Win32 zombie process inspection (`v0.24.3`) |
| `mcp/gp8_lifecycle.py` | 730 | Working-copy isolation, single-window tab open/reopen/attach, adaptive backoff polling |
| `mcp/gp8_handlers_mix_ui.py` | 379 | Mixer, RSE soundbank, stylesheet, WAV export, UI MCP tool handlers (`doc_state lite` guard) |
| `mcp/gp8_mcp_server.py` | 112 | MCP server entrypoint (`v0.24.3`) |
| `scripts/common-launch.ps1` | 38 | Shared detached CIM `Win32_Process.Create` launcher helper |
| `catalog/capabilities.registry.json` | 10,944 | Capability registry (`70 implemented / 0 planned`; query via Python, never page-read) |
| `catalog/amoverloud-effects-catalog.json` | 12,050 | Effects catalog (query via Python, never page-read) |

---

## 2. `src/Gp8HandM25.cpp` Section Index

Jump directly to the target line range (`StartLine` / `EndLine`) instead of reading from line 1:

| Line Range | Section |
| :--- | :--- |
| `L1–L94` | Includes, globals, `#include "slices/gp8_rva_8_1_5_31.h"` |
| `L95–L260` | Logging & string/JSON helpers |
| `L261–L560` | Raw memory access helpers |
| `L561–L935` | Qt/score helpers, document views, document identity, track names |
| `L936–L1323` | M2.5 read helpers & MasterTrack automations (Tempo / SyncPoint / Sound) |
| `L1324–L1455` | `#include "slices/gp8_snapshot_diff.inl"` + GUI thread dispatch |
| `L1419–L1578` | JSON command parsing |
| `L1579–L2311` | M2 write wrappers: lyrics (`L1697`), chords (`L1718`), techniques (`L1876`), structure (`L1949`), notation effects (`L2014`), Track B techniques & patterns (`L2041`), drums/pitched new-note (`L2107`), Step 1 helpers (`L2238`) |
| `L2312–L2783` | Cursor isolation (`L2312`) & selection (`L2586`) |
| `L2784–L3126` | M2.5 SEH macro self-heal |
| `L3127–L4372` | `apply_edits` request parsing & validation (Batch 2-B1/B2/B3 at `L3218–L3260`) |
| `L4373–L4506` | Backup creation |
| `L4507–L6894` | `apply_edits` execution path: bar-level ops (`L6163`), tempo (`L6239`), lyrics (`L6285`), chord/unset_chord (`L6342`/`L6426`), accent (`L6539`) |
| `L6895–L8560` | Track B planning & execution + chord/tie verification |
| `L8561–L9404` | Post-write verification (bar fields, accent, tempo, lyrics, snapshots) |
| `L9405–L9990` | Undo / redo / state / backup handlers |
| `L9991–L10316` | F17 version gate (`L9991`) & M3a document state (`L10143`) |
| `L10366–L10375` | `#include "slices/gp8_documents.inl"`, `gp8_mix_rse.inl`, `gp8_save_undo.inl`, `gp8_stylesheet.inl`, `gp8_ui_window.inl` |
| `L10376–L11049` | `score_summary` native `compact` / `lint` & legacy test helpers |
| `L11050–L11768` | Command router (`L11050`), named-pipe worker loop, `DllMain` (`L11725`) |

---

## 3. Quiet Verification Commands

Run offline checks first (fast, zero GP8 process), then live regressions only when touching C++ or MCP handlers:

```powershell
# Offline unit & catalog checks (all 5 suites)
python catalog/check_catalog.py
python -m unittest discover -s catalog -p "test_*.py" -q
python -m unittest discover -s tests/unit -p "test_*.py" -q

# Live GP8 regressions (run individually when iterating)
python tests/regression-track-a/test_track_a_live.py
python tests/regression-track-b/test_track_b_live.py
python tests/regression-track-c/test_track_c_live.py
```

---

## 4. Token-Lean Development Rules (Learned from Sessions 1–3)

1. **One fixed model per dev session (no Orchestrator)** — keep a single Medium model (e.g., Neon Medium or Helium High) for the whole coding session to hold 95%+ Prompt Cache hit rate; open a fresh session with a short HANDOFF if you need a heavier model for design.
2. **Keep sessions under 150k–200k tokens** — split by Track / Milestone (one HANDOFF per Milestone) or run `/compact` before context snowballs past 200k.
3. **Never page-read >1,000-line files** — use this map or `grep`/`ctx_execute` to locate exact line numbers, then read only 60–120 lines around the target.
4. **Query large JSONs and logs via Python (`ctx_execute`)** — never call `read_file` on `capabilities.registry.json` (10.8k lines), `amoverloud-effects-catalog.json` (12k lines), or `logs/hand-log-*.txt`.
5. **Batch independent tool calls** — group unrelated reads/checks into parallel tool calls in one turn to minimize context resends.
