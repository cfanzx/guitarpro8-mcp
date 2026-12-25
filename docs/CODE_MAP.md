# Guitar Pro 8 MCP — Code Map & Token-Lean Dev Guide

> Purpose: Give new development sessions instant line-level navigation into the largest files (`Gp8HandM25.cpp`, `gp8_snapshot_diff.inl`, `gp8_tool_schemas.py`, `capabilities.registry.json`) so agents locate targets in 1 step instead of paging through thousands of lines.

---

## 1. Repository Layout & Line Counts

| Path | Lines | Role |
| :--- | ---: | :--- |
| `src/Gp8HandM25.cpp` | 11,431 | Native DLL core: pipe server, JSON parser, `apply_edits` planner/executor/verifier, undo/redo, backup |
| `src/slices/gp8_snapshot_diff.inl` | 3,609 | Snapshot capture (`rev3`) and post-write diff verification |
| `src/slices/gp8_ui_window.inl` | 1,052 | Window/UI helpers, dialogs, headless export hooks |
| `src/slices/gp8_mix_rse.inl` | 765 | Mixer faders, RSE soundbank listing, track sound switching, WAV export |
| `src/slices/gp8_rva_8_1_5_31.h` | 518 | GP 8.1.5.31 x64 RVA table and runtime path helpers |
| `mcp/gp8_tool_schemas.py` | 1,945 | JSON Schema definitions for all 38 MCP tools |
| `mcp/gp8_handlers_score.py` | 1,516 | Score read/write/edit/structure MCP tool handlers |
| `mcp/gp8_transport.py` | 750 | Named-pipe client, protocol framing, retries |
| `mcp/gp8_handlers_mix_ui.py` | 303 | Mixer, RSE soundbank, WAV export, UI MCP tool handlers |
| `mcp/gp8_lifecycle.py` | 294 | GP8 launch/attach/restart/clean-shutdown lifecycle |
| `mcp/gp8_mcp_server.py` | 105 | MCP server entrypoint (`v0.24.0`) |
| `catalog/capabilities.registry.json` | 10,884 | Capability registry (`69 implemented / 0 planned`; query via Python, never page-read) |
| `catalog/amoverloud-effects-catalog.json` | 12,050 | Effects catalog (query via Python, never page-read) |

---

## 2. `src/Gp8HandM25.cpp` Section Index

Jump directly to the target line range (`StartLine` / `EndLine`) instead of reading from line 1:

| Line Range | Section |
| :--- | :--- |
| `L1–L80` | Includes, globals, `#include "slices/gp8_rva_8_1_5_31.h"` |
| `L82–L253` | Logging & string/JSON helpers |
| `L254–L550` | Raw memory access helpers |
| `L551–L923` | Qt/score helpers, document views, document identity, track names |
| `L924–L1287` | M2.5 read helpers & MasterTrack automations (Tempo / SyncPoint / Sound) |
| `L1288–L1418` | `#include "slices/gp8_snapshot_diff.inl"` + GUI thread dispatch |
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
| `L10317–L11076` | `#include "slices/gp8_mix_rse.inl"` & `#include "slices/gp8_ui_window.inl"` |
| `L11077–L11431` | Named-pipe server (`L11077`), worker loop (`L11320`), DLL entry (`L11384`) |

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
