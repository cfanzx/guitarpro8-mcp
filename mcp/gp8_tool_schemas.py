#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_tool_schemas.py - 39 MCP tool declarations, instructions and op/key maps.

Single source for SERVER_INSTRUCTIONS, TOOLS (annotated), _ALLOWED_ARGS and the
gp8_apply_edits write-op whitelist / parameter-key maps. gp8_apply_edits' prose was
compacted in slimming step 2 while every op enum, type/range constraint and danger
hint is retained (full per-op docs live in the capability catalog).
"""
from __future__ import annotations

import copy
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_CATALOG_DIR = os.environ.get("GP8_CATALOG_DIR") or os.path.join(os.path.dirname(_HERE), "catalog")
if _CATALOG_DIR not in sys.path:
    sys.path.insert(0, _CATALOG_DIR)
import gp8_catalog as _catalog
import gp8_catalog_mcp as _catalog_mcp
import gp8_effects_catalog as _effects_catalog


SERVER_INSTRUCTIONS = (
    "Guitar Pro 8 in-process handler (Gp8HandM25.dll m25-0.19.3; 39 tools, "
    "70 implemented capabilities). Use compact=true for smaller replies where supported. "
    "Working copies protect original .gp files. "
    "F17 version gate locks GuitarPro.exe 8.1.5.31 + GPCore.dll hash (exeHashMatched diagnostic). "
    "Indexing: 1-based global bars, 1-based staff/voice, 0-based beat/note indices; "
    "use 1-based stringNumber on stringed tracks and 0-based string on piano/vocal/drums. "
    "Revision: rev3 (fnv1a64-semantic-v3) includes hidden beat/note/bar fields and tempoAutomations; "
    "gp8_apply_edits requires document_id + expected_revision + request_id and verifies fail-closed. "
    "Use gp8_list_capabilities/gp8_describe_capability for full op schemas (including "
    "set_repeat, set_accent, set_chord, unset_chord, set_lyrics, techniques, patterns) and "
    "gp8_list_effects/gp8_describe_effect for AMOverloud parameters. "
    "Undo limit is 69 steps (watch undo_remaining/undo_low_warning). "
    "gp8_save(clear_undo=true) clears undo and redo history after a verified save without reopening. "
    "gp8_export_wav supports optional bar_from/bar_to range, isolated single-track export, and ensure_parent=true. "
    "unsupportedFields lists only articulations/articulationNames/elementNames/dirty/dynamicName/"
    "velocityCurves/tempoPositionUnits/lastUserSelection. Empty voices require structure_ops create_beat first."
)


# v1 indexes capabilities[] exclusively as gp8_apply_edits ops. Keep standalone
# tools in workflow_tools and expose them to MCP discovery without adding an op.
_WORKFLOW_CAPABILITIES = {c["id"]: c for c in _catalog.load_registry()["workflow_tools"]
                          if c.get("implemented") is True}
_STYLESHEET_SPEC = _WORKFLOW_CAPABILITIES["set_stylesheet"]
_STYLESHEET_PARAMS = {p["name"]: p for p in _STYLESHEET_SPEC["params"]}
# This list is ordered by the native set_stylesheet pipe contract.
_STYLESHEET_FIELDS = {key: tuple(_STYLESHEET_PARAMS[key]["enum"])
                      for key in _STYLESHEET_SPEC["param_constraints"][0]["fields"]}


# Base tools (compact prose; op enums driven by catalog below)
TOOLS = [{'name': 'gp8_get_score_summary',
  'description': 'Read the current Guitar Pro 8 score summary as JSON: documentId, semantic rev3 revision, title, file '
                 'path, globalBarCount (1-based global bars, e.g. 99), track list (name, staffCount, staffBarCounts, '
                 'beat/note counts), totals, conventions and unsupportedFields '
                 '(articulations/articulationNames/elementNames/dirty/dynamicName/velocityCurves/tempoPositionUnits/lastUserSelection). '
                 'Read-only. Global context: tempoOk/tempoDetail/tempoAutomations (read-only Tempo automation probe; '
                 'no tempoValue/tempoManager calls), sections, barDurationMismatch{count,issues[]}, and masterBars[] '
                 'with per-bar '
                 '{bar,tripletFeel,timeSignature{numerator,denominator,text,isTernary,quarterCountNum,quarterCountDen,quarterCount},keySignature{accidentalCount,isMajor,mode,transposeAsSharps,transposeAs,text},section{present,letter,text},tempo,tempoChangesInBar,hasAnacrusis,hasFermata,hasFreeTime,flagsOk}. '
                 'tempo is the value effective at bar start; tempoChangesInBar lists changes with barIndex==bar-1. '
                 'Rev3 now includes bar context + tempo automations, so older M3a rev3 values are stale. Use '
                 'documentId and revision with gp8_get_changes to detect unsaved user edits.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'Optional documentId guard; fails with '
                                                                'document_id_mismatch if the active document differs.'},
                                 'include_lint': {'type': 'boolean', 'default': False,
                                                  'description': 'Check title, durations, pickup, final fermata and section labels before compaction.'},
                                 'compact': {'type': 'boolean',
                                             'description': 'Return compact summary (~1.5-3 KB): replaces per-bar '
                                                            'masterBars with masterBarChanges, slims tracks, drops '
                                                            'conventions/unsupportedFields. Default false.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_read_bars',
  'description': 'Read bars from the current Guitar Pro 8 score as JSON. track_ids are 0-based track indices (from '
                 'gp8_get_score_summary; omit or empty = all tracks); bar_from/bar_to are inclusive 1-based global '
                 'bars. Returns, per selected track/staff/bar, 4 voice slots (1-based) with beats (0-based index) and '
                 "each beat's placeholder/rest/freeText/rhythm/rhythmRaw/dots/tuplet/duration and notes(midi, string, "
                 'stringIndex, stringNumber, fret, tieOrigin, tieDestination); bar-level '
                 'tripletFeel/tripletFeelRaw/tripletFeelPresent; every beat also has dynamicRaw/ottaviaRaw/soundIndex '
                 '(numeric) and legatoOrigin/legatoDestination/dead/deadSlapped, and every note '
                 'velocity/relativeVelocity/accidental/instrumentArticulation/elementIndex/palmMuted/dead '
                 '(elementIndex is derived from instrumentArticulation on drum tracks, null elsewhere); summary has '
                 "normalized_side_effects and per-track stringed/stringCount/tunings. 'string' is the GPIF 0-based "
                 'string index; stringNumber is 1-based on stringed tracks and null on piano/vocal/drums. Global '
                 'context is returned too: top-level tempoAutomations/sections/tempoOk/tempoDetail, and each bar row '
                 'has tempo, tempoChangesInBar, '
                 'timeSignature{numerator,denominator,text,isTernary,quarterCountNum,quarterCountDen,quarterCount}, '
                 'keySignature{accidentalCount,isMajor,mode,transposeAsSharps,transposeAs,text}, '
                 'section{present,letter,text}, hasAnacrusis, hasFreeTime, flagsOk, '
                 'barDurationMismatch{mismatch,exempt,voices[]} (exact rational compare; freeTime exempt; anacrusis '
                 'may be shorter than theory). tempo is the value effective at bar start; tempoAutomations come from a '
                 'read-only automation probe (no tempoValue/tempoManager). Not included: lyrics, chords, '
                 'dynamic/velocity names, articulationName/elementName (only numeric '
                 'instrumentArticulation/elementIndex are read), cursor selection (read it via gp8_get_cursor_state, '
                 'which now exposes cursorPosition and selection; that tool also returns nextInsert* values). Hidden '
                 'fields '
                 '(dynamicRaw/ottaviaRaw/soundIndex/legato/dead/velocity/relativeVelocity/accidental/instrumentArticulation/elementIndex/palmMuted) '
                 'ARE part of the rev3 revision hash (rev3-*); writes verify them fail-closed and the response reports '
                 'hidden_fields_in_revision:true.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'track_ids': {'type': 'array',
                                               'items': {'type': 'integer', 'minimum': 0},
                                               'maxItems': 64,
                                               'description': '0-based track indices. Omit or [] for all tracks.'},
                                 'bar_from': {'type': 'integer',
                                              'minimum': 1,
                                              'description': 'First 1-based global bar (inclusive).'},
                                 'bar_to': {'type': 'integer',
                                            'minimum': 1,
                                            'description': 'Last 1-based global bar (inclusive).'},
                                 'document_id': {'type': 'string',
                                                 'description': 'Optional documentId guard from gp8_get_score_summary; '
                                                                'if given and the active document differs the call '
                                                                'fails with document_id_mismatch.'},
                                 'fields': {'type': 'array',
                                            'items': {'type': 'string',
                                                      'enum': ['meta', 'rhythm', 'notes', 'techniques', 'chords',
                                                               'effects', 'duration_check']},
                                            'description': 'Optional section projection filter; omit for all sections.'},
                                 'omit_defaults': {'type': 'boolean',
                                                   'description': 'Strip default false/0/null/empty fields, non-present '
                                                                  'voices, legacy string alias, and top-level '
                                                                  'conventions/unsupportedFields. Default false.'}},
                  'required': ['bar_from', 'bar_to'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_get_changes',
  'description': 'Semantic diff of the current Guitar Pro 8 score against a previously recorded revision (snapshots '
                 'are recorded by earlier gp8_get_score_summary / gp8_read_bars calls). Returns changes with type, '
                 'field, location {track,staff,bar,voice,beat,note} and old/new values: note_field_changed for '
                 'midi/string/fret/tieOrigin/tieDestination, beat_field_changed for '
                 'freeText/rest/rhythm/dots/tuplet/duration, bar_field_changed for '
                 'tripletFeel/timeSignature/keySignature/section/hasAnacrusis/hasFreeTime, plus documentScope '
                 'tempoAutomations change entries. Fails with a structured error (revision_not_recorded, '
                 'document_id_mismatch, revision_compute_failed) instead of returning empty changes on failure.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'},
                                 'since_revision': {'type': 'string',
                                                    'description': 'Revision returned by an earlier summary/read_bars '
                                                                   'call.'}},
                  'required': ['document_id', 'since_revision'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_ping',
  'description': 'Ping the Guitar Pro 8 in-process handler (Gp8HandM25.dll) over the named pipe '
                 '\\\\.\\pipe\\gp8_hand_<pid>. Returns JSON with pid, dllVersion and guiReady.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID. Default: auto-discover the single '
                                                        'running GuitarPro.exe process.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_list_windows',
  'description': 'List the top-level Qt widgets of the running Guitar Pro 8 as JSON: class, objectName, ptr, title, '
                 'visible, minimized, geometry [x,y,w,h]. Returns all QApplication::topLevelWidgets().',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_dump_actions',
  'description': 'Dump all QAction objects from the running Qt app (objectName, text, shortcut, enabled, visible, '
                 'checkable, hierarchy) to logs/actions-runtime.json; read-only diagnostics. Returns count/path/bytes.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_dump_tree',
  'description': 'Dump the QObject/QWidget tree of Guitar Pro 8 top-level widgets as JSON (class, objectName, widget '
                 'fields, children). Depth 0..8, default 2; values outside 0..8 are clamped.',
  'inputSchema': {'type': 'object',
                  'properties': {'depth': {'type': 'integer',
                                           'minimum': 0,
                                           'maximum': 8,
                                           'default': 2,
                                           'description': 'Tree depth to descend from each top-level widget (0..8, '
                                                          'default 2).'},
                                 'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_status',
  'description': 'Report GuitarPro.exe processes, window and pipe status, possible zombies and ping if reachable. '
                 'No process is terminated.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID to inspect; default lists all.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_stack_state',
  'description': 'Read the CommandStack counters of the active Guitar Pro 8 document: documentId, undoCount, '
                 'redoCount, maximumUndo, undoAvailable, redoAvailable, macroDepth, stackSuspectBefore/After. A '
                 'macroDepth of 0 with stackSuspect=false is required before writes; reading this tool with '
                 'macroDepth==0 clears a stackSuspect gate left by an SEH recovery. Read-only.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_get_cursor_state',
  'description': "Read the active document's ScoreCursor next-insert template RAW values and the current cursor "
                 'position/selection as JSON: nextInsertRhythm{rhythm,rhythmRaw,dots,tuplet,duration}, '
                 'nextInsertDynamicRaw (Impl+0x60 raw; 0 = automatic sentinel), nextInsertOttaviaRaw (Impl+0x64), '
                 'nextInsertSoundRaw (Impl+0x68 fallback), nextInsertSoundEffective (selection-dependent getter '
                 'value), selectionRestored=false. Also returns '
                 'cursorPosition{valid,track(0-based),staff(1-based),bar(1-based),voice(1-based),beat(0-based),trackValid,barValid,beatValid,noteValid} '
                 'and '
                 'selection{valid,base,extent,lower,upper,selectionModes,isMultiSelection,isMultiVoice,isMultiTrack,isMultiBar,isSingleBeat,isPlaceholder,hasAnyBeat,isFullRange,isSorted,note(null)}. '
                 'selection is read-only GP8-native state (base=anchor, extent=focus, lower/upper normalized; note is '
                 'always null). Raw nextInsert fields are read directly from the ScoreCursor Impl (no getter side '
                 'effects); the dynamic getter is NOT called here because it normalizes raw 0. gp8_apply_edits '
                 'captures these raw values, forces deterministic defaults (dynamic=MF 9, ottavia=0, sound fallback=0) '
                 'for the write path, then restores the raw user values; response.cursor reports '
                 'before/after_writes/after_restore and effective sound before/after. User selection is not restored '
                 '(createBeat/SetStringedNote move it natively). Read-only.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'Optional active document id; when provided it must '
                                                                'match the active document or the call returns '
                                                                'document_id_mismatch.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_version_gate',
  'description': "Read the DLL's F17 version/hash gate state: versionGateOk, expectedVersion (8.1.5.31), "
                 'exePath/exeVersion/exeSha256, gpcorePath/gpcoreSha256, detail. When the gate fails the DLL refuses '
                 'all non-diagnostic commands with error version_mismatch (zero writes). Read-only diagnostic.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_get_document_state',
  'description': 'Read active document state, optionally with mixer settings and open tabs. '
                 'Returns documentId, isDirty, openedFilePath, saveFilePath, revision, mixRevision, undoCount and maximumUndo.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'Optional expected documentId; mismatch returns '
                                                                'document_id_mismatch.'},
                                 'include_mix': {'type': 'boolean', 'default': False,
                                                 'description': 'Include mixer state in mix.'},
                                 'track': {'type': 'integer', 'minimum': 0,
                                           'description': 'Optional 0-based track filter for include_mix=true.'},
                                 'include_tabs': {'type': 'boolean', 'default': False,
                                                  'description': 'Include open documents and active tab in tabs.'},
                                 'compact': {'type': 'boolean', 'default': False,
                                             'description': 'Omit DLL metadata and note. Drop saveFilePath only when it matches '
                                                            'openedFilePath. Compact requested tabs and mix. Explicit '
                                                            'mix_compact=false keeps full mix parameters.'},
                                 'mix_compact': {'type': 'boolean', 'default': False,
                                                 'description': 'With include_mix=true, replace effect params with paramCount. '
                                                                'If omitted, follow compact.'}},
                  'if': {'anyOf': [{'required': ['track']},
                                   {'required': ['mix_compact'], 'properties': {'mix_compact': {'const': True}}}]},
                  'then': {'required': ['include_mix'], 'properties': {'include_mix': {'const': True}}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_apply_edits',
  'description': 'Guarded write to the current Guitar Pro 8 score. CONTENT ONLY (no structure_ops): all edits are '
                 'validated against the current snapshot BEFORE any write (validation error => zero writes); '
                 "undo_policy='single_macro' runs all edits in ONE macro (1 gp8_undo reverts the batch). "
                 "STRUCTURE+CONTENT (structure_ops present; undo_policy='two_phase' or 'two_phase_waves'): structure "
                 'ops run first (two_phase: each op = 1 undo step; two_phase_waves: wave k = k-th op of every target, '
                 '1 undo step per wave), then edits are validated against the post-structure snapshot and run as ONE '
                 'macro; any failure rolls back already-applied structure steps (rolled_back_steps, zero net writes). '
                 'STRUCTURE ops (structure_ops[]): create_beat {track,staff,bar,voice,beat (0-based insertion index '
                 '== beatCount appends), rhythm: whole|half|quarter|eighth|16th|32nd|64th|128th, dots? 0..3}; '
                 'remove_beat {...,beat}; add_bars {index (0 appends), count 1..64}; remove_bars {first,last, must '
                 'leave >=1 bar, requires full_file backup}; set_tempo {bpm 10..500, unit? 0..5 default 2=Quarter, '
                 'label? <=15 ASCII} (global MasterTrack bar0/pos0 only, not per-bar); set_time_signature '
                 '{bar_from,bar_to, numerator 1..64, denominator power-of-two 1..64} (GP8 expands to contiguous '
                 'same-old-time bars; changedBarsOutsideRange + warning); set_key_signature {bar_from,bar_to, '
                 'accidental_count -7..7, is_major, transpose_as_sharps? default true} (exact range; placeholder side '
                 'effect documented); set_section {bar, letter?, text?, present? default true; false clears}; '
                 'set_anacrusis {enabled: boolean} sets the score pickup flag. '
                 'Document/bar ops are global (all tracks), structure-only (no edits[]; cannot mix '
                 'create_beat/remove_beat in the same request); beat indexes refer to the state after previous '
                 'structure_ops. CONTENT ops (47, edits[]; indexes refer to the FINAL post-structure beat list): '
                 'set_fret, set_note, add_note, delete_note, replace_note, set_rhythm, set_dots, add_drum, add_midi, '
                 'bend, slide, hammer_on_pull_off, palm_mute, dead_note, tie, let_ring, tapping_right, tapping_left, '
                 'ornament, vibrato, pick_stroke, golpe, fadding, wah, slashed, timer, slap, pop, wide_vibrato, '
                 'beat_legato, pick_scrape, arpeggio, brush, rasgueado, set_dynamic, set_free_text, grace_notes, '
                 'set_tuplet_group, set_repeat, set_alternate_endings, set_direction, set_accent, set_triplet_feel, '
                 'set_tempo_automation, set_lyrics, set_chord, unset_chord. Key guards: protect is fail-closed '
                 "(non-empty => unsupported_parameter, zero writes); old 'string' is 0-based GPIF stringIndex (prefer "
                 '1-based stringNumber on stringed tracks; on non-stringed tracks like piano/vocal/organ use 0-based '
                 "'string'); cross-bar tie should be placed in its own Pass-2 batch; add_drum/add_midi require an "
                 'existing target Beat (use structure_ops '
                 'create_beat first; same-beat drum element duplicate => drum_element_duplicate); '
                 'set_fret/set_note/tie/hammer_on_pull_off/etc have the per-op constraints in the inputSchema and '
                 'catalog; set_chord is voice 1 only and NEVER clears existing notes (overwrite_notes=true rejected); '
                 'on an EMPTY/rest beat a non-empty diagram + show_diagram=true lets GP8 auto-generate notes; frets '
                 'are relative -1/0..5 (>5 rejected); set_lyrics line 0..4; set_repeat end=true needs count>=2; '
                 'set_direction rejects 19; set_tempo_automation keeps all non-Tempo automation and refuses deleting '
                 'the last Tempo point; typed set_chord uses Chord::Type 0..28. Readback/errors: '
                 'applied_count/noop_count/undo steps/new_revision+newRevision/changes/warnings. For exact per-op fields, enums, '
                 'examples and quirks use gp8_list_capabilities / gp8_describe_capability (e.g. '
                 "gp8_describe_capability capability_id='set_chord').",
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'},
                                 'expected_revision': {'type': 'string',
                                                       'description': 'Revision from gp8_get_score_summary/read_bars; '
                                                                      'must still be current.'},
                                 'target_scope': {'type': 'object',
                                                  'properties': {'tracks': {'description': 'Array of 0-based track '
                                                                                           'indices, or the string '
                                                                                           "'all'. Empty arrays are "
                                                                                           'rejected; omit the field '
                                                                                           "for 'all'.",
                                                                            'oneOf': [{'type': 'array',
                                                                                       'items': {'type': 'integer',
                                                                                                 'minimum': 0},
                                                                                       'minItems': 1,
                                                                                       'maxItems': 64},
                                                                                      {'type': 'string',
                                                                                       'enum': ['all']}]},
                                                                 'bar_from': {'type': 'integer',
                                                                              'minimum': 1,
                                                                              'description': 'First 1-based global bar '
                                                                                             '(inclusive).'},
                                                                 'bar_to': {'type': 'integer',
                                                                            'minimum': 1,
                                                                            'description': 'Last 1-based global bar '
                                                                                           '(inclusive).'},
                                                                 'staffs': {'description': 'Array of 1-based staff '
                                                                                           "numbers, or 'all'. Empty "
                                                                                           'arrays are rejected.',
                                                                            'oneOf': [{'type': 'array',
                                                                                       'items': {'type': 'integer',
                                                                                                 'minimum': 1},
                                                                                       'minItems': 1,
                                                                                       'maxItems': 16},
                                                                                      {'type': 'string',
                                                                                       'enum': ['all']}]},
                                                                 'voices': {'description': 'Array of 1-based voice '
                                                                                           "numbers (1..4), or 'all'. "
                                                                                           'Empty arrays are rejected.',
                                                                            'oneOf': [{'type': 'array',
                                                                                       'items': {'type': 'integer',
                                                                                                 'minimum': 1,
                                                                                                 'maximum': 4},
                                                                                       'minItems': 1,
                                                                                       'maxItems': 4},
                                                                                      {'type': 'string',
                                                                                       'enum': ['all']}]}},
                                                  'required': ['bar_from', 'bar_to'],
                                                  'additionalProperties': False},
                                 'request_id': {'type': 'string',
                                                'description': 'Idempotency key (non-empty, no whitespace, <=128 '
                                                               'chars).'},
                                 'undo_policy': {'type': 'string',
                                                 'enum': ['single_macro', 'two_phase', 'two_phase_waves'],
                                                 'description': 'single_macro: content edits in one macro (must be '
                                                                'used when structure_ops is absent/empty). two_phase: '
                                                                'structure ops commit individually (one undo step per '
                                                                'op), then content edits in one macro. '
                                                                'two_phase_waves: structure ops are grouped into '
                                                                'cross-bar waves (wave k = k-th op of each bar, never '
                                                                'a same-bar dependency inside one macro) and each wave '
                                                                'is one macro/undo step; full 59-note plan with the '
                                                                'sequence-aligned planner is 3 waves + content = 4 '
                                                                'steps. Other values are rejected.'},
                                 'protect': {'type': 'object',
                                             'description': 'NOT supported (fail-closed): omit it or pass {}. Any '
                                                            'non-empty value is rejected with error '
                                                            'unsupported_parameter and zero writes.'},
                                 'response_mode': {'type': 'string',
                                                   'enum': ['full', 'compact'],
                                                   'description': "Response verbosity: 'full' (default) or 'compact' "
                                                                  '(on ok=true keeps revision/undo/backup/warnings/'
                                                                  'counts and drops diff/readback/edit_results).'},
                                 'structure_ops': {'type': 'array',
                                                   'maxItems': 200,
                                                   'description': 'Optional ordered structure_ops: beat-level '
                                                                  'create_beat/remove_beat, or document/bar ops '
                                                                  'add_bars/remove_bars/set_tempo/set_time_signature/set_key_signature/set_section/set_anacrusis. '
                                                                  'Each committed as its own command with a model '
                                                                  "re-read; requires undo_policy='two_phase' or "
                                                                  "'two_phase_waves'. Document/bar ops are global (all "
                                                                  'tracks), structure-only (no edits[]; no '
                                                                  'create_beat/remove_beat mixed). Beat indexes refer '
                                                                  'to state after all previous structure_ops.',
                                                   'items': {'type': 'object',
                                                             'properties': {'op': {'type': 'string',
                                                                                   'enum': ['create_beat',
                                                                                            'remove_beat',
                                                                                            'add_bars',
                                                                                            'remove_bars',
                                                                                            'set_tempo',
                                                                                            'set_time_signature',
                                                                                            'set_key_signature',
                                                                                            'set_section'],
                                                                                   'description': 'Beat ops '
                                                                                                  'create_beat/remove_beat; '
                                                                                                  'document/bar ops '
                                                                                                  'add_bars/remove_bars/set_tempo/set_time_signature/set_key_signature; '
                                                                                                  "'seh' and 'sleep' "
                                                                                                  'are TEST-BUILD-ONLY '
                                                                                                  'triggers. The '
                                                                                                  'production DLL '
                                                                                                  'rejects test-only '
                                                                                                  'ops with zero '
                                                                                                  'writes.'},
                                                                            'index': {'type': 'integer',
                                                                                      'minimum': 0,
                                                                                      'maximum': 1000000,
                                                                                      'description': 'For add_bars: '
                                                                                                     '0-based '
                                                                                                     'insertion index '
                                                                                                     'in MasterBars '
                                                                                                     '(masterBarCount '
                                                                                                     'appends).'},
                                                                            'count': {'type': 'integer',
                                                                                      'minimum': 1,
                                                                                      'maximum': 64,
                                                                                      'description': 'For add_bars: '
                                                                                                     'number of empty '
                                                                                                     'bars to insert.'},
                                                                            'first': {'type': 'integer',
                                                                                      'minimum': 1,
                                                                                      'maximum': 1000000,
                                                                                      'description': 'For remove_bars: '
                                                                                                     '1-based first '
                                                                                                     'bar '
                                                                                                     '(inclusive).'},
                                                                            'last': {'type': 'integer',
                                                                                     'minimum': 1,
                                                                                     'maximum': 1000000,
                                                                                     'description': 'For remove_bars: '
                                                                                                    '1-based last bar '
                                                                                                    '(inclusive).'},
                                                                            'bpm': {'type': 'number',
                                                                                    'minimum': 10,
                                                                                    'maximum': 500,
                                                                                    'description': 'For set_tempo: '
                                                                                                   'global MasterTrack '
                                                                                                   'tempo value '
                                                                                                   '(10..500).'},
                                                                            'unit': {'type': 'integer',
                                                                                     'minimum': 0,
                                                                                     'maximum': 5,
                                                                                     'description': 'For set_tempo: '
                                                                                                    'TempoUnit '
                                                                                                    '0=None,1=Eighth,2=Quarter(default),3=QuarterDotted,4=Half,5=HalfDotted.'},
                                                                            'label': {'type': 'string',
                                                                                      'description': 'For set_tempo: '
                                                                                                     'optional label '
                                                                                                     '<=15 printable '
                                                                                                     'ASCII chars, no '
                                                                                                     'comma/semicolon/pipe.'},
                                                                            'bar_from': {'type': 'integer',
                                                                                         'minimum': 1,
                                                                                         'maximum': 1000000,
                                                                                         'description': 'For '
                                                                                                        'set_time_signature/set_key_signature: '
                                                                                                        '1-based first '
                                                                                                        'bar '
                                                                                                        '(inclusive).'},
                                                                            'bar_to': {'type': 'integer',
                                                                                       'minimum': 1,
                                                                                       'maximum': 1000000,
                                                                                       'description': 'For '
                                                                                                      'set_time_signature/set_key_signature: '
                                                                                                      '1-based last '
                                                                                                      'bar '
                                                                                                      '(inclusive).'},
                                                                            'numerator': {'type': 'integer',
                                                                                          'minimum': 1,
                                                                                          'maximum': 64,
                                                                                          'description': 'For '
                                                                                                         'set_time_signature: '
                                                                                                         'numerator '
                                                                                                         '1..64.'},
                                                                            'denominator': {'type': 'integer',
                                                                                            'minimum': 1,
                                                                                            'maximum': 64,
                                                                                            'description': 'For '
                                                                                                           'set_time_signature: '
                                                                                                           'denominator '
                                                                                                           'power of '
                                                                                                           'two '
                                                                                                           '1..64.'},
                                                                            'accidental_count': {'type': 'integer',
                                                                                                 'minimum': -7,
                                                                                                 'maximum': 7,
                                                                                                 'description': 'For '
                                                                                                                'set_key_signature: '
                                                                                                                '-7..7 '
                                                                                                                '(negative=flats, '
                                                                                                                'positive=sharps).'},
                                                                            'is_major': {'type': 'boolean',
                                                                                         'description': 'For '
                                                                                                        'set_key_signature: '
                                                                                                        'true=Major, '
                                                                                                        'false=Minor.'},
                                                                            'transpose_as_sharps': {'type': 'boolean',
                                                                                                    'description': 'For '
                                                                                                                   'set_key_signature: '
                                                                                                                   'true=Sharps '
                                                                                                                   '(default), '
                                                                                                                   'false=Flats.'},
                                                                            'letter': {'type': 'string',
                                                                                       'description': 'For '
                                                                                                      'set_section: '
                                                                                                      'MasterBar '
                                                                                                      'Section letter '
                                                                                                      "(UTF-8; '' "
                                                                                                      'allowed).'},
                                                                            'text': {'type': 'string',
                                                                                     'description': 'For set_section: '
                                                                                                    'MasterBar Section '
                                                                                                    'text/name (UTF-8; '
                                                                                                    "'' allowed)."},
                                                                            'present': {'type': 'boolean',
                                                                                        'description': 'For '
                                                                                                       'set_section: '
                                                                                                       'default true; '
                                                                                                       'false clears '
                                                                                                       'the Section '
                                                                                                       '(hasSection=false).'},
                                                                            'track': {'type': 'integer', 'minimum': 0},
                                                                            'staff': {'type': 'integer', 'minimum': 1},
                                                                            'bar': {'type': 'integer', 'minimum': 1},
                                                                            'voice': {'type': 'integer',
                                                                                      'minimum': 1,
                                                                                      'maximum': 4},
                                                                            'beat': {'type': 'integer', 'minimum': 0},
                                                                            'rhythm': {'type': 'string',
                                                                                       'enum': ['long',
                                                                                                'dwhole',
                                                                                                'whole',
                                                                                                'half',
                                                                                                'quarter',
                                                                                                'eighth',
                                                                                                '16th',
                                                                                                '32nd',
                                                                                                '64th',
                                                                                                '128th',
                                                                                                '256th'],
                                                                                       'description': 'Required for '
                                                                                                      'create_beat: '
                                                                                                      'NoteValue of '
                                                                                                      'the new beat.'},
                                                                            'dots': {'type': 'integer',
                                                                                     'minimum': 0,
                                                                                     'maximum': 3,
                                                                                     'description': 'Optional for '
                                                                                                    'create_beat '
                                                                                                    '(default 0).'}},
                                                             'required': ['op'],
                                                             'additionalProperties': False}},
                                 'edits': {'type': 'array',
                                           'minItems': 1,
                                           'maxItems': 500,
                                           'description': 'Content edits executed in ONE macro after any '
                                                          'structure_ops. Required unless structure_ops is provided '
                                                          '(structure-only requests use structure_ops without edits).',
                                           'items': {'type': 'object',
                                                     'properties': {'op': {'type': 'string',
                                                                           'enum': ['set_fret',
                                                                                    'set_note',
                                                                                    'add_note',
                                                                                    'delete_note',
                                                                                    'replace_note',
                                                                                    'set_rhythm',
                                                                                    'set_dots',
                                                                                    'add_drum',
                                                                                    'delete_drum',
                                                                                    'clear_beat',
                                                                                    'add_midi',
                                                                                    'bend',
                                                                                    'slide',
                                                                                    'hammer_on_pull_off',
                                                                                    'palm_mute',
                                                                                    'dead_note',
                                                                                    'tie',
                                                                                    'let_ring',
                                                                                    'tapping_right',
                                                                                    'tapping_left',
                                                                                    'ornament',
                                                                                    'vibrato',
                                                                                    'pick_stroke',
                                                                                    'golpe',
                                                                                    'fadding',
                                                                                    'wah',
                                                                                    'slashed',
                                                                                    'timer',
                                                                                    'slap',
                                                                                    'pop',
                                                                                    'wide_vibrato',
                                                                                    'beat_legato',
                                                                                    'pick_scrape',
                                                                                    'arpeggio',
                                                                                    'brush',
                                                                                    'rasgueado',
                                                                                    'harmonic',
                                                                                    'tremolo_picking',
                                                                                    'trill',
                                                                                    'whammy',
                                                                                    'dead_slapped',
                                                                                    'pick_stroke_pattern',
                                                                                    'pick_stroke_default_pattern',
                                                                                    'arpeggio_pattern',
                                                                                    'brush_pattern',
                                                                                    'golpe_pattern',
                                                                                    'wah_pattern',
                                                                                    'bass_attack_pattern',
                                                                                    'set_dynamic',
                                                                                    'set_free_text',
                                                                                    'grace_notes',
                                                                                    'set_tuplet_group',
                                                                                    'set_repeat',
                                                                                    'set_alternate_endings',
                                                                                    'set_direction',
                                                                                    'set_accent',
                                                                                    'set_triplet_feel',
                                                                                    'set_tempo_automation',
                                                                                    'set_lyrics',
                                                                                    'set_chord',
                                                                                    'unset_chord'],
                                                                           'description': 'See tool description. '
                                                                                          'add_drum/add_midi require '
                                                                                          'an existing Beat; '
                                                                                          "'seh'/'seh_after_end' are "
                                                                                          'TEST-BUILD-ONLY triggers '
                                                                                          '(production DLL rejects '
                                                                                          'them with zero writes).'},
                                                                    'track': {'type': 'integer', 'minimum': 0},
                                                                    'staff': {'type': 'integer', 'minimum': 1},
                                                                    'bar': {'type': 'integer', 'minimum': 1},
                                                                    'voice': {'type': 'integer',
                                                                              'minimum': 1,
                                                                              'maximum': 4},
                                                                    'beat': {'type': 'integer', 'minimum': 0},
                                                                    'note': {'type': 'integer', 'minimum': 0},
                                                                    'stringNumber': {'type': 'integer',
                                                                                     'minimum': 1,
                                                                                     'description': 'Preferred on '
                                                                                                    'stringed tracks: '
                                                                                                    '1-based player '
                                                                                                    'string number '
                                                                                                    '(1=thinnest); DLL '
                                                                                                    'resolves '
                                                                                                    'stringIndex=stringCount-stringNumber.'},
                                                                    'string': {'type': 'integer',
                                                                               'minimum': 0,
                                                                               'description': 'Legacy GPIF 0-based '
                                                                                              'stringIndex '
                                                                                              '(deprecated; warning '
                                                                                              'returned).'},
                                                                    'fret': {'type': 'integer', 'minimum': 0},
                                                                    'dead': {'type': 'boolean',
                                                                             'description': 'Optional for add_note: '
                                                                                            'mark newly added note as '
                                                                                            'dead in the same macro.'},
                                                                    'rhythm': {'type': 'string',
                                                                               'enum': ['long',
                                                                                        'dwhole',
                                                                                        'whole',
                                                                                        'half',
                                                                                        'quarter',
                                                                                        'eighth',
                                                                                        '16th',
                                                                                        '32nd',
                                                                                        '64th',
                                                                                        '128th',
                                                                                        '256th'],
                                                                               'description': 'For set_rhythm: target '
                                                                                              'NoteValue (dots/tuplet '
                                                                                              'preserved).'},
                                                                    'dots': {'type': 'integer',
                                                                             'minimum': 0,
                                                                             'maximum': 3,
                                                                             'description': 'For set_dots: '
                                                                                            'augmentation dots 0..3.'},
                                                                    'midi': {'type': 'integer',
                                                                             'minimum': 0,
                                                                             'maximum': 127,
                                                                             'description': 'For add_drum/add_midi: '
                                                                                            'target MIDI pitch (drums: '
                                                                                            'articulation input '
                                                                                            'midi).'},
                                                                    'articulation': {'type': 'integer',
                                                                                     'minimum': -1,
                                                                                     'maximum': 10000,
                                                                                     'description': 'For add_drum: '
                                                                                                    'explicit '
                                                                                                    'InstrumentSet '
                                                                                                    'articulation '
                                                                                                    'index; omit/-1 => '
                                                                                                    'lookup by midi.'},
                                                                    'accidental': {'type': 'integer',
                                                                                   'minimum': -3,
                                                                                   'maximum': 2,
                                                                                   'description': 'For add_midi: '
                                                                                                  'omit/-3=automatic; '
                                                                                                  '-2..2 passed to '
                                                                                                  'setStringedNote.'},
                                                                    'mode': {'type': 'string',
                                                                             'description': 'bend: preset (default '
                                                                                            'bend; hold/release => '
                                                                                            'unsupported_bend_preset). '
                                                                                            'ornament: '
                                                                                            'turn/inverted_turn/lower_mordent/upper_mordent; '
                                                                                            'vibrato/wide_vibrato: '
                                                                                            'slight/wide; '
                                                                                            'pick_stroke/arpeggio/brush: '
                                                                                            'up/down; golpe: '
                                                                                            'thumb/finger; fadding: '
                                                                                            'fade_in/fade_out/volume_swell; '
                                                                                            'wah: closed/opened; '
                                                                                            'pick_scrape: down/up; '
                                                                                            "'none' clears mode-driven "
                                                                                            'effects.'},
                                                                    'preset': {'type': 'string',
                                                                               'enum': ['bend',
                                                                                        'bend_release',
                                                                                        'pre_bend',
                                                                                        'pre_bend_release',
                                                                                        'hold',
                                                                                        'release',
                                                                                        'pre_bend_bend'],
                                                                               'description': 'Alias of mode for '
                                                                                              'bend.'},
                                                                    'semitones': {'type': 'number',
                                                                                  'minimum': 0.25,
                                                                                  'maximum': 3.0,
                                                                                  'description': 'For bend preset: '
                                                                                                 'semitones 0.25..3.0 '
                                                                                                 '(default 1.0); '
                                                                                                 'ignored with '
                                                                                                 'points.'},
                                                                    'points': {'type': 'array',
                                                                               'maxItems': 3,
                                                                               'description': 'For bend custom curve: '
                                                                                              '2-3 anchors '
                                                                                              '[{pos_pct:0..100,semitones:0..3}]; '
                                                                                              'first 0, last 100; >3 '
                                                                                              'rejected '
                                                                                              '(unsupported_bend_points; '
                                                                                              'GP8 stores 3 nodes + 4 '
                                                                                              'offsets).',
                                                                               'items': {'type': 'object',
                                                                                         'properties': {'pos_pct': {'type': 'number',
                                                                                                                    'minimum': 0,
                                                                                                                    'maximum': 100},
                                                                                                        'semitones': {'type': 'number',
                                                                                                                      'minimum': 0,
                                                                                                                      'maximum': 3}},
                                                                                         'required': ['pos_pct',
                                                                                                      'semitones'],
                                                                                         'additionalProperties': False}},
                                                                    'types': {'type': 'array',
                                                                              'items': {'type': 'string',
                                                                                        'enum': ['shift_slide',
                                                                                                 'legato_slide',
                                                                                                 'slide_out_downwards',
                                                                                                 'slide_out_upwards',
                                                                                                 'slide_in_from_below',
                                                                                                 'slide_in_from_above']},
                                                                              'description': 'For slide: exactly one '
                                                                                             'slide type (multiple => '
                                                                                             'multiple_slide_types_unsupported); '
                                                                                             'empty '
                                                                                             'array/enabled=false '
                                                                                             'clears all flags.'},
                                                                    'enabled': {'type': 'boolean',
                                                                                'description': 'Technique on/off for '
                                                                                               'bend/slide/hammer_on_pull_off/palm_mute/dead_note '
                                                                                               '(default true; '
                                                                                               'palm_mute/dead_note '
                                                                                               'require it; checked '
                                                                                               'alias). tie accepts as '
                                                                                               'alias of tied.'},
                                                                    'checked': {'type': 'boolean',
                                                                                'description': 'Alias of enabled (tie: '
                                                                                               'alias of tied).'},
                                                                    'preview': {'type': 'boolean',
                                                                                'description': 'For '
                                                                                               'hammer_on_pull_off: '
                                                                                               'preview=true triggers '
                                                                                               'GP8 RequestPlayBeat '
                                                                                               '(default false).'},
                                                                    'tied': {'type': 'boolean',
                                                                             'description': 'For tie: true=tie, '
                                                                                            'false=untie (required '
                                                                                            'unless enabled/checked '
                                                                                            'alias given).'},
                                                                    'scope': {'type': 'string',
                                                                              'enum': ['note', 'beat'],
                                                                              'description': 'For tie: note (default; '
                                                                                             'use note field) or beat '
                                                                                             '(beat-level tie; note '
                                                                                             'may be omitted/-1).'},
                                                                    'mergeable': {'type': 'boolean',
                                                                                  'description': 'Internal merge flag '
                                                                                                 'for bend/palm_mute '
                                                                                                 '(default false; do '
                                                                                                 'not rely on '
                                                                                                 'merging).'},
                                                                    'value': {'type': 'integer',
                                                                              'description': 'For rasgueado: style '
                                                                                             '0..19 (0 clears).'},
                                                                    'pattern': {'type': 'array',
                                                                                'items': {'type': ['string', 'integer']},
                                                                                'description': 'For *_pattern ops.'},
                                                                    'whammy_extend': {'type': 'boolean',
                                                                                      'description': 'For whammy.'},
                                                                    'confirm_clear_notes': {'type': 'boolean',
                                                                                            'description': 'Required true for dead_slapped on non-empty beats.'},
                                                                    'speed': {'type': 'integer',
                                                                              'minimum': 0,
                                                                              'maximum': 255,
                                                                              'description': 'For arpeggio/brush: '
                                                                                             'speed (default 190 '
                                                                                             'arpeggio / 51 brush).'},
                                                                    'delay': {'type': 'number',
                                                                              'minimum': 0,
                                                                              'maximum': 10,
                                                                              'description': 'For arpeggio/brush: '
                                                                                             'delay (default 0.22 '
                                                                                             'arpeggio / 0.07 brush).'},
                                                                    'dynamic': {'description': 'For set_dynamic: '
                                                                                               'ppp/pp/p/mp/mf/f/ff/fff '
                                                                                               'or integer 5..12.'},
                                                                    'text': {'type': 'string',
                                                                             'description': 'For set_free_text: Beat '
                                                                                            'FreeText (empty clears; '
                                                                                            'arbitrary UTF-8, MCP '
                                                                                            'hex-encodes for pipe '
                                                                                            'token).'},
                                                                    'to': {'type': 'object',
                                                                           'description': 'For tie note scope: '
                                                                                          'explicit destination '
                                                                                          '{track?,staff?,bar?,voice?,beat,note?}, '
                                                                                          'may cross bars; same '
                                                                                          'midi/string/fret required '
                                                                                          '(pitch rewriting/cloning '
                                                                                          'rejected).',
                                                                           'properties': {'track': {'type': 'integer',
                                                                                                    'minimum': 0},
                                                                                          'staff': {'type': 'integer',
                                                                                                    'minimum': 1},
                                                                                          'bar': {'type': 'integer',
                                                                                                  'minimum': 1},
                                                                                          'voice': {'type': 'integer',
                                                                                                    'minimum': 1,
                                                                                                    'maximum': 4},
                                                                                          'beat': {'type': 'integer',
                                                                                                   'minimum': 0},
                                                                                          'note': {'type': 'integer',
                                                                                                   'minimum': 0},
                                                                                          'midi': {'type': 'integer',
                                                                                                   'minimum': 0,
                                                                                                   'maximum': 127},
                                                                                          'string': {'type': 'integer',
                                                                                                     'minimum': 0},
                                                                                          'fret': {'type': 'integer',
                                                                                                   'minimum': 0}},
                                                                           'required': ['beat'],
                                                                           'additionalProperties': False},
                                                                    'beat_count': {'type': 'integer',
                                                                                   'minimum': 2,
                                                                                   'maximum': 13,
                                                                                   'description': 'For '
                                                                                                  'set_tuplet_group: '
                                                                                                  'contiguous beat '
                                                                                                  'count; must equal '
                                                                                                  'ratio numerator in '
                                                                                                  'B-001 v0.1 (3 for '
                                                                                                  '3:2, 5 for 5:4).'},
                                                                    'ratio': {'description': 'For set_tuplet_group: '
                                                                                             "'3:2' or '5:4' (or "
                                                                                             '{num,den}) in B-001 '
                                                                                             'v0.1; '
                                                                                             '1:1/2:2/0:*/256+/999/2:3/4:6 '
                                                                                             'rejected fail-closed.',
                                                                              'oneOf': [{'type': 'string'},
                                                                                        {'type': 'object',
                                                                                         'properties': {'num': {'type': 'integer'},
                                                                                                        'den': {'type': 'integer'}},
                                                                                         'required': ['num', 'den'],
                                                                                         'additionalProperties': False}]},
                                                                    'level': {'type': 'string',
                                                                              'default': 'primary',
                                                                              'description': 'For set_tuplet_group: '
                                                                                             "'primary' (0) only in "
                                                                                             "B-001 v0.1; 'secondary' "
                                                                                             'rejected '
                                                                                             '(tuplet_secondary_unsupported).'},
                                                                    'compensation': {'type': 'string',
                                                                                     'enum': ['preexisting',
                                                                                              'auto_add_rest'],
                                                                                     'default': 'preexisting',
                                                                                     'description': 'For '
                                                                                                    'set_tuplet_group: '
                                                                                                    "'preexisting' "
                                                                                                    '(Path A, 1 undo, '
                                                                                                    'bar already has '
                                                                                                    'outside '
                                                                                                    'compensation '
                                                                                                    'rest) or '
                                                                                                    "'auto_add_rest' "
                                                                                                    '(Path B, 2 '
                                                                                                    'independent '
                                                                                                    'commands / 2 undo '
                                                                                                    'steps: create '
                                                                                                    'outside rest then '
                                                                                                    'setBeatTuplet; '
                                                                                                    'never same '
                                                                                                    'MacroCommand).'},
                                                                    'start': {'type': 'boolean',
                                                                              'description': 'For set_repeat: true '
                                                                                             'sets repeat start at '
                                                                                             'bar; false clears it '
                                                                                             '(base bar only). At '
                                                                                             'least one of start/end '
                                                                                             'required.'},
                                                                    'end': {'type': 'boolean',
                                                                            'description': 'For set_repeat: true sets '
                                                                                           'repeat end at bar; false '
                                                                                           'clears repeatEnd '
                                                                                           '(repeatCount left '
                                                                                           'unchanged by GP8).'},
                                                                    'count': {'type': 'integer',
                                                                              'minimum': 2,
                                                                              'maximum': 100000,
                                                                              'description': 'For set_repeat: repeat '
                                                                                             'count; required and >=2 '
                                                                                             'when end=true; ignored '
                                                                                             'by GP8 when end=false.'},
                                                                    'bar_end': {'type': 'integer',
                                                                                'minimum': 1,
                                                                                'description': 'Optional inclusive end '
                                                                                               'bar for '
                                                                                               'set_alternate_endings '
                                                                                               '/ set_triplet_feel / '
                                                                                               'set_direction(clear=true); '
                                                                                               'default bar.'},
                                                                    'endings': {'type': 'array',
                                                                                'items': {'type': 'integer',
                                                                                          'minimum': 1,
                                                                                          'maximum': 8},
                                                                                'description': 'For '
                                                                                               'set_alternate_endings: '
                                                                                               'ending numbers 1..8 '
                                                                                               '(empty clears); '
                                                                                               'mutually exclusive '
                                                                                               'with mask.'},
                                                                    'mask': {'type': 'integer',
                                                                             'minimum': 0,
                                                                             'maximum': 255,
                                                                             'description': 'For '
                                                                                            'set_alternate_endings: '
                                                                                            '8-bit mask '
                                                                                            '(bit0=ending1..bit7=ending8); '
                                                                                            'bit8+ rejected; mutually '
                                                                                            'exclusive with endings.'},
                                                                    'direction': {'description': 'For set_direction: '
                                                                                                 'one DirectionMark '
                                                                                                 '0..18 (name or int); '
                                                                                                 "20/'none' clears "
                                                                                                 'bar; 19 rejected.'},
                                                                    'directions': {'type': 'array',
                                                                                   'description': 'For set_direction: '
                                                                                                  'complete set of '
                                                                                                  'DirectionMarks '
                                                                                                  '0..18 for the base '
                                                                                                  "bar (replaces bar's "
                                                                                                  'set); use clear for '
                                                                                                  'empty.'},
                                                                    'clear': {'type': 'boolean',
                                                                              'description': 'For set_direction: true '
                                                                                             'clears all directions on '
                                                                                             'bar (or bar..bar_end); '
                                                                                             'mutually exclusive with '
                                                                                             'direction/directions.'},
                                                                    'accent': {'type': 'string',
                                                                               'description': 'For set_accent: flag '
                                                                                              'name '
                                                                                              '(staccato=1/staccatissimo=2/heavy|strong=4/normal=8/tenuto=16), '
                                                                                              "'+' joined combination, "
                                                                                              'numeric string/bitmask '
                                                                                              '0..31, or none to clear '
                                                                                              'all. Conflicts 1/2 and '
                                                                                              '4/8 rejected.'},
                                                                    'anti_accent': {'type': 'string',
                                                                                    'description': 'For set_accent: '
                                                                                                   'none/soft/normal/strong '
                                                                                                   'or numeric 0..3; '
                                                                                                   'non-zero clears '
                                                                                                   'accentFlags (GP8 '
                                                                                                   'side effect); '
                                                                                                   'none/0 clears '
                                                                                                   'antiAccent only.'},
                                                                    'feel': {'description': 'For set_triplet_feel: '
                                                                                            'TripletFeel 0..6 '
                                                                                            '(none/triplet_8th/triplet_16th/dotted_8th/dotted_16th/scottish_8th/scottish_16th) '
                                                                                            'or name; 0 clears.'},
                                                                    'position': {'type': 'number',
                                                                                 'minimum': 0,
                                                                                 'maximum': 1,
                                                                                 'description': 'For '
                                                                                                'set_tempo_automation: '
                                                                                                'normalized position '
                                                                                                'in bar 0.0..1.0 '
                                                                                                '(default 0.0; 1.0 = '
                                                                                                'next bar boundary); '
                                                                                                'out-of-range '
                                                                                                'rejected.'},
                                                                    'action': {'type': 'string',
                                                                               'enum': ['set', 'delete'],
                                                                               'description': 'For '
                                                                                              'set_tempo_automation: '
                                                                                              'set (default) '
                                                                                              'adds/replaces Tempo '
                                                                                              'point at '
                                                                                              '(bar,position); delete '
                                                                                              'removes exact point; '
                                                                                              'clear=true alias of '
                                                                                              'delete.'},
                                                                    'bpm': {'type': 'number',
                                                                            'exclusiveMinimum': 0,
                                                                            'maximum': 999,
                                                                            'description': 'For set_tempo_automation '
                                                                                           'action=set: tempo value in '
                                                                                           "'unit' (positive float "
                                                                                           '<=999, e.g. 140.5); '
                                                                                           'required for set.'},
                                                                    'unit': {'oneOf': [{'type': 'string',
                                                                                        'enum': ['eighth',
                                                                                                 'quarter',
                                                                                                 'quarter_dotted',
                                                                                                 'half',
                                                                                                 'half_dotted']},
                                                                                       {'type': 'integer',
                                                                                        'minimum': 1,
                                                                                        'maximum': 5}],
                                                                             'description': 'For set_tempo_automation: '
                                                                                            'TempoUnit eighth=1, '
                                                                                            'quarter=2 (default), '
                                                                                            'quarter_dotted=3, half=4, '
                                                                                            'half_dotted=5; '
                                                                                            '0/none/invalid rejected.'},
                                                                    'linear': {'type': 'boolean',
                                                                               'description': 'For '
                                                                                              'set_tempo_automation '
                                                                                              'action=set: true = '
                                                                                              'linear ramp to next '
                                                                                              'point (default false = '
                                                                                              'constant/step).'},
                                                                    'visible': {'type': 'boolean',
                                                                                'description': 'For '
                                                                                               'set_tempo_automation '
                                                                                               'action=set: visibility '
                                                                                               '(default true). For '
                                                                                               'set_lyrics: desired '
                                                                                               'dispatched state '
                                                                                               '(idempotent; repeated '
                                                                                               'visible=true never '
                                                                                               'hides).'},
                                                                    'line': {'type': 'integer',
                                                                             'minimum': 0,
                                                                             'maximum': 4,
                                                                             'description': 'For set_lyrics: line 0..4 '
                                                                                            '(GP8 has 5 fixed lines; '
                                                                                            '5/-1 rejected zero '
                                                                                            'writes).'},
                                                                    'bar_offset': {'type': 'integer',
                                                                                   'minimum': 1,
                                                                                   'description': 'For set_lyrics: '
                                                                                                  '1-based start bar '
                                                                                                  '(stored 0-based '
                                                                                                  'textOffset=bar_offset-1; '
                                                                                                  'validated within '
                                                                                                  'global bars).'},
                                                                    'clear_all': {'type': 'boolean',
                                                                                  'description': 'For set_lyrics: true '
                                                                                                 'clears all 5 lines '
                                                                                                 'via unsetLyrics (1 '
                                                                                                 'macro = 1 undo); '
                                                                                                 'cannot combine with '
                                                                                                 'line/text/visible.'},
                                                                    'name': {'type': 'string',
                                                                             'description': 'For set_chord: '
                                                                                            'chord/display name '
                                                                                            '(non-empty UTF-8, e.g. '
                                                                                            'Am7, C, G/B); GPIF item '
                                                                                            'name, not parsed into '
                                                                                            'degrees.'},
                                                                    'type': {'oneOf': [{'type': 'string'},
                                                                                       {'type': 'integer',
                                                                                        'minimum': 0,
                                                                                        'maximum': 28}],
                                                                             'description': 'For set_chord: optional '
                                                                                            'Chord::Type 0..28 or name '
                                                                                            '(M,m,aug,dim,sus2,sus4,6,m6,7,7M,7M(#5),m7,m7M,Ø,dim7,7sus2,7sus4,7Msus2,7Msus4,5,9,7M9,m9,11,7M11,m11,13,7M13,m13). '
                                                                                            'type/root/bass builds '
                                                                                            'typed Chord (root C, bass '
                                                                                            'root, type M); omitted => '
                                                                                            'name-only.'},
                                                                    'root': {'type': 'string',
                                                                             'description': 'For set_chord typed path: '
                                                                                            'root A-G with optional '
                                                                                            '#/b/##/bb (e.g. C, F#, '
                                                                                            'Bb); default C.'},
                                                                    'bass': {'type': 'string',
                                                                             'description': 'For set_chord typed path: '
                                                                                            'bass A-G with optional '
                                                                                            '#/b/##/bb; default root.'},
                                                                    'diagram': {'type': 'object',
                                                                                'description': 'For set_chord: '
                                                                                               'optional diagram '
                                                                                               '{frets:[int], '
                                                                                               'base_fret?:int, '
                                                                                               'show_diagram?:bool(default '
                                                                                               'true), '
                                                                                               'show_name?:bool(default '
                                                                                               'true), '
                                                                                               'show_fingering?:bool(default '
                                                                                               'true), barres?:[int '
                                                                                               '1..5]}. frets '
                                                                                               'length==staff '
                                                                                               'stringCount; values -1 '
                                                                                               'muted, 0 open, 1..5 '
                                                                                               'relative fret (>5 '
                                                                                               'rejected; GPIF skips '
                                                                                               'such items); base_fret '
                                                                                               '0..24 (default 1); no '
                                                                                               'frets => empty diagram '
                                                                                               'showDiagram=false. '
                                                                                               'CRITICAL: existing '
                                                                                               'notes are never '
                                                                                               'cleared/rewritten; on '
                                                                                               'an EMPTY/rest beat, '
                                                                                               'non-empty diagram + '
                                                                                               'show_diagram=true lets '
                                                                                               'GP8 auto-generate '
                                                                                               'notes.',
                                                                                'properties': {'frets': {'type': 'array',
                                                                                                         'items': {'type': 'integer',
                                                                                                                   'minimum': -1,
                                                                                                                   'maximum': 5},
                                                                                                         'minItems': 1,
                                                                                                         'maxItems': 64},
                                                                                               'base_fret': {'type': 'integer',
                                                                                                             'minimum': 0,
                                                                                                             'maximum': 24},
                                                                                               'show_diagram': {'type': 'boolean'},
                                                                                               'show_name': {'type': 'boolean'},
                                                                                               'show_fingering': {'type': 'boolean'},
                                                                                               'barres': {'type': 'array',
                                                                                                          'items': {'type': 'integer',
                                                                                                                    'minimum': 1,
                                                                                                                    'maximum': 5}}},
                                                                                'additionalProperties': False},
                                                                    'overwrite_notes': {'type': 'boolean',
                                                                                        'description': 'For set_chord: '
                                                                                                       'default false; '
                                                                                                       'true is '
                                                                                                       'rejected '
                                                                                                       '(chord_overwrite_notes_unsupported). '
                                                                                                       'Existing notes '
                                                                                                       'are never '
                                                                                                       'silently '
                                                                                                       'cleared; GP8 '
                                                                                                       'only '
                                                                                                       'auto-generates '
                                                                                                       'notes on an '
                                                                                                       'empty beat '
                                                                                                       'when '
                                                                                                       'show_diagram=true '
                                                                                                       'and diagram '
                                                                                                       'non-empty.'}},
                                                     'required': ['op', 'track', 'staff', 'bar', 'voice', 'beat'],
                                                     'additionalProperties': False}}},
                  'required': ['document_id', 'expected_revision', 'target_scope', 'request_id'],
                  'anyOf': [{'required': ['edits']}, {'required': ['structure_ops']}],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': True, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_undo',
  'description': "Undo on the active Guitar Pro 8 document's CommandStack (the same stack as Ctrl+Z). Without "
                 'steps/request_id it undoes ONE command. Provide steps=N (1..200) to undo N commands, or '
                 'request_id=<gp8_apply_edits request_id> to roll back that whole request (A.1 single_macro: 1 step; '
                 'two_phase: structure commands + content macro = undo_steps_added steps). request_id rollback fails '
                 'closed with undo_conflict if the stack changed after that request, and with undo_revision_mismatch '
                 'if the document revision recorded at request completion no longer matches the current revision '
                 '(later edits landed). steps and request_id are mutually exclusive. Requires document_id matching the '
                 'active document. Returns requested_steps, steps_done, undoCount, redoCount, new_revision and the '
                 'resulting changes. Saves nothing. readOnlyHint=false.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'},
                                 'steps': {'type': 'integer',
                                           'minimum': 1,
                                           'maximum': 200,
                                           'description': 'Number of commands to undo (optional; default 1).'},
                                 'request_id': {'type': 'string',
                                                'description': 'Roll back all undo steps recorded for this '
                                                               'gp8_apply_edits request_id (optional).'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': True, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_redo',
  'description': "Redo on the active Guitar Pro 8 document's CommandStack (same stack as Ctrl+Y / Ctrl+Shift+Z). "
                 'Without steps it redoes ONE command; steps=N (1..200) redoes N commands. Requires document_id '
                 'matching the active document. Returns requested_steps, steps_done, undoCount, redoCount, '
                 'new_revision and the resulting changes. GP8 native limitation: after a CreateTrack step is undone '
                 'and then redone, redoing notes that were added to that created track can throw gui_seh_exception '
                 'even though the model update may already have completed; inspect the score/readback and do not retry '
                 'blindly. Saves nothing. readOnlyHint=false.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'},
                                 'steps': {'type': 'integer',
                                           'minimum': 1,
                                           'maximum': 200,
                                           'description': 'Number of commands to redo (optional; default 1).'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': True, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_backup',
  'description': 'Write a backup .gp of the active document into the m25 backup directory. Requires document_id '
                 'matching the active document. M3a: tries a true full-file backup via IDocument::saveToFile (full '
                 'in-memory .gp ZIP, including dirty state; binding path and isDirty are left unchanged - verified '
                 "with a Chinese+space path copy), returning backup_level='full_file', backup_path, backup_size, "
                 'backup_sha256. If saveToFile is unavailable/fails it honestly degrades to '
                 "backup_level='disk_file_only' (copy of the last saved .gp; unsaved in-memory edits are NOT included) "
                 'and the detail says so. Does not modify the score. readOnlyHint=false.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary.'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_attach',
  'description': 'Check the GP8 process, pipe, version gate and document. Set activate=true with document_id to switch tabs. '
                 'With no GP8 running, allow_launch=true and path delegate to gp8_open.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'activate': {'type': 'boolean', 'default': False,
                                              'description': 'Activate the specified document tab before checking it.'},
                                 'allow_launch': {'type': 'boolean'},
                                 'path': {'type': 'string'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_open',
  'description': 'Open an isolated .gp copy. Requires no running GP8 by default. Set new_tab=true to reuse an injected '
                 'instance. Verify documentId/revision and return path, sourcePath, workingCopyPath and savePath.',
  'inputSchema': {'type': 'object',
                  'properties': {'path': {'type': 'string'},
                                 'new_tab': {'type': 'boolean', 'default': False,
                                             'description': 'Open the isolated copy in a new GP8 tab.'}},
                  'required': ['path'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_reopen',
  'description': 'Reload a managed tab, preferring the same GP8 window (same_window=true), or close the tab without '
                 'reloading (close_only=true). Check document identity, path and dirty state before closing. '
                 'Discarding unsaved changes requires discard_unsaved=true and an explicit document_id. '
                 'On reload, verify the new documentId and rev3 revision (newRevision and new_revision).',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'discard_unsaved': {'type': 'boolean'},
                                 'same_window': {'type': 'boolean', 'default': True,
                                                 'description': 'Prefer closing and reopening the managed tab without '
                                                                'restarting GuitarPro.exe. Set false to request a restart.'},
                                 'close_only': {'type': 'boolean', 'default': False,
                                                'description': 'Close only the managed tab without reloading. '
                                                               'Requires same_window=true.'},
                                 'path': {'type': 'string'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_channelstrip_parameter',
  'description': 'B-006 Phase2: Score::setTrackChannelStripParameter 0x206A10 for ChannelStrip index 0..15 only (>=16 '
                 'invalid_index). Default static-write guard refuses when ChannelStrip DSPParam_11/12 automation '
                 'exists unless allow_automation=true.',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': 0},
                                 'index': {'type': 'integer', 'minimum': 0, 'maximum': 15},
                                 'value': {'type': 'number', 'minimum': 0.0, 'maximum': 1.0},
                                 'allow_automation': {'type': 'boolean'}},
                  'required': ['document_id', 'track', 'index', 'value'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_effect_parameter',
  'description': 'B-006 Phase2: clone old Effect (preserve bypass/automation) + setParameter + Score::setEffect '
                 '0x4FC020; track>=0 or master stage 0..2 (track=-1). No direct new Effect; no cmd::SetEffectParameter '
                 'shared_ptr path. 可用 gp8_list_effects / gp8_describe_effect 查询 71 种内置效果器的参数下标、名称、默认值与单位。',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': -1},
                                 'sound': {'type': 'integer', 'minimum': 0, 'maximum': 31},
                                 'effect': {'type': 'integer', 'minimum': 0, 'maximum': 63},
                                 'param': {'type': 'integer', 'minimum': 0, 'maximum': 63},
                                 'value': {'type': 'number', 'minimum': 0.0, 'maximum': 1.0}},
                  'required': ['document_id', 'track', 'effect', 'param', 'value'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_master_volume_pan',
  'description': 'B-006 Phase2: Score::setMasterTrackVolumePan 0x194610 for master I01 control (volume 0x100 / pan '
                 '0x101). Automation guard IS enforced by the MCP: default allow_automation=false returns '
                 'automation_present (writes:0) when Master DSPParam_00/01 automation exists; allow_automation=true '
                 'performs an explicit static override. One undo step.',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'control': {'type': 'string', 'enum': ['volume', 'pan']},
                                 'value': {'type': 'number', 'minimum': -1.0, 'maximum': 1.0},
                                 'allow_automation': {'type': 'boolean'}},
                  'required': ['document_id', 'control', 'value'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_effect_bypass',
  'description': 'B-006 Phase2: Score::setEffectBypass 0x1F1C00 for a track effect (track>=0) or master stage '
                 '(track=-1). Returns beforeBypass/afterBypass/effectId/readbackOk/noop/undoStepsAdded; same value -> '
                 'noop:true/undoStepsAdded:0; mismatch -> effect_bypass_not_applied. Does not touch '
                 'parameters/automation. Track serializes <Bypass/>, master <ByPass/>.',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': -1},
                                 'sound': {'type': 'integer', 'minimum': 0, 'maximum': 31},
                                 'effect': {'type': 'integer', 'minimum': 0, 'maximum': 63},
                                 'bypass': {'type': 'boolean'}},
                  'required': ['document_id', 'track', 'effect', 'bypass'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_set_track_meta',
  'description': 'P0-B2 template metadata: set Name/ShortName/Color/Icon/Volume/Pan and MIDI settings (midi_port 0..3, '
                 'midi_primary/secondary 0..15, midi_force bool) in one macro undo with readback. GP8 crashes on MIDI '
                 'port >=4, so port>3 returns invalid_midi; force reload quirk gpif_force=true/runtime_force=false. '
                 'Playback/hide/trim/createTrack not implemented.',
  'inputSchema': {'type': 'object',
                  'properties': {'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': 0},
                                 'name': {'type': 'string'},
                                 'short_name': {'type': 'string'},
                                 'color': {'type': 'string',
                                           'description': "RGB as 'r,g,b' (each 0..255) or 6 hex digits RRGGBB."},
                                 'icon': {'type': 'integer', 'minimum': 0, 'maximum': 10000},
                                 'volume': {'type': 'number', 'description': 'ChannelStrip volume (index 0xc).'},
                                 'pan': {'type': 'number', 'description': 'ChannelStrip pan (index 0xb).'},
                                 'midi_port': {'type': 'integer', 'minimum': 0, 'maximum': 3},
                                 'midi_primary': {'type': 'integer', 'minimum': 0, 'maximum': 15},
                                 'midi_secondary': {'type': 'integer', 'minimum': 0, 'maximum': 15},
                                 'midi_force': {'type': 'boolean'},
                                 'allow_automation': {'type': 'boolean',
                                                      'description': 'Override static-write refusal when ChannelStrip '
                                                                     'DSPParam_11/12 automation exists.'}},
                  'required': ['document_id', 'track'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_save',
  'description': 'Save the active score and optionally clear undo and redo history after a verified save (clear_undo=true). '
                 'Preflight requires matching document_id, dirty state unless force=true, openedFilePath==saveFilePath, '
                 'a local existing writable .gp and no active macro. Calls Ctrl+S-equivalent '
                 'IDocument::save(SavePermissionOption=0) at GuitarPro.exe RVA 0x3D3580. Never uses saveToFile. '
                 'Verifies isDirty=false and unchanged binding paths; returns clear errors before the call when '
                 'preflight fails. Residual risk: GP8 internal Save Error modal on disk-write failure, and UI '
                 'auto-backup side effect is not triggered by direct IDocument::save.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'documentId from gp8_get_score_summary; must match the '
                                                                'active document.'},
                                 'force': {'type': 'boolean',
                                           'description': 'Optional; when true, allows saving even if '
                                                          'IDocument::isDirty is false (e.g. after non-dirtying UI '
                                                          'state setters like visibility/zoom/playbackState). Default '
                                                          'false (preserves save_not_dirty gate).'},
                                 'clear_undo': {'type': 'boolean', 'default': False,
                                                'description': 'Clear undo and redo history only after an effective save '
                                                               'with isDirtyAfter=false and macroDepth=0. Check undoCleared.'},
                                 'compact': {'type': 'boolean', 'default': False,
                                             'description': 'Omit before-state fields, DLL metadata and note from the save result.'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_get_ui_state',
  'description': 'Read UI switches, stylesheet settings and transport state. ScoreViews (index, non-contiguous .gpsv id, is_active via '
                 'activeView 0x3DE580, per-track visible via TrackViewGroup::isVisible 0x3E1790; never uses '
                 'isTrackVisibleInMultiTrack), per-track playbackState (Default/Solo/Mute + raw 0/1/2), '
                 'ScoreViewCollection zoom/zoom_policy/layout, read-only GPDocumentPreferences focus_factor, and GPRSE '
                 'ConductorController transport state (is_playing, is_loop_enabled, is_counting_down, '
                 'is_countdown_loop_enabled, metronome_enabled, metronome_volume, countdown_enabled, '
                 'countdown_bar_count, playhead; reports transport_available:false cleanly if unavailable).',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer',
                                         'minimum': 1,
                                         'description': 'Optional GuitarPro.exe PID; default auto-discovers.'},
                                 'document_id': {'type': 'string',
                                                 'description': 'Optional documentId guard from '
                                                                'gp8_get_score_summary.'}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_set_track_visibility',
  'description': 'Set per-track visibility via TrackViewGroup::setVisible(bool) (0x3E1890) on active_view (default), '
                 'all_views, or a specific view_index. Non-commandized direct setter: undoable=false, '
                 'persists_on_save=true (storage: ScoreViews/*.gpsv on full .gp save), rev3_changed=false. Returns '
                 'per-view before/after and authentic dirty_before/dirty_after.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': 0},
                                 'visible': {'type': 'boolean'},
                                 'scope': {'type': 'string',
                                           'enum': ['active_view', 'all_views', 'view_index'],
                                           'default': 'active_view'},
                                 'view_index': {'type': 'integer',
                                                'minimum': 0,
                                                'description': '0-based vector index into ScoreViewCollection '
                                                               "(required when scope='view_index'; NOT the .gpsv view "
                                                               'id).'}},
                  'required': ['document_id', 'track', 'visible'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_set_track_playback_state',
  'description': 'Set track PlaybackState via Score::setTrackPlaybackState (0x386410): Default (0), Solo (1), or Mute '
                 '(2). Direct setter + evt::TrackPlayback (not CommandStack): undoable=false, persists_on_save=true '
                 '(storage: score.gpif:<PlaybackState>), rev3_changed=false. Distinct from ChannelStrip parameters. '
                 'Returns previous_value/value/raw and dirty_before/dirty_after.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': 0},
                                 'state': {'type': 'string', 'enum': ['Default', 'Solo', 'Mute']}},
                  'required': ['document_id', 'track', 'state'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_transport_control',
  'description': 'Explicit runtime transport control via GPRSE.dll ConductorController*: play, stop, seek, set_loop, '
                 'set_metronome, set_metronome_volume, set_countdown. Runtime session state: undoable=false, '
                 'persists_on_save=false (note: UI actions for loop/metronome/countdown may also sync HKCU registry '
                 'widgets/transportBar & widgets/metronome). NEVER exposes setTrackAudioEngineStateAsync.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'action': {'type': 'string',
                                            'enum': ['play',
                                                     'stop',
                                                     'seek',
                                                     'set_loop',
                                                     'set_metronome',
                                                     'set_metronome_volume',
                                                     'set_countdown']},
                                 'enabled': {'type': 'boolean',
                                             'description': 'Boolean switch for set_loop, set_metronome, or '
                                                            'set_countdown.'},
                                 'volume': {'type': 'number',
                                            'minimum': 0.0,
                                            'maximum': 1.0,
                                            'description': 'Metronome volume (0..1) for set_metronome_volume.'},
                                 'bar': {'type': 'integer',
                                         'minimum': 1,
                                         'description': '1-based bar index for seek (converted to 0-based for '
                                                        'seek(uint, int)).'},
                                 'position': {'type': 'integer',
                                              'minimum': 0,
                                              'description': 'Position/tick offset for seek (default 0 when bar is '
                                                             'given).'},
                                 'countdown_bars': {'type': 'integer',
                                                    'minimum': 1,
                                                    'maximum': 8,
                                                    'description': 'Countdown bar count (1..8) for set_countdown.'},
                                 'countdown_loop': {'type': 'boolean',
                                                    'description': 'Countdown between loops toggle for '
                                                                   'set_countdown.'}},
                  'required': ['document_id', 'action'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_set_view_zoom',
  'description': 'Set score view zoom and/or zoom_policy via ScoreViewCollection::setZoom (0x3E0450) / setZoomPolicy '
                 '(0x3E04C0). Direct setter + event (no CommandStack): undoable=false, persists_on_save=true (storage: '
                 'score.gpif:<ScoreZoom> / <ScoreZoomPolicy>), rev3_changed=false. Layout and focus_factor remain '
                 'read-only in gp8_get_ui_state.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'zoom': {'type': 'number', 'minimum': 0.1, 'maximum': 10.0},
                                 'zoom_policy': {'oneOf': [{'type': 'string'},
                                                           {'type': 'integer', 'minimum': 0, 'maximum': 3}],
                                                 'description': 'ZoomPolicy name (e.g. Value, FitWidth, FitHeight, '
                                                                'FitPage) or raw enum integer 0..3.'}},
                  'required': ['document_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_set_stylesheet',
  'description': _STYLESHEET_SPEC['description'] + ' Requests native redraw and dirty notification. No CommandStack undo.',
  'inputSchema': {'type': 'object',
                  'properties': {key: {k: copy.deepcopy(v) for k, v in p.items() if k not in ('name', 'required')}
                                 for key, p in _STYLESHEET_PARAMS.items()},
                  'required': [key for key, p in _STYLESHEET_PARAMS.items() if p['required']],
                  'anyOf': [{'required': [key]} for key in _STYLESHEET_FIELDS],
                  'additionalProperties': False}},
 {'name': 'gp8_add_track',
  'description': 'CU-001 same-document seed track creation via Score::track(seed_track) (0x386510) + '
                 "Score::createTrack (0x1DEFF0). Clones a same-document seed track's Staff/InstrumentSet/Sounds/RSE "
                 'into a new track and clears bars (clear_bars=true required, fail-closed). Takes a full-file backup '
                 'before writing, commits 1 CommandStack undo step, and returns before/after track counts, '
                 'ScoreViews/TrackViewGroup counts, and rev3. Note: non-blank seeds retain Track-level '
                 'automations/EffectChain (warning emitted; pass allow_non_blank_seed=false for strict blank-only '
                 'gating); RSE playback audibility still requires a manual listen check. GP8 native limitation: after '
                 'CreateTrack is undone then redone, redoing notes added on that created track can throw '
                 'gui_seh_exception (model may already be updated) - read back and do not retry blindly.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'seed_track': {'type': 'integer',
                                                'minimum': 0,
                                                'description': '0-based same-document seed track index (must have '
                                                               'staves and sounds).'},
                                 'index': {'type': 'integer',
                                           'minimum': 0,
                                           'description': '0-based insertion track index (0..trackCount; default '
                                                          'appends at trackCount).'},
                                 'clear_bars': {'type': 'boolean',
                                                'default': True,
                                                'description': 'Must be true in P0 (fail-closed; clear_bars=false is '
                                                               'rejected with zero writes).'},
                                 'default_bar_count': {'type': 'integer', 'minimum': 1, 'maximum': 64, 'default': 4},
                                 'apply_default_bar_count': {'type': 'boolean', 'default': False},
                                 'multi_rest': {'type': 'boolean', 'default': False},
                                 'view_type': {'type': 'integer',
                                               'minimum': 0,
                                               'maximum': 16,
                                               'default': 0,
                                               'description': '0 = auto-select by pitched/unpitched instrument.'},
                                 'allow_non_blank_seed': {'type': 'boolean',
                                                          'default': True,
                                                          'description': 'When false, rejects seeds with existing '
                                                                         'beats/notes (seed_track_not_blank). When '
                                                                         'true (default with clear_bars=true), clears '
                                                                         'bars on clone and emits a warning.'}},
                  'required': ['document_id', 'seed_track'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}},
 {'name': 'gp8_list_soundbanks',
  'description': 'List loaded GP8 RSE SoundbankPatch entries (id, name, instrumentSetName, isPitched, installed). Read-only.',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'query': {'type': 'string', 'description': 'Optional case-insensitive filter.'},
                                 'installed_only': {'type': 'boolean', 'default': True},
                                 'limit': {'type': 'integer', 'minimum': 1, 'maximum': 5000, 'default': 200}},
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': True, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_set_track_sound',
  'description': 'Switch a track sound slot to a different installed RSE SoundbankPatch (undoable via Score::setTrackSound).',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'track': {'type': 'integer', 'minimum': 0},
                                 'sound': {'type': 'integer', 'minimum': 0, 'maximum': 31, 'default': 0},
                                 'patch_id': {'type': 'string'},
                                 'name': {'type': 'string'},
                                 'label': {'type': 'string'}},
                  'required': ['document_id', 'track', 'patch_id'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': True, 'openWorldHint': False}},
 {'name': 'gp8_export_wav',
  'description': 'Render the active score (full song, optional 1-based bar_from..bar_to range, and/or optional 0-based single track without mutating Score solo/mute) headlessly via GPRSE AudioExportManager directly to a 44.1kHz 16-bit stereo WAV file (no modal dialog).',
  'inputSchema': {'type': 'object',
                  'properties': {'pid': {'type': 'integer', 'minimum': 1},
                                 'document_id': {'type': 'string'},
                                 'output_path': {'type': 'string', 'description': 'Absolute .wav output path.'},
                                 'metronome': {'type': 'boolean', 'default': False},
                                 'countdown': {'type': 'boolean', 'default': False},
                                 'max_seconds': {'type': 'integer', 'minimum': 1, 'maximum': 600, 'default': 300},
                                 'overwrite': {'type': 'boolean', 'default': False},
                                 'ensure_parent': {'type': 'boolean', 'default': True, 'description': 'Automatically create missing parent directories for output_path (default true).'},
                                 'bar_from': {'type': 'integer', 'minimum': 1, 'description': 'Optional 1-based start bar (inclusive); must be paired with bar_to.'},
                                 'bar_to': {'type': 'integer', 'minimum': 1, 'description': 'Optional 1-based end bar (inclusive); must be paired with bar_from.'},
                                 'track': {'type': 'integer', 'minimum': 0, 'description': 'Optional 0-based track index for isolated single-track export (does not modify Score solo/mute).'}},
                  'required': ['document_id', 'output_path'],
                  'additionalProperties': False},
  'annotations': {'readOnlyHint': False, 'destructiveHint': False, 'idempotentHint': False, 'openWorldHint': False}}]


# The v1 catalog exposes eight structure capabilities. The score-level pickup
# switch has a separate, closed parameter set in the registry conventions.
_ANACRUSIS_OP = "set_anacrusis"
_ANACRUSIS_SPEC = _catalog_mcp.load_registry()["conventions"]["structure_op_extensions"][_ANACRUSIS_OP]


class _StructureItems(dict):
    """JSON Schema union with legacy Python access to the catalog branch."""

    def __missing__(self, key):
        # Existing Python consumers index items["properties"] for the v1 enum.
        # On the wire only oneOf is emitted: a sibling enum would veto the extension.
        if key == "properties":
            return self["oneOf"][0]["properties"]
        raise KeyError(key)


def _structure_items(catalog_item):
    pickup = {
        "type": "object",
        "description": _ANACRUSIS_SPEC["description"],
        "properties": {"op": {"type": "string", "const": _ANACRUSIS_OP}, **_ANACRUSIS_SPEC["properties"]},
        "required": ["op", *_ANACRUSIS_SPEC["required"]],
        "additionalProperties": False,
    }
    return _StructureItems(oneOf=[catalog_item, pickup])


def _list_mcp_capabilities(filters=None, include_planned=None, implemented_only=None, compact=False):
    result = _catalog.list_capabilities(filters, include_planned, implemented_only, compact)
    filters = filters or {}
    query = filters.get("query", "").strip().lower()
    for cap in _WORKFLOW_CAPABILITIES.values():
        if any(k in filters and filters[k] != cap[k] for k in ("category", "target_level")):
            continue
        tracks = cap["applicable_track_types"]
        if "track_type" in filters and "any" not in tracks and filters["track_type"] not in tracks:
            continue
        if query and query not in " ".join(cap[k] for k in ("id", "title", "summary")).lower():
            continue
        result["capabilities"].append(_catalog._compact_cap_item(cap) if compact else _catalog._public_item(cap))
    result["count"] = len(result["capabilities"])
    return result


def _describe_mcp_capability(capability_id, compact=False):
    if not isinstance(capability_id, str) or capability_id not in _WORKFLOW_CAPABILITIES:
        return _catalog.describe_capability(capability_id, compact)
    cap = copy.deepcopy(_WORKFLOW_CAPABILITIES[capability_id])
    if compact:
        return {"ok": True, "compact": True, **_catalog._compact_cap_item(cap),
                "implemented": True, "executable": True, "binding": cap["binding"],
                "params": [_catalog._compact_param(p) for p in cap["params"]],
                "param_constraints": cap["param_constraints"], "clear_mode": cap["clear_mode"],
                "known_quirks": cap["known_quirks"]}
    return {"ok": True, "catalog_version": _catalog.load_registry()["catalog_version"],
            "capability_id": capability_id, **cap, "capability": copy.deepcopy(cap)}


# >>> GP8_CATALOG_V1 >>>
# call_catalog_tool resolves these two query functions in the MCP integration
# module. The v1 registry, index and validation used by apply_edits stay intact.
_catalog_mcp.list_capabilities = _list_mcp_capabilities
_catalog_mcp.describe_capability = _describe_mcp_capability
_catalog_tools = copy.deepcopy(_catalog_mcp.CATALOG_TOOLS)
for _tool in _catalog_tools:
    if _tool["name"] == "gp8_list_capabilities":
        _filters = _tool["inputSchema"]["properties"]
        _filters["category"]["enum"].append("ui")
        _filters["target_level"]["enum"].append("score")
    _tool["description"] = (_tool["description"].replace("bar/context)", "bar/context/ui)")
                            .replace("note/beat/bar)", "note/beat/bar/score)"))
TOOLS.extend(_catalog_tools)
_catalog_mcp.sync_apply_edits_schema(TOOLS)
_apply_schema = next(t["inputSchema"] for t in TOOLS if t["name"] == "gp8_apply_edits")
_structure_schema = _apply_schema["properties"]["structure_ops"]
_CATALOG_STRUCT_KEYS = set(_structure_schema["items"]["properties"])
_structure_schema["items"] = _structure_items(_structure_schema["items"])
# <<< GP8_CATALOG_V1 <<<
# >>> GP8_EFFECTS_CATALOG >>>
TOOLS.extend(_effects_catalog.EFFECTS_TOOLS)
# <<< GP8_EFFECTS_CATALOG <<<


# Read-only tools keep readOnlyHint=true; write tools must declare readOnlyHint=false.
# Codex exec auto-approves MCP tools only when the server declares them read-only
# (annotations.readOnlyHint); without this, Codex cancels the call with
# "interactive approval is unavailable in exec mode" (see codex-write-approval.md).
_READONLY_TOOLS = {
    "gp8_status", "gp8_ping", "gp8_list_windows", "gp8_dump_tree", "gp8_dump_actions",
    "gp8_get_score_summary", "gp8_read_bars", "gp8_get_changes",
    "gp8_stack_state", "gp8_get_cursor_state",
    "gp8_version_gate", "gp8_get_document_state", "gp8_get_ui_state",
    "gp8_list_soundbanks",
}
# >>> GP8_CATALOG_V1 >>>
_READONLY_TOOLS |= set(_catalog_mcp.CATALOG_TOOL_NAMES)
# <<< GP8_CATALOG_V1 <<<
# >>> GP8_EFFECTS_CATALOG >>>
_READONLY_TOOLS |= set(_effects_catalog.EFFECTS_TOOL_NAMES)
# <<< GP8_EFFECTS_CATALOG <<<
_WRITE_ANNOTATIONS = {
    "gp8_apply_edits": {"readOnlyHint": False, "destructiveHint": True,
                        "idempotentHint": True, "openWorldHint": False},
    "gp8_undo": {"readOnlyHint": False, "destructiveHint": True,
                 "idempotentHint": False, "openWorldHint": False},
    "gp8_redo": {"readOnlyHint": False, "destructiveHint": True,
                 "idempotentHint": False, "openWorldHint": False},
    "gp8_save": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_attach": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_open": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_reopen": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_set_track_meta": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_effect_bypass": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_master_volume_pan": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_effect_parameter": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_channelstrip_parameter": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_set_track_visibility": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_set_track_playback_state": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_transport_control": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_set_view_zoom": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_set_stylesheet": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_add_track": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_set_track_sound": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
    "gp8_export_wav": {"readOnlyHint": False, "destructiveHint": False, "idempotentHint": False, "openWorldHint": False},
    "gp8_backup": {"readOnlyHint": False, "destructiveHint": False,
                   "idempotentHint": True, "openWorldHint": False},
}
for _tool in TOOLS:
    if _tool["name"] in _READONLY_TOOLS:
        _tool["annotations"] = {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        }
    else:
        _tool["annotations"] = _WRITE_ANNOTATIONS[_tool["name"]]


_ALLOWED_ARGS = {
    "gp8_ping": {"pid"},
    "gp8_status": {"pid"},
    "gp8_list_windows": {"pid"},
    "gp8_dump_tree": {"pid", "depth"},
    "gp8_dump_actions": {"pid"},
    "gp8_get_score_summary": {"pid", "document_id", "compact", "include_lint"},
    "gp8_read_bars": {"pid", "track_ids", "bar_from", "bar_to", "document_id", "fields", "omit_defaults"},
    "gp8_get_changes": {"pid", "document_id", "since_revision"},
    "gp8_stack_state": {"pid", "document_id"},
    "gp8_get_cursor_state": {"pid", "document_id"},
    "gp8_version_gate": {"pid"},
    "gp8_get_document_state": {"pid", "document_id", "include_mix", "track", "include_tabs",
                               "compact", "mix_compact"},
    "gp8_apply_edits": {"pid", "document_id", "expected_revision", "target_scope",
                        "request_id", "undo_policy", "protect", "response_mode", "edits", "structure_ops"},
    "gp8_undo": {"pid", "document_id", "steps", "request_id"},
    "gp8_redo": {"pid", "document_id", "steps"},
    "gp8_backup": {"pid", "document_id"},
    "gp8_save": {"pid", "document_id", "force", "clear_undo", "compact"},
    "gp8_get_ui_state": {"pid", "document_id"},
    "gp8_set_track_visibility": {"pid", "document_id", "track", "visible", "scope", "view_index"},
    "gp8_set_track_playback_state": {"pid", "document_id", "track", "state"},
    "gp8_transport_control": {"pid", "document_id", "action", "enabled", "volume", "bar", "position", "countdown_bars", "countdown_loop"},
    "gp8_set_view_zoom": {"pid", "document_id", "zoom", "zoom_policy"},
    "gp8_set_stylesheet": set(_STYLESHEET_PARAMS),
    "gp8_add_track": {
        "pid", "document_id", "seed_track", "index", "clear_bars",
        "default_bar_count", "apply_default_bar_count", "multi_rest",
        "view_type", "allow_non_blank_seed",
    },
    "gp8_attach": {"pid", "document_id", "allow_launch", "path", "activate"},
    "gp8_open": {"path", "new_tab"},
    "gp8_reopen": {"document_id", "discard_unsaved", "path", "same_window", "close_only"},
    "gp8_set_track_meta": {"document_id", "track", "name", "short_name", "color", "icon", "volume", "pan", "midi_port", "midi_primary", "midi_secondary", "midi_force", "allow_automation"},
    "gp8_effect_bypass": {"document_id", "track", "sound", "effect", "bypass"},
    "gp8_master_volume_pan": {"document_id", "control", "value", "allow_automation"},
    "gp8_effect_parameter": {"document_id", "track", "sound", "effect", "param", "value"},
    "gp8_channelstrip_parameter": {"document_id", "track", "index", "value", "allow_automation"},
    "gp8_list_soundbanks": {"pid", "query", "installed_only", "limit"},
    "gp8_set_track_sound": {"pid", "document_id", "track", "sound", "patch_id", "name", "label"},
    "gp8_export_wav": {"pid", "document_id", "output_path", "metronome", "countdown", "max_seconds", "overwrite", "ensure_parent", "bar_from", "bar_to", "track"},
}

_ALLOWED_ARGS.update(_catalog_mcp.CATALOG_ALLOWED_ARGS)
# <<< GP8_CATALOG_V1 <<<
# >>> GP8_EFFECTS_CATALOG >>>
_ALLOWED_ARGS.update(_effects_catalog.EFFECTS_ALLOWED_ARGS)
# <<< GP8_EFFECTS_CATALOG <<<

_WRITE_TOOLS = {"gp8_apply_edits", "gp8_undo", "gp8_redo", "gp8_backup", "gp8_save", "gp8_set_track_meta", "gp8_effect_bypass", "gp8_master_volume_pan", "gp8_effect_parameter", "gp8_channelstrip_parameter", "gp8_set_track_visibility", "gp8_set_track_playback_state", "gp8_transport_control", "gp8_set_view_zoom", "gp8_set_stylesheet", "gp8_add_track", "gp8_set_track_sound", "gp8_export_wav"}

_EDIT_OP_MAP = {
    "set_fret": "fret",
    "set_note": "setnote",
    "add_note": "add",
    "delete_note": "del",
    "replace_note": "replace",
    "set_rhythm": "setrhythm",
    "set_dots": "setdots",
    # Step 2 music ops (drums / pitched new notes by midi)
    "add_drum": "adddrum",
    "delete_drum": "deldrum",
    "clear_beat": "clearbeat",
    "add_midi": "addmidi",
    # task-53 first-batch techniques (stringed pitched unless noted; tie also piano/vocal)
    "bend": "bend",
    "slide": "slide",
    "hammer_on_pull_off": "hopo",
    "palm_mute": "palm",
    "dead_note": "dead",
    "tie": "tie",
    # task-56 second-batch notation effects
    "let_ring": "let_ring",
    "tapping_right": "tapping_right",
    "tapping_left": "tapping_left",
    "ornament": "ornament",
    "vibrato": "vibrato",
    "pick_stroke": "pick_stroke",
    "golpe": "golpe",
    "fadding": "fadding",
    "wah": "wah",
    "slashed": "slashed",
    "timer": "timer",
    "slap": "slap",
    "pop": "pop",
    "wide_vibrato": "wide_vibrato",
    "beat_legato": "beat_legato",
    "pick_scrape": "pick_scrape",
    "arpeggio": "arpeggio",
    "brush": "brush",
    "rasgueado": "rasgueado",
    # Track B (12 planned -> implemented)
    "harmonic": "harmonic",
    "tremolo_picking": "tremolo_picking",
    "trill": "trill",
    "whammy": "whammy",
    "dead_slapped": "dead_slapped",
    "pick_stroke_pattern": "pick_stroke_pattern",
    "pick_stroke_default_pattern": "pick_stroke_default_pattern",
    "arpeggio_pattern": "arpeggio_pattern",
    "brush_pattern": "brush_pattern",
    "golpe_pattern": "golpe_pattern",
    "wah_pattern": "wah_pattern",
    "bass_attack_pattern": "bass_attack_pattern",
    # task-63 P0-A
    "set_dynamic": "setdynamic",
    "set_free_text": "setfreetext",
    "grace_notes": "setgrace",
    # B-001 tuplet v0.1
    "set_tuplet_group": "settuplet",
    # Batch 2-B1 (W1 first batch): repeat / alternate endings / directions / accent / triplet feel
    "set_repeat": "setrepeat",
    "set_alternate_endings": "setaltendings",
    "set_direction": "setdirection",
    "set_accent": "setaccent",
    "set_triplet_feel": "settripletfeel",
    # Batch 2-B2 (W1 second batch): tempo automation / lyrics
    "set_tempo_automation": "settempoautomation",
    "set_lyrics": "setlyrics",
    # Batch 2-B3 (W1 third batch): chord name + guitar diagram
    "set_chord": "setchord",
    "unset_chord": "unsetchord",
    # test-only SEH triggers (only Gp8HandM25-test.dll honours them; the production
    # DLL rejects them with invalid_request / unsupported_op and writes nothing)
    "seh": "seh",
    "seh_after_end": "seh_after_end",
}
_EDIT_ALLOWED_KEYS = {"op", "track", "staff", "bar", "voice", "beat", "note",
                      "stringNumber", "string", "fret", "dead", "rhythm", "dots",
                      "midi", "articulation", "accidental",
                      # task-53 techniques
                      "mode", "preset", "semitones", "points", "types",
                      "enabled", "checked", "preview", "tied", "scope", "mergeable",
                      # task-56 second-batch effects
                      "value", "speed", "delay", "pattern", "whammy_extend", "confirm_clear_notes",
                      # task-63 P0-A
                      "dynamic", "to", "text",
                      # B-001 tuplet v0.1
                      "beat_count", "ratio", "level", "compensation",
                      # Batch 2-B1
                      "start", "end", "count", "bar_end", "endings", "mask",
                      "direction", "directions", "clear", "accent", "anti_accent", "feel",
                      # Batch 2-B2
                      "position", "action", "bpm", "unit", "linear", "visible",
                      "line", "bar_offset", "clear_all",
                      # Batch 2-B3
                      "name", "type", "root", "bass", "diagram", "frets", "base_fret",
                      "show_diagram", "show_name", "show_fingering", "barres", "overwrite_notes"}
_STRUCT_ALLOWED_KEYS = _CATALOG_STRUCT_KEYS | set(_ANACRUSIS_SPEC["properties"])
_DOC_STRUCT_OPS = {"add_bars", "remove_bars", "set_tempo", "set_time_signature", "set_key_signature", "set_section",
                   _ANACRUSIS_OP}
_RHYTHM_NAMES = ("long", "dwhole", "whole", "half", "quarter", "eighth", "16th",
                 "32nd", "64th", "128th", "256th")
_NOTE_REQUIRED_OPS = {"set_fret", "set_note", "delete_note", "replace_note"}



_TECH_EXTRA_ALLOWED = {
    "bend": {"mode", "preset", "semitones", "points", "enabled", "checked", "mergeable"},
    "slide": {"types", "enabled", "checked", "string", "fret"},
    "hopo": {"enabled", "checked", "preview"},
    "palm": {"enabled", "checked", "mergeable"},
    "dead": {"enabled", "checked", "string", "fret"},
    "tie": {"tied", "enabled", "checked", "scope", "to"},
    "setdynamic": {"dynamic", "value", "enabled", "checked"},
    "setfreetext": {"text", "enabled", "checked"},
    "setgrace": {"mode", "enabled", "checked"},
    "settuplet": {"beat_count", "ratio", "level", "compensation"},
    **{t: {"mode", "enabled", "checked", "value", "speed", "delay"} for t in
       ("let_ring", "tapping_right", "tapping_left", "ornament", "vibrato", "pick_stroke",
        "golpe", "fadding", "wah", "slashed", "timer", "slap", "pop", "wide_vibrato",
        "beat_legato", "pick_scrape", "arpeggio", "brush", "rasgueado")},
    "harmonic": {"mode", "fret", "enabled", "checked"},
    "tremolo_picking": {"mode", "enabled", "checked"},
    "trill": {"fret", "speed", "enabled", "checked"},
    "whammy": {"mode", "semitones", "points", "whammy_extend", "enabled", "checked"},
    "dead_slapped": {"enabled", "checked", "confirm_clear_notes"},
    **{t: {"pattern", "beat_count", "mode", "enabled", "checked"} for t in
       ("pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
        "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern")},
}
_FX_TOKENS = {"let_ring", "tapping_right", "tapping_left", "ornament", "vibrato", "pick_stroke",
              "golpe", "fadding", "wah", "slashed", "timer", "slap", "pop", "wide_vibrato",
              "beat_legato", "pick_scrape", "arpeggio", "brush", "rasgueado",
              "harmonic", "tremolo_picking", "trill", "whammy", "dead_slapped",
              "pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
              "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern"}
_FX_NOTE_OPS = {"let_ring", "tapping_right", "tapping_left", "ornament", "vibrato", "pick_scrape",
                "harmonic", "trill"}
_BEND_MODES = {"bend", "bend_release", "pre_bend", "pre_bend_release", "hold", "release", "pre_bend_bend"}
_SLIDE_TYPES = {"shift_slide", "legato_slide", "slide_out_downwards", "slide_out_upwards",
                "slide_in_from_below", "slide_in_from_above"}

# ---- Batch 2-B1 (W1 first batch) name maps / helpers
_W1_BAR_OPS = {"set_repeat", "set_alternate_endings", "set_direction", "set_triplet_feel",
               "set_tempo_automation"}
_W1_OPS = _W1_BAR_OPS | {"set_accent"}
_TEMPO_UNIT_NAMES = {
    "eighth": 1, "quarter": 2, "quarter_dotted": 3, "dotted_quarter": 3,
    "half": 4, "half_dotted": 5, "dotted_half": 5,
    "1": 1, "2": 2, "3": 3, "4": 4, "5": 5,
}
# Chord::Type 0..28 canonical names (order = GP8 table) + aliases.
_CHORD_TYPE_NAMES = [
    "M", "m", "aug", "dim", "sus2", "sus4", "6", "m6", "7", "7M", "7M(#5)", "m7", "m7M",
    "Ø", "dim7", "7sus2", "7sus4", "7Msus2", "7Msus4", "5", "9", "7M9", "m9", "11",
    "7M11", "m11", "13", "7M13", "m13",
]
_CHORD_TYPE_ALIASES = {
    "major": 0, "maj": 0, "minor": 1, "min": 1, "augmented": 2, "diminished": 3,
    "half_diminished": 13, "half-diminished": 13, "ø": 13, "o": 13, "power": 19,
    "major7": 9, "maj7": 9, "minor7": 11, "m7b5": 13, "maj9": 21, "minor9": 22,
}


def _chord_type_id(val) -> int:
    if isinstance(val, bool):
        raise RpcError(-32602, "Invalid params: chord type must be a Chord::Type 0..28 or name")
    if isinstance(val, int):
        if val < 0 or val > 28:
            raise RpcError(-32602, "Invalid params: chord type must be 0..28 (got %r)" % (val,))
        return val
    if isinstance(val, str):
        s = val.strip()
        if s.isdigit():
            iv = int(s)
            if iv < 0 or iv > 28:
                raise RpcError(-32602, "Invalid params: chord type must be 0..28 (got %r)" % (val,))
            return iv
        if s in _CHORD_TYPE_NAMES:
            return _CHORD_TYPE_NAMES.index(s)
        k = s.lower()
        if k in _CHORD_TYPE_ALIASES:
            return int(_CHORD_TYPE_ALIASES[k])
        for i, nm in enumerate(_CHORD_TYPE_NAMES):
            if nm.lower() == k:
                return i
    raise RpcError(-32602, "Invalid params: unknown chord type %r (use Chord::Type 0..28, e.g. M/m/7/m7/7M/sus4/9/13)" % (val,))


def _chord_note_ok(s) -> bool:
    if not isinstance(s, str) or not (1 <= len(s) <= 3):
        return False
    if s[0].upper() not in "CDEFGAB":
        return False
    if len(s) == 1:
        return True
    if len(s) == 2:
        return s[1] in ("#", "b")
    return s[1] == s[2] and s[1] in ("#", "b")
_DIRECTION_MARK_NAMES = {
    "coda": 0, "double_coda": 1, "doublecoda": 1,
    "segno": 2, "segno_segno": 3, "segnosegno": 3,
    "fine": 4, "da_capo": 5, "dacapo": 5,
    "da_capo_al_coda": 6, "dacapoalcoda": 6,
    "da_capo_al_double_coda": 7, "dacapoaldoublecoda": 7,
    "da_capo_al_fine": 8, "dacapoalfine": 8,
    "da_segno": 9, "dasegno": 9,
    "da_segno_al_coda": 10, "dasegnoalcoda": 10,
    "da_segno_al_double_coda": 11, "dasegnoaldoublecoda": 11,
    "da_segno_al_fine": 12, "dasegnoalfine": 12,
    "da_segno_segno": 13, "dasegnosegno": 13,
    "da_segno_segno_al_coda": 14, "dasegnosegnoalcoda": 14,
    "da_segno_segno_al_double_coda": 15, "dasegnosegnoaldoublecoda": 15,
    "da_segno_segno_al_fine": 16, "dasegnosegnoalfine": 16,
    "da_coda": 17, "dacoda": 17,
    "da_double_coda": 18, "dadoublecoda": 18,
    "none": 20, "no_direction": 20, "nodirection": 20,
}
_TRIPLET_FEEL_NAMES = {
    "none": 0, "no_triplet_feel": 0, "notripletfeel": 0,
    "triplet_8th": 1, "triplet8th": 1, "triplet_16th": 2, "triplet16th": 2,
    "dotted_8th": 3, "dotted8th": 3, "dotted_16th": 4, "dotted16th": 4,
    "scottish_8th": 5, "scottish8th": 5, "scottish_16th": 6, "scottish16th": 6,
}
_ACCENT_FLAG_NAMES = {"staccato": 1, "staccatissimo": 2, "heavy": 4, "strong": 4,
                      "normal": 8, "tenuto": 16, "none": 0}
_ANTI_ACCENT_NAMES = {"none": 0, "soft": 1, "normal": 2, "strong": 3}

READ_BARS_FIELD_GROUPS = (
    "meta", "rhythm", "notes", "techniques", "chords", "effects", "duration_check",
)

CORE_TOOL_NAMES = frozenset({
    # Lifecycle & file safety (6)
    "gp8_status", "gp8_attach", "gp8_open", "gp8_reopen", "gp8_save", "gp8_backup",
    # Score read, state & edit (8)
    "gp8_get_score_summary", "gp8_read_bars", "gp8_get_document_state", "gp8_stack_state",
    "gp8_apply_edits", "gp8_undo", "gp8_redo", "gp8_add_track",
    # Audio export & track/sound setup (4)
    "gp8_export_wav", "gp8_set_track_meta", "gp8_list_soundbanks", "gp8_set_track_sound",
    # Self-discovery (2)
    "gp8_list_capabilities", "gp8_describe_capability",
})


def _compact_sentence(text: str, maxlen: int = 140) -> str:
    s = " ".join(str(text or "").split())
    if len(s) <= maxlen:
        return s
    idx = s.find(". ")
    if 20 <= idx <= maxlen:
        return s[:idx + 1]
    return s[:maxlen - 1].rstrip() + "..."


def _strip_nested_descriptions(node, level: int = 0):
    if isinstance(node, dict):
        out = {}
        for k, v in node.items():
            if k == "description" and level > 0:
                continue
            out[k] = _strip_nested_descriptions(v, level + 1)
        return out
    if isinstance(node, list):
        return [_strip_nested_descriptions(x, level) for x in node]
    return node


# Each compact description is a complete instruction, without native implementation detail.
_COMPACT_DESCRIPTIONS = {
    "gp8_get_score_summary": "Read score and revision with optional lint.",
    "gp8_read_bars": "Read 1-based bars. Filter with fields.",
    "gp8_get_changes": "Diff against an earlier revision snapshot.",
    "gp8_ping": "Ping the GP8 pipe.",
    "gp8_list_windows": "List GP8 windows and geometry.",
    "gp8_dump_actions": "Log Qt actions and shortcuts.",
    "gp8_dump_tree": "Dump the Qt widget tree.",
    "gp8_status": "Check GP8 and pipe status.",
    "gp8_stack_state": "Read undo/redo limits and counts.",
    "gp8_get_cursor_state": "Read cursor, selection and insert defaults.",
    "gp8_version_gate": "Check GP8 version and GPCore hash.",
    "gp8_get_document_state": "Read state and tabs. track and mix_compact=true require include_mix=true.",
    "gp8_apply_edits": "Guarded edits. See gp8_describe_capability. Pickup via structure_ops [{op:'set_anacrusis',enabled:bool}].",
    "gp8_undo": "Undo steps or request.",
    "gp8_redo": "Redo steps.",
    "gp8_backup": "Back up active .gp.",
    "gp8_attach": "Attach or activate a tab.",
    "gp8_open": "Open an isolated .gp copy.",
    "gp8_reopen": "Reload or close a managed tab.",
    "gp8_channelstrip_parameter": "Set track ChannelStrip parameter 0-15.",
    "gp8_effect_parameter": "Set effect parameter. Track -1 targets master.",
    "gp8_master_volume_pan": "Set master volume or pan.",
    "gp8_effect_bypass": "Set effect bypass. Track -1 targets master.",
    "gp8_set_track_meta": "Set track metadata, mix or MIDI.",
    "gp8_save": "Save. clear_undo clears both stacks on success.",
    "gp8_get_ui_state": "Read views, playback, stylesheet and transport.",
    "gp8_set_track_visibility": "Show or hide a track in score views. No undo.",
    "gp8_set_track_playback_state": "Set Default, Solo or Mute. No undo.",
    "gp8_transport_control": "Control playback, loop, seek, metronome or countdown.",
    "gp8_set_view_zoom": "Set zoom or policy. No undo.",
    "gp8_set_stylesheet": "1+ fields. clear resets. No undo.",
    "gp8_add_track": "Clone track with empty bars.",
    "gp8_list_soundbanks": "Find RSE patches.",
    "gp8_set_track_sound": "Set RSE slot 0-31.",
    "gp8_export_wav": "Render score, bars or track to WAV.",
    "gp8_list_capabilities": "Find capability IDs.",
    "gp8_describe_capability": "Get capability parameters and rules.",
    "gp8_list_effects": "Find AMOverloud effects.",
    "gp8_describe_effect": "Get effect parameters and presets.",
}


def compact_tool_schema(tool: dict) -> dict:
    """Return a token-lean copy of a tool declaration without mutating the source."""
    name = tool.get("name", "")
    out = {
        "name": name,
        "description": _COMPACT_DESCRIPTIONS.get(name) or _compact_sentence(tool.get("description", "")),
    }
    schema = _strip_nested_descriptions(tool.get("inputSchema") or {})
    props = schema.get("properties", {})
    # Keep explicit defaults for document state, save, reopen and stylesheet switches.
    # Other top-level defaults are documentation only. Leave nested op schemas alone.
    if name not in ("gp8_get_document_state", "gp8_save", "gp8_reopen", "gp8_set_stylesheet"):
        for prop in props.values():
            prop.pop("default", None)
    if name == "gp8_apply_edits":
        # Advertise the catalog enum. Per-op fields remain open and are checked by
        # the catalog at call time. Preserve both closed structure branches.
        op = props["edits"]["items"]["properties"]["op"]
        props["edits"] = {"type": "array", "maxItems": 200,
                          "items": {"type": "object", "required": ["op"],
                                    "additionalProperties": True, "properties": {"op": op}}}
        structure = props["structure_ops"]
        structure["items"] = _StructureItems(structure["items"])
    elif name == "gp8_get_document_state":
        schema.pop("if", None)
        schema.pop("then", None)
    elif name == "gp8_set_stylesheet":
        # The complete enums and at-least-one constraint are available through
        # gp8_describe_capability and are still enforced by the write handler.
        schema.pop("anyOf", None)
        props["document_id"].pop("pattern", None)
        for field in _STYLESHEET_FIELDS:
            props[field].pop("enum", None)
        schema.pop("additionalProperties", None)
    elif name == "gp8_set_track_sound":
        # Keep all types, required keys and annotations. The handler checks bounds
        # and unknown keys even when the compact schema omits them.
        for prop in props.values():
            prop.pop("minimum", None)
            prop.pop("maximum", None)
        schema.pop("additionalProperties", None)
    out["inputSchema"] = schema
    if "annotations" in tool:
        out["annotations"] = dict(tool["annotations"])
    return out


def select_tools(tools=None, *, toolset: str = "full", compact_schema: bool = False) -> list[dict]:
    """Select advertised tools for tools/list without mutating TOOLS."""
    if toolset not in ("full", "core"):
        raise ValueError("toolset must be 'full' or 'core' (got %r)" % (toolset,))
    src = TOOLS if tools is None else tools
    chosen = [t for t in src if toolset == "full" or t.get("name") in CORE_TOOL_NAMES]
    if compact_schema:
        return [compact_tool_schema(t) for t in chosen]
    return list(chosen)
