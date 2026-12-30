#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""gp8_handlers_score.py - read/write score handlers, validation and catalog handlers.

Covers score reading, gp8_apply_edits (argument validation + pipe command building),
get_changes, undo/redo, backup/save, add_track and the offline capability/effects catalog
tools. The pipe call itself goes through gp8_transport (live-lookup for test doubles).
"""
from __future__ import annotations

import math
import os
import sys
from fractions import Fraction

_HERE = os.path.dirname(os.path.abspath(__file__))
_CATALOG_DIR = os.environ.get("GP8_CATALOG_DIR") or os.path.join(os.path.dirname(_HERE), "catalog")
if _CATALOG_DIR not in sys.path:
    sys.path.insert(0, _CATALOG_DIR)
import gp8_catalog_mcp as _catalog_mcp
from gp8_catalog import _format_validation_error
import gp8_effects_catalog as _effects_catalog

import gp8_transport as _T
from gp8_transport import (RpcError, PipeFailure, live_call, _tool_content,
                           pipe_failure_result, post_process_pipe_payload, _resolve_pid)
from gp8_lifecycle import _require_strict_bool
from gp8_tool_schemas import (
    _ALLOWED_ARGS, _WRITE_TOOLS, _EDIT_OP_MAP, _EDIT_ALLOWED_KEYS, _CATALOG_STRUCT_KEYS,
    _DOC_STRUCT_OPS, _ANACRUSIS_OP, _ANACRUSIS_SPEC,
    _RHYTHM_NAMES, _NOTE_REQUIRED_OPS, _TECH_EXTRA_ALLOWED, _FX_TOKENS,
    _FX_NOTE_OPS, _BEND_MODES, _SLIDE_TYPES, _W1_BAR_OPS, _W1_OPS, _TEMPO_UNIT_NAMES,
    _CHORD_TYPE_NAMES, _CHORD_TYPE_ALIASES, _DIRECTION_MARK_NAMES, _TRIPLET_FEEL_NAMES,
    _ACCENT_FLAG_NAMES, _ANTI_ACCENT_NAMES, READ_BARS_FIELD_GROUPS,
)



def _no_whitespace(s: str) -> bool:
    return bool(s) and not any(ch.isspace() for ch in s)


def _is_int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _scope_list(spec, name: str, lo: int, hi: int, max_items: int) -> str:
    """Validate a scope field (list of ints or 'all') and return the pipe token."""
    if spec is None or spec == "all":
        return "all"
    if not isinstance(spec, list):
        raise RpcError(-32602, "Invalid params: target_scope.%s must be an array of integers or 'all'" % name)
    if len(spec) > max_items:
        raise RpcError(-32602, "Invalid params: target_scope.%s has too many entries" % name)
    clean = []
    for v in spec:
        if not _is_int(v) or v < lo or v > hi:
            raise RpcError(-32602, "Invalid params: target_scope.%s entries must be integers in %d..%d"
                           % (name, lo, hi))
        clean.append(int(v))
    if not clean:
        raise RpcError(-32602, "Invalid params: target_scope.%s must not be an empty array; omit it or pass 'all'" % name)
    return ",".join(str(v) for v in clean)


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


def _w1_norm(s):
    return str(s).strip().lower().replace(" ", "_").replace("-", "_")


def _w1_lookup_name(v, table, what, lo, hi):
    if isinstance(v, bool):
        raise RpcError(-32602, "Invalid params: %s must be a name or integer %d..%d" % (what, lo, hi))
    if isinstance(v, int):
        if v < lo or v > hi:
            raise RpcError(-32602, "Invalid params: %s out of range (%d..%d)" % (what, lo, hi))
        return int(v)
    if isinstance(v, str):
        k = _w1_norm(v)
        if k in table:
            return int(table[k])
        k2 = k.replace("_", "")
        if k2 in table:
            return int(table[k2])
        try:
            iv = int(k)
            if lo <= iv <= hi:
                return iv
        except ValueError:
            pass
    raise RpcError(-32602, "Invalid params: unknown %s %r" % (what, v))


def _w1_accent_mask(v):
    """Resolve an accent spec (name / int / list) to a 1..16 | 0 bitmask."""
    if isinstance(v, (list, tuple)):
        m = 0
        for item in v:
            m |= _w1_accent_mask(item)
        return m
    if isinstance(v, bool):
        raise RpcError(-32602, "Invalid params: accent must be a flag name, integer 0..31, or list")
    if isinstance(v, int):
        if v < 0 or v > 31:
            raise RpcError(-32602, "Invalid params: accent integer must be 0..31 (bits 1/2/4/8/16)")
        return int(v)
    if isinstance(v, str):
        k = _w1_norm(v)
        if "+" in k or "," in k:
            m = 0
            parts = [p for p in k.replace(",", "+").split("+") if p.strip()]
            if not parts:
                return 0
            for p in parts:
                m |= _w1_accent_mask(p.strip())
            return m
        if k in _ACCENT_FLAG_NAMES:
            return int(_ACCENT_FLAG_NAMES[k])
        try:
            iv = int(k)
            if 0 <= iv <= 31:
                return iv
        except ValueError:
            pass
    raise RpcError(-32602, "Invalid params: unknown accent flag %r (use staccato/staccatissimo/heavy/normal/tenuto/none, '+' joined for combinations, or a bitmask 0..31)" % (v,))


def _w1_bits(mask):
    return "+".join(str(b) for b in (1, 2, 4, 8, 16) if mask & b)


def _fmt_num(v):
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        raise RpcError(-32602, "Invalid params: technique numeric field must be a number")
    if isinstance(v, int):
        return str(v)
    return ("%.6f" % float(v)).rstrip("0").rstrip(".") or "0"


def _tech_extra(e: dict, token: str) -> str:
    allowed = _TECH_EXTRA_ALLOWED[token]
    bad = set(e) - {"op", "track", "staff", "bar", "voice", "beat", "note"} - allowed
    if bad:
        raise RpcError(-32602, "Invalid params: technique %s does not accept field(s): %s"
                       % (e.get("op"), ", ".join(sorted(bad))))
    parts = []

    def add_bool(k):
        if k in e:
            v = e[k]
            if not isinstance(v, bool):
                raise RpcError(-32602, "Invalid params: %s must be boolean" % k)
            parts.append("%s=%d" % (k, 1 if v else 0))

    def add_int(k):
        if k in e:
            v = e[k]
            if not _is_int(v):
                raise RpcError(-32602, "Invalid params: %s must be an integer" % k)
            parts.append("%s=%d" % (k, int(v)))

    if token in _FX_TOKENS:
        add_bool("enabled")
        add_bool("checked")
        if "mode" in e:
            v = e["mode"]
            if not isinstance(v, str) or not v:
                raise RpcError(-32602, "Invalid params: %s.mode must be a non-empty string" % token)
            parts.append("mode=" + v)
        add_int("value")
        add_int("speed")
        if "delay" in e:
            parts.append("delay=" + _fmt_num(e["delay"]))
        if token == "harmonic" and "fret" in e:
            parts.append("harmonic_fret=" + _fmt_num(e["fret"]))
        if token == "trill":
            if "fret" in e:
                fv = e["fret"]
                if not _is_int(fv) or fv < 0 or fv > 48:
                    raise RpcError(-32602, "Invalid params: trill.fret must be an integer 0..48")
                parts.append("trill_fret=%d" % int(fv))
            if "speed" in e:
                sv = e["speed"]
                if not _is_int(sv) or sv < 1 or sv > 128:
                    raise RpcError(-32602, "Invalid params: trill.speed must be an integer 1..128")
                parts.append("trill_speed=%d" % int(sv))
        if token == "whammy":
            if "semitones" in e:
                parts.append("semitones=" + _fmt_num(e["semitones"]))
            if "points" in e:
                pts = e["points"]
                if not isinstance(pts, list):
                    raise RpcError(-32602, "Invalid params: whammy.points must be an array")
                out = []
                for idx_p, pt in enumerate(pts):
                    if not isinstance(pt, dict) or set(pt) != {"pos_pct", "semitones"}:
                        raise RpcError(-32602, "Invalid params: whammy.points[%d] must have pos_pct and semitones" % idx_p)
                    out.append(_fmt_num(pt["pos_pct"]) + ":" + _fmt_num(pt["semitones"]))
                parts.append("points=" + "~".join(out))
            add_bool("whammy_extend")
        if token == "dead_slapped":
            add_bool("confirm_clear_notes")
        if token in ("pick_stroke_pattern", "pick_stroke_default_pattern", "arpeggio_pattern",
                     "brush_pattern", "golpe_pattern", "wah_pattern", "bass_attack_pattern"):
            add_int("beat_count")
            if "pattern" in e:
                pat = e["pattern"]
                if not isinstance(pat, list) or not pat:
                    raise RpcError(-32602, "Invalid params: %s.pattern must be a non-empty array" % token)
                _pat_maps = {
                    "pick_stroke_pattern": {"none": 0, "up": 1, "down": 2},
                    "arpeggio_pattern": {"none": 0, "up": 1, "down": 2},
                    "brush_pattern": {"none": 0, "up": 1, "down": 2},
                    "golpe_pattern": {"none": 0, "thumb": 1, "finger": 2},
                    "wah_pattern": {"none": 0, "closed": 1, "opened": 2},
                    "bass_attack_pattern": {"slap": 0, "slapped": 0, "pop": 1, "popped": 1, "none": 2},
                }
                pm = _pat_maps.get(token, {})
                nums = []
                for item in pat:
                    if isinstance(item, bool):
                        raise RpcError(-32602, "Invalid params: %s.pattern entries must be string or int" % token)
                    if isinstance(item, int):
                        nums.append(str(item))
                    elif isinstance(item, str) and item.lower() in pm:
                        nums.append(str(pm[item.lower()]))
                    else:
                        raise RpcError(-32602, "Invalid params: unknown %s.pattern entry %r" % (token, item))
                parts.append("pattern=" + "+".join(nums))
        return "|".join(parts)

    if token == "setdynamic":
        add_bool("enabled"); add_bool("checked")
        val = None
        if "dynamic" in e:
            d = e["dynamic"]
            names = {"ppp": 5, "pp": 6, "p": 7, "mp": 8, "mf": 9, "f": 10, "ff": 11, "fff": 12}
            if isinstance(d, bool):
                raise RpcError(-32602, "Invalid params: set_dynamic.dynamic must be ppp..fff or 5..12")
            if isinstance(d, int):
                val = d
            elif isinstance(d, str) and d.lower() in names:
                val = names[d.lower()]
            else:
                raise RpcError(-32602, "Invalid params: set_dynamic.dynamic must be ppp..fff or 5..12")
        if "value" in e:
            v = e["value"]
            if not _is_int(v) or v < 5 or v > 12:
                raise RpcError(-32602, "Invalid params: set_dynamic.value must be an integer 5..12")
            if val is not None and val != v:
                raise RpcError(-32602, "Invalid params: set_dynamic dynamic/value conflict")
            val = v
        if val is None:
            raise RpcError(-32602, "Invalid params: set_dynamic requires dynamic (ppp..fff) or value 5..12")
        parts.append("value=%d" % val)
        return "|".join(parts)
    if token == "setfreetext":
        add_bool("enabled"); add_bool("checked")
        if "text" not in e or not isinstance(e["text"], str):
            raise RpcError(-32602, "Invalid params: set_free_text requires text (string; empty clears)")
        parts.append("text_hex=" + e["text"].encode("utf-8").hex())
        return "|".join(parts)
    if token == "setgrace":
        add_bool("enabled"); add_bool("checked")
        if "mode" in e:
            m = e["mode"]
            if not isinstance(m, str) or m not in ("on_beat", "before_beat", "none"):
                raise RpcError(-32602, "Invalid params: grace_notes.mode must be on_beat/before_beat/none")
            parts.append("mode=" + m)
        return "|".join(parts)
    if token == "settuplet":
        bc = e.get("beat_count")
        if not _is_int(bc) or bc < 1 or bc > 256:
            raise RpcError(-32602, "Invalid params: tuplet_group_size_mismatch: beat_count must be an integer")
        parts.append("beat_count=%d" % int(bc))
        rat = e.get("ratio")
        if isinstance(rat, dict) and _is_int(rat.get("num")) and _is_int(rat.get("den")):
            rat_s = "%d:%d" % (int(rat["num"]), int(rat["den"]))
        elif isinstance(rat, str) and rat and _no_whitespace(rat) and not any(c in rat for c in ",;|="):
            rat_s = rat
        else:
            raise RpcError(-32602, "Invalid params: tuplet_ratio_invalid: ratio must be 'num:den' or {num,den}")
        parts.append("ratio=" + rat_s)
        lvl = e.get("level", "primary")
        if _is_int(lvl):
            lvl_s = "primary" if lvl == 0 else ("secondary" if lvl == 1 else str(lvl))
        elif isinstance(lvl, str) and lvl and _no_whitespace(lvl) and not any(c in lvl for c in ",;|="):
            lvl_s = lvl
        else:
            raise RpcError(-32602, "Invalid params: tuplet_level_unsupported: level must be 'primary'")
        parts.append("level=" + lvl_s)
        comp = e.get("compensation", "preexisting")
        if not isinstance(comp, str) or comp not in ("preexisting", "auto_add_rest"):
            raise RpcError(-32602, "Invalid params: compensation must be 'preexisting' or 'auto_add_rest'")
        parts.append("compensation=" + comp)
        return "|".join(parts)

    if token == "bend":
        for k in ("mode", "preset"):
            if k in e:
                v = e[k]
                if not isinstance(v, str) or v not in _BEND_MODES:
                    raise RpcError(-32602, "Invalid params: bend.%s must be one of %s" % (k, sorted(_BEND_MODES)))
                parts.append("%s=%s" % (k, v))
        if "semitones" in e:
            parts.append("semitones=" + _fmt_num(e["semitones"]))
        if "points" in e:
            pts = e["points"]
            if not isinstance(pts, list):
                raise RpcError(-32602, "Invalid params: bend.points must be an array")
            out = []
            for i, p in enumerate(pts):
                if not isinstance(p, dict):
                    raise RpcError(-32602, "Invalid params: bend.points[%d] must be an object" % i)
                if set(p) != {"pos_pct", "semitones"}:
                    raise RpcError(-32602, "Invalid params: bend.points[%d] must have exactly pos_pct and semitones" % i)
                out.append(_fmt_num(p["pos_pct"]) + ":" + _fmt_num(p["semitones"]))
            parts.append("points=" + "~".join(out))
        add_bool("enabled"); add_bool("checked"); add_bool("mergeable")
    elif token == "slide":
        if "types" in e:
            ts = e["types"]
            if isinstance(ts, str):
                ts = [ts]
            if not isinstance(ts, list):
                raise RpcError(-32602, "Invalid params: slide.types must be an array of strings or a string")
            clean = []
            for t in ts:
                if not isinstance(t, str) or t not in _SLIDE_TYPES:
                    raise RpcError(-32602, "Invalid params: slide.types entries must be one of %s" % sorted(_SLIDE_TYPES))
                clean.append(t)
            parts.append("types=" + "+".join(clean))
        add_bool("enabled"); add_bool("checked"); add_int("string"); add_int("fret")
    elif token == "hopo":
        add_bool("enabled"); add_bool("checked"); add_bool("preview")
    elif token == "palm":
        add_bool("enabled"); add_bool("checked"); add_bool("mergeable")
    elif token == "dead":
        add_bool("enabled"); add_bool("checked"); add_int("string"); add_int("fret")
    elif token == "tie":
        add_bool("tied"); add_bool("enabled"); add_bool("checked")
        if "scope" in e:
            sc = e["scope"]
            if sc not in ("note", "beat"):
                raise RpcError(-32602, "Invalid params: tie.scope must be 'note' or 'beat'")
            parts.append("scope=" + sc)
        if "to" in e:
            to = e["to"]
            if not isinstance(to, dict):
                raise RpcError(-32602, "Invalid params: tie.to must be an object")
            allowed_to = {"track", "staff", "bar", "voice", "beat", "note", "midi", "string", "fret"}
            bad_to = set(to) - allowed_to
            if bad_to:
                raise RpcError(-32602, "Invalid params: tie.to unknown field(s): %s" % ", ".join(sorted(bad_to)))
            for k, lo, hi in (("track", 0, 10000), ("staff", 1, 100), ("bar", 1, 200000),
                              ("voice", 1, 4), ("beat", 0, 100000), ("note", 0, 10000),
                              ("midi", 0, 127), ("string", 0, 64), ("fret", 0, 100)):
                if k in to:
                    v = to[k]
                    if not _is_int(v) or v < lo or v > hi:
                        raise RpcError(-32602, "Invalid params: tie.to.%s must be an integer %d..%d" % (k, lo, hi))
                    parts.append("to_%s=%d" % (k, v))
            if "beat" not in to:
                raise RpcError(-32602, "Invalid params: tie.to.beat is required when tie.to is provided")
    return "|".join(parts) if parts else "-"


def _build_apply_edits_args(out: dict):
    """Validate gp8_apply_edits args and build the pipe command body.

    Returns (command, legacy_string_used).
    """
    doc = out.get("document_id")
    rev = out.get("expected_revision")
    rid = out.get("request_id")
    for key, val in (("document_id", doc), ("expected_revision", rev), ("request_id", rid)):
        if not isinstance(val, str) or not _no_whitespace(val):
            raise RpcError(-32602, "Invalid params: %s must be a non-empty string without whitespace" % key)
    if len(rid) > 128:
        raise RpcError(-32602, "Invalid params: request_id must be <= 128 characters")
    if any(ch in rid for ch in ",;"):
        raise RpcError(-32602, "Invalid params: request_id must not contain ',' or ';'")
    scope = out.get("target_scope")
    if not isinstance(scope, dict):
        raise RpcError(-32602, "Invalid params: target_scope must be an object")
    scope_unknown = set(scope) - {"tracks", "bar_from", "bar_to", "staffs", "voices"}
    if scope_unknown:
        raise RpcError(-32602, "Invalid params: unknown target_scope field(s): %s"
                       % ", ".join(sorted(scope_unknown)))
    for key in ("bar_from", "bar_to"):
        v = scope.get(key)
        if not _is_int(v) or v < 1:
            raise RpcError(-32602, "Invalid params: target_scope.%s must be an integer >= 1" % key)
    if scope["bar_to"] < scope["bar_from"]:
        raise RpcError(-32602, "Invalid params: target_scope.bar_to must be >= bar_from")
    if scope["bar_to"] - scope["bar_from"] > 20000:
        raise RpcError(-32602, "Invalid params: target_scope bar range is too large (> 20000 bars)")
    tracks_spec = _scope_list(scope.get("tracks"), "tracks", 0, 10000, 64)
    staffs_spec = _scope_list(scope.get("staffs"), "staffs", 1, 100, 16)
    voices_spec = _scope_list(scope.get("voices"), "voices", 1, 4, 4)
    protect = out.get("protect")
    if protect is not None and not isinstance(protect, dict):
        raise RpcError(-32602, "Invalid params: protect must be an object if provided")

    structure_ops = out.get("structure_ops")
    if structure_ops is None:
        structure_ops = []
    if not isinstance(structure_ops, list):
        raise RpcError(-32602, "Invalid params: structure_ops must be an array")
    if len(structure_ops) > 200:
        raise RpcError(-32602, "Invalid params: structure_ops has more than 200 entries")
    undo_policy = out.get("undo_policy")
    if undo_policy is None:
        undo_policy = "two_phase" if structure_ops else "single_macro"
    if undo_policy not in ("single_macro", "two_phase", "two_phase_waves"):
        raise RpcError(-32602, "Invalid params: unsupported_parameter 'undo_policy': only 'single_macro', 'two_phase' and 'two_phase_waves' are supported (per_bar/per_section are not supported)")
    if structure_ops and undo_policy == "single_macro":
        raise RpcError(-32602, "Invalid params: unsupported_parameter 'undo_policy': two_phase or two_phase_waves is required when structure_ops is present")

    edits = out.get("edits")
    if edits is None:
        edits = []
    if not isinstance(edits, list):
        raise RpcError(-32602, "Invalid params: edits must be an array")
    if not edits and not structure_ops:
        raise RpcError(-32602, "Invalid params: edits must be a non-empty array")
    if len(edits) > 500:
        raise RpcError(-32602, "Invalid params: edits has more than 500 entries")

    struct_tokens = []
    for i, s in enumerate(structure_ops):
        if not isinstance(s, dict):
            raise RpcError(-32602, "Invalid params: structure_ops[%d] must be an object" % i)
        op = s.get("op")
        allowed = {"op", *_ANACRUSIS_SPEC["properties"]} if op == _ANACRUSIS_OP else _CATALOG_STRUCT_KEYS
        unknown = set(s) - allowed
        if unknown:
            raise RpcError(-32602, "Invalid params: unknown field(s) in structure_ops[%d]: %s"
                           % (i, ", ".join(sorted(unknown))))
        if not isinstance(op, str) or (op not in ("create_beat", "remove_beat", "seh", "sleep")
                                      and op not in _DOC_STRUCT_OPS):
            raise RpcError(-32602, "Invalid params: structure_ops[%d].op must be one of %s"
                           % (i, ", ".join(sorted({"create_beat", "remove_beat"} | _DOC_STRUCT_OPS))))
        if op in _DOC_STRUCT_OPS:
            if op == _ANACRUSIS_OP:
                enabled = _require_strict_bool("structure_ops[%d].enabled" % i, s.get("enabled"))
                struct_tokens.append("%s,%d,0,0,0,-,0" % (_ANACRUSIS_SPEC["pipe_token"], int(enabled)))
            elif op == "add_bars":
                idx = s.get("index")
                cnt = s.get("count")
                if not _is_int(cnt) or cnt < 1 or cnt > 64:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].count must be an integer 1..64" % i)
                if idx is None:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].index is required (0-based insertion index; masterBarCount appends)" % i)
                if not _is_int(idx) or idx < 0 or idx > 1000000:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].index must be an integer 0..1000000" % i)
                struct_tokens.append("addbars,%d,%d,0,0,0,-,0" % (int(idx), int(cnt)))
            elif op == "remove_bars":
                fst = s.get("first")
                lst = s.get("last")
                if not _is_int(fst) or not _is_int(lst) or fst < 1 or lst < fst or lst > 1000000:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] remove_bars requires 1-based first/last with first<=last" % i)
                struct_tokens.append("removebars,%d,%d,0,0,0,-,0" % (int(fst), int(lst)))
            elif op == "set_tempo":
                bpm = s.get("bpm")
                if isinstance(bpm, bool) or not isinstance(bpm, (int, float)) or float(bpm) < 10 or float(bpm) > 500:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].bpm must be a number 10..500" % i)
                unit = s.get("unit", 2)
                if not _is_int(unit) or unit < 0 or unit > 5:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].unit must be an integer 0..5 (0=None,1=Eighth,2=Quarter,3=QuarterDotted,4=Half,5=HalfDotted)" % i)
                label = s.get("label", "")
                if label is None:
                    label = ""
                if not isinstance(label, str) or len(label) > 15 or any(ch in ",;|" or ord(ch) < 0x20 or ord(ch) > 0x7e for ch in label):
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].label must be <=15 printable ASCII chars without comma/semicolon/pipe" % i)
                struct_tokens.append("settempo,%d,%d,%s,0,0,-,0" % (int(unit), int(round(float(bpm) * 1000.0)), label or "-"))
            elif op == "set_time_signature":
                fb, tb, num, den = s.get("bar_from"), s.get("bar_to"), s.get("numerator"), s.get("denominator")
                if not all(_is_int(v) for v in (fb, tb, num, den)) or fb < 1 or tb < fb or tb > 1000000:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] set_time_signature requires 1-based bar_from/bar_to with bar_from<=bar_to" % i)
                if num < 1 or num > 64 or den < 1 or den > 64 or (den & (den - 1)) != 0:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] numerator 1..64 and denominator power of two 1..64 required" % i)
                struct_tokens.append("settimesig,%d,%d,%d,%d,0,-,0" % (int(fb), int(tb), int(num), int(den)))
            elif op == "set_key_signature":
                fb, tb = s.get("bar_from"), s.get("bar_to")
                acc = s.get("accidental_count")
                maj = s.get("is_major")
                trans = s.get("transpose_as_sharps", True)
                if not _is_int(fb) or not _is_int(tb) or fb < 1 or tb < fb or tb > 1000000:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] set_key_signature requires 1-based bar_from/bar_to with bar_from<=bar_to" % i)
                if not _is_int(acc) or acc < -7 or acc > 7:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].accidental_count must be an integer -7..7" % i)
                if not isinstance(maj, bool):
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].is_major must be boolean" % i)
                if not isinstance(trans, bool):
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].transpose_as_sharps must be boolean" % i)
                struct_tokens.append("setkeysig,%d,%d,%d,%d,%d,-,0" % (int(fb), int(tb), int(acc), 1 if maj else 0, 1 if trans else 0))
            elif op == "set_section":
                bar = s.get("bar")
                if not _is_int(bar) or bar < 1 or bar > 1000000:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].bar must be 1-based 1..1000000" % i)
                present = s.get("present", True)
                if not isinstance(present, bool):
                    raise RpcError(-32602, "Invalid params: structure_ops[%d].present must be boolean" % i)
                letter = s.get("letter", "")
                text = s.get("text", "")
                if not isinstance(letter, str) or not isinstance(text, str):
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] set_section letter/text must be strings" % i)
                if "]]>" in letter or "]]>" in text:
                    raise RpcError(-32602, "Invalid params: structure_ops[%d] set_section letter/text must not contain ]]> " % i)
                struct_tokens.append("setsection,%d,%d,%s,%s,0,-,0" % (
                    int(bar), 1 if present else 0,
                    letter.encode("utf-8").hex() or "-", text.encode("utf-8").hex() or "-"))
            continue
        for key, lo, hi in (("track", 0, 10000), ("staff", 1, 100), ("bar", 1, 200000),
                            ("voice", 1, 4), ("beat", 0, 100000)):
            v = s.get(key)
            if not _is_int(v) or v < lo or v > hi:
                raise RpcError(-32602, "Invalid params: structure_ops[%d].%s must be an integer in %d..%d"
                               % (i, key, lo, hi))
        if op in ("seh", "sleep"):
            struct_tokens.append("%s,%d,%d,%d,%d,%d,-,0" % (
                op, int(s["track"]), int(s["staff"]), int(s["bar"]), int(s["voice"]), int(s["beat"])))
        elif op == "create_beat":
            rhythm = s.get("rhythm")
            if rhythm not in _RHYTHM_NAMES:
                raise RpcError(-32602, "Invalid params: structure_ops[%d].rhythm must be one of %s"
                               % (i, ", ".join(_RHYTHM_NAMES)))
            dots = s.get("dots", 0)
            if dots is None:
                dots = 0
            if not _is_int(dots) or dots < 0 or dots > 3:
                raise RpcError(-32602, "Invalid params: structure_ops[%d].dots must be an integer 0..3" % i)
            struct_tokens.append("createbeat,%d,%d,%d,%d,%d,%s,%d" % (
                int(s["track"]), int(s["staff"]), int(s["bar"]), int(s["voice"]),
                int(s["beat"]), rhythm, int(dots)))
        else:
            if "rhythm" in s or "dots" in s:
                raise RpcError(-32602, "Invalid params: structure_ops[%d] remove_beat must not have rhythm/dots" % i)
            struct_tokens.append("removebeat,%d,%d,%d,%d,%d,-,0" % (
                int(s["track"]), int(s["staff"]), int(s["bar"]), int(s["voice"]), int(s["beat"])))

    edit_tokens = []
    legacy_used = False
    for i, e in enumerate(edits):
        if not isinstance(e, dict):
            raise RpcError(-32602, "Invalid params: edits[%d] must be an object" % i)
        e = dict(e)
        unknown = set(e) - _EDIT_ALLOWED_KEYS
        if unknown:
            raise RpcError(-32602, "Invalid params: unknown field(s) in edits[%d]: %s"
                           % (i, ", ".join(sorted(unknown))))
        op = e.get("op")
        if op not in _EDIT_OP_MAP:
            raise RpcError(-32602, "Invalid params: edits[%d].op must be one of %s"
                           % (i, ", ".join(sorted(_EDIT_OP_MAP))))
        if op in _W1_BAR_OPS:
            # bar-level ops only need bar; fill token fields with harmless defaults
            for _k, _dv in (("track", 0), ("staff", 1), ("voice", 1), ("beat", 0)):
                if _k not in e:
                    e[_k] = _dv
        if op == "set_lyrics":
            # track-level op: fill wire-only defaults; bar defaults to 1 (semantic target_scope
            # for set_lyrics is: tracks include the target track, bar range includes bar 1)
            for _k, _dv in (("bar", 1), ("staff", 1), ("voice", 1), ("beat", 0)):
                if _k not in e:
                    e[_k] = _dv
        if op == "unset_chord":
            if "voice" not in e:
                e["voice"] = 1
            _be = e.get("bar_end")
            _is_range = (isinstance(_be, int) and not isinstance(_be, bool)
                         and isinstance(e.get("bar"), int) and _be > e.get("bar"))
            if "beat" not in e:
                if _is_range:
                    e["beat"] = 0
                else:
                    raise RpcError(-32602, "Invalid params: edits[%d] unset_chord requires beat for a single-beat clear (or bar_end > bar for a range clear)" % i)
        for key, lo, hi in (("track", 0, 10000), ("staff", 1, 100), ("bar", 1, 200000),
                            ("voice", 1, 4), ("beat", 0, 100000)):
            v = e.get(key)
            if not _is_int(v) or v < lo or v > hi:
                raise RpcError(-32602, "Invalid params: edits[%d].%s must be an integer in %d..%d"
                               % (i, key, lo, hi))
        if op in _W1_OPS:
            if op in _W1_BAR_OPS:
                allowed_op_keys = {
                    "set_repeat": {"op", "bar", "start", "end", "count"},
                    "set_alternate_endings": {"op", "bar", "bar_end", "endings", "mask", "mergeable"},
                    "set_direction": {"op", "bar", "bar_end", "direction", "directions", "clear"},
                    "set_triplet_feel": {"op", "bar", "bar_end", "feel"},
                    "set_tempo_automation": {"op", "bar", "position", "action", "clear",
                                             "bpm", "unit", "linear", "visible"},
                }[op]
                bad_op = set(e) - allowed_op_keys - {"track", "staff", "voice", "beat"}
                if bad_op:
                    raise RpcError(-32602, "Invalid params: edits[%d] (%s) does not accept field(s): %s"
                                   % (i, op, ", ".join(sorted(bad_op))))
            else:
                allowed_op_keys = {"op", "track", "staff", "bar", "voice", "beat", "note",
                                   "accent", "anti_accent", "enabled", "checked"}
                bad_op = set(e) - allowed_op_keys
                if bad_op:
                    raise RpcError(-32602, "Invalid params: edits[%d] (%s) does not accept field(s): %s"
                                   % (i, op, ", ".join(sorted(bad_op))))

            if op == "set_repeat":
                if "start" not in e and "end" not in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_repeat requires start and/or end" % i)
                parts = []
                for k in ("start", "end"):
                    if k in e:
                        if not isinstance(e[k], bool):
                            raise RpcError(-32602, "Invalid params: edits[%d].%s must be boolean" % (i, k))
                        parts.append("%s=%d" % (k, 1 if e[k] else 0))
                end_true = e.get("end") is True
                if "count" in e:
                    cv = e["count"]
                    if not _is_int(cv) or cv < 0 or cv > 100000:
                        raise RpcError(-32602, "Invalid params: edits[%d].count must be an integer >= 0" % i)
                    if not end_true:
                        raise RpcError(-32602, "Invalid params: edits[%d].count requires end=true" % i)
                    if cv < 2:
                        raise RpcError(-32602, "Invalid params: edits[%d].count must be >= 2 when end=true" % i)
                    parts.append("count=%d" % int(cv))
                elif end_true:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_repeat end=true requires count >= 2" % i)
                edit_tokens.append("setrepeat,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                    int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]),
                    "|".join(parts)))
                continue

            if op == "set_alternate_endings":
                bar = e["bar"]
                bar_end = e.get("bar_end")
                if bar_end is not None:
                    if not _is_int(bar_end) or bar_end < bar or bar_end > 200000:
                        raise RpcError(-32602, "Invalid params: edits[%d].bar_end must be an integer >= bar" % i)
                has_endings = "endings" in e
                has_mask = "mask" in e
                if has_endings == has_mask:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_alternate_endings requires exactly one of endings or mask" % i)
                if has_endings:
                    ev = e["endings"]
                    if not isinstance(ev, list):
                        raise RpcError(-32602, "Invalid params: edits[%d].endings must be an array of integers 1..8" % i)
                    mask = 0
                    for item in ev:
                        if not _is_int(item) or item < 1 or item > 8:
                            raise RpcError(-32602, "Invalid params: edits[%d].endings entries must be integers 1..8" % i)
                        mask |= (1 << (int(item) - 1))
                else:
                    mv = e["mask"]
                    if not _is_int(mv) or mv < 0 or mv > 255:
                        raise RpcError(-32602, "Invalid params: edits[%d].mask must be an integer 0..255 (bit8+ rejected)" % i)
                    mask = int(mv)
                if "mergeable" in e:
                    if not isinstance(e["mergeable"], bool):
                        raise RpcError(-32602, "Invalid params: edits[%d].mergeable must be boolean" % i)
                    if e["mergeable"]:
                        raise RpcError(-32602, "Invalid params: edits[%d].mergeable=true is not supported (must be false)" % i)
                extra = "mask=%d" % mask
                if bar_end is not None:
                    extra += "|bar_end=%d" % int(bar_end)
                edit_tokens.append("setaltendings,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                    int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]), extra))
                continue

            if op == "set_direction":
                bar = e["bar"]
                bar_end = e.get("bar_end")
                has_dir = "direction" in e
                has_dirs = "directions" in e
                clear = e.get("clear", False)
                if not isinstance(clear, bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].clear must be boolean" % i)
                if sum(1 for x in (has_dir, has_dirs, clear) if x) != 1:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_direction requires exactly one of direction, directions, or clear=true" % i)
                if bar_end is not None:
                    if not _is_int(bar_end) or bar_end < bar or bar_end > 200000:
                        raise RpcError(-32602, "Invalid params: edits[%d].bar_end must be an integer >= bar" % i)
                    if not clear:
                        raise RpcError(-32602, "Invalid params: edits[%d].bar_end is only valid with clear=true" % i)
                parts = []
                if clear:
                    parts.append("clear=1")
                    if bar_end is not None:
                        parts.append("bar_end=%d" % int(bar_end))
                elif has_dir:
                    mk = _w1_lookup_name(e["direction"], _DIRECTION_MARK_NAMES, "direction", 0, 20)
                    if mk == 19:
                        raise RpcError(-32602, "Invalid params: edits[%d] direction mark 19 is invalid" % i)
                    parts.append("mark=%d" % mk)
                else:
                    dv = e["directions"]
                    if not isinstance(dv, list):
                        raise RpcError(-32602, "Invalid params: edits[%d].directions must be an array" % i)
                    marks = []
                    for item in dv:
                        mk = _w1_lookup_name(item, _DIRECTION_MARK_NAMES, "direction", 0, 20)
                        if mk == 19 or mk == 20:
                            raise RpcError(-32602, "Invalid params: edits[%d].directions entries must be marks 0..18 (use clear for 20)" % i)
                        if mk not in marks:
                            marks.append(mk)
                    parts.append("marks=" + "+".join(str(m) for m in marks))
                edit_tokens.append("setdirection,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                    int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]),
                    "|".join(parts)))
                continue

            if op == "set_triplet_feel":
                if "feel" not in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_triplet_feel requires feel (0..6 or name)" % i)
                feel = _w1_lookup_name(e["feel"], _TRIPLET_FEEL_NAMES, "feel", 0, 6)
                bar = e["bar"]
                bar_end = e.get("bar_end")
                if bar_end is not None:
                    if not _is_int(bar_end) or bar_end < bar or bar_end > 200000:
                        raise RpcError(-32602, "Invalid params: edits[%d].bar_end must be an integer >= bar" % i)
                extra = "feel=%d" % feel
                if bar_end is not None:
                    extra += "|bar_end=%d" % int(bar_end)
                edit_tokens.append("settripletfeel,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                    int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]), extra))
                continue

            if op == "set_tempo_automation":
                if "action" in e and e["action"] not in ("set", "delete"):
                    raise RpcError(-32602, "Invalid params: edits[%d].action must be 'set' or 'delete'" % i)
                if "clear" in e and not isinstance(e["clear"], bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].clear must be boolean" % i)
                if e.get("action") == "set" and e.get("clear") is True:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_tempo_automation action=set conflicts with clear=true" % i)
                action = "delete" if (e.get("clear") is True or e.get("action") == "delete") else "set"
                pos = e.get("position", 0.0)
                if (isinstance(pos, bool) or not isinstance(pos, (int, float))
                        or not math.isfinite(float(pos)) or float(pos) < 0.0 or float(pos) > 1.0):
                    raise RpcError(-32602, "Invalid params: edits[%d].position must be a number in 0.0..1.0" % i)
                parts = ["action=%s" % action, "position=%.9g" % float(pos)]
                if action == "set":
                    if "bpm" not in e:
                        raise RpcError(-32602, "Invalid params: edits[%d].bpm is required when action=set" % i)
                    bpm = e["bpm"]
                    if (isinstance(bpm, bool) or not isinstance(bpm, (int, float))
                            or not math.isfinite(float(bpm)) or float(bpm) <= 0.0 or float(bpm) > 999.0):
                        raise RpcError(-32602, "Invalid params: edits[%d].bpm must be a number > 0 and <= 999" % i)
                    ur = e.get("unit", 2)
                    if isinstance(ur, bool):
                        unit = -1
                    elif isinstance(ur, int):
                        unit = ur
                    elif isinstance(ur, str):
                        kk = ur.strip().lower().replace(" ", "_").replace("-", "_")
                        unit = _TEMPO_UNIT_NAMES.get(kk, -1)
                    else:
                        unit = -1
                    if unit < 1 or unit > 5:
                        raise RpcError(-32602, "Invalid params: edits[%d].unit must be eighth/quarter/quarter_dotted/half/half_dotted or 1..5 (0/none and invalid values rejected)" % i)
                    linear = e.get("linear", False)
                    visible = e.get("visible", True)
                    if not isinstance(linear, bool) or not isinstance(visible, bool):
                        raise RpcError(-32602, "Invalid params: edits[%d].linear/visible must be boolean" % i)
                    parts.append("bpm=%.9g" % float(bpm))
                    parts.append("unit=%d" % int(unit))
                    parts.append("linear=%d" % (1 if linear else 0))
                    parts.append("visible=%d" % (1 if visible else 0))
                else:
                    for _k in ("bpm", "unit", "linear", "visible"):
                        if _k in e:
                            raise RpcError(-32602, "Invalid params: edits[%d].%s is only valid for action=set" % (i, _k))
                edit_tokens.append("settempoautomation,0,1,%d,1,0,-1,i0,0,%s" % (
                    int(e["bar"]), "|".join(parts)))
                continue

            # set_accent (note-level accent / anti-accent)
            note = e.get("note")
            if not _is_int(note) or note < 0:
                raise RpcError(-32602, "Invalid params: edits[%d].note is required for set_accent (integer >= 0)" % i)
            if "accent" not in e and "anti_accent" not in e:
                raise RpcError(-32602, "Invalid params: edits[%d] set_accent requires accent and/or anti_accent" % i)
            en = True
            if "enabled" in e:
                if not isinstance(e["enabled"], bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].enabled must be boolean" % i)
                en = e["enabled"]
            if "checked" in e:
                if not isinstance(e["checked"], bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].checked must be boolean" % i)
                if "enabled" in e and e["enabled"] != e["checked"]:
                    raise RpcError(-32602, "Invalid params: edits[%d] enabled/checked conflict" % i)
                en = e["checked"]
            parts = []
            if "accent" in e:
                am = _w1_accent_mask(e["accent"])
                if (am & 0x03) == 0x03:
                    raise RpcError(-32602, "Invalid params: edits[%d] accent staccato(1) and staccatissimo(2) are mutually exclusive" % i)
                if (am & 0x0C) == 0x0C:
                    raise RpcError(-32602, "Invalid params: edits[%d] accent heavy(4) and normal(8) are mutually exclusive" % i)
                if am == 0:
                    parts.append("accent_del=" + _w1_bits(0x1F))
                elif en:
                    parts.append("accent_add=" + _w1_bits(am))
                else:
                    parts.append("accent_del=" + _w1_bits(am))
            if "anti_accent" in e:
                av = _w1_lookup_name(e["anti_accent"], _ANTI_ACCENT_NAMES, "anti_accent", 0, 3)
                parts.append("anti=%d" % av)
            edit_tokens.append("setaccent,%d,%d,%d,%d,%d,%d,i0,0,%s" % (
                int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]),
                int(note), "|".join(parts)))
            continue
        if op == "set_lyrics":
            allowed_l = {"op", "track", "line", "text", "bar_offset", "visible", "clear_all",
                         "bar", "staff", "voice", "beat"}
            bad = set(e) - allowed_l
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (set_lyrics) does not accept field(s): %s"
                               % (i, ", ".join(sorted(bad))))
            parts = []
            if "line" in e:
                lv = e["line"]
                if isinstance(lv, bool) or not isinstance(lv, int) or lv < 0 or lv > 4:
                    raise RpcError(-32602, "Invalid params: edits[%d].line must be an integer 0..4 (GP8 has 5 fixed lyric lines)" % i)
                parts.append("line=%d" % int(lv))
            if "text" in e:
                tv = e["text"]
                if not isinstance(tv, str):
                    raise RpcError(-32602, "Invalid params: edits[%d].text must be a string" % i)
                parts.append("text_hex=" + tv.encode("utf-8").hex())
            if "bar_offset" in e:
                bv = e["bar_offset"]
                if isinstance(bv, bool) or not isinstance(bv, int) or bv < 1 or bv > 200000:
                    raise RpcError(-32602, "Invalid params: edits[%d].bar_offset must be an integer >= 1 (1-based start bar)" % i)
                parts.append("bar_offset=%d" % int(bv))
            if "visible" in e:
                vv = e["visible"]
                if not isinstance(vv, bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].visible must be boolean" % i)
                parts.append("visible=%d" % (1 if vv else 0))
            if "clear_all" in e:
                cv = e["clear_all"]
                if not isinstance(cv, bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].clear_all must be boolean" % i)
                if cv:
                    parts.append("clear_all=1")
            clear_all = e.get("clear_all") is True
            if clear_all:
                if "line" in e or "text" in e or "visible" in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_lyrics clear_all=true cannot be combined with line/text/visible" % i)
            elif "visible" in e:
                if "line" in e or "text" in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_lyrics visible cannot be combined with line/text (one action per edit)" % i)
            else:
                if "line" not in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_lyrics requires line (0..4)" % i)
                if "text" not in e and "bar_offset" not in e:
                    raise RpcError(-32602, "Invalid params: edits[%d] set_lyrics requires text and/or bar_offset" % i)
            edit_tokens.append("setlyrics,%d,1,%d,1,0,-1,i0,0,%s" % (
                int(e["track"]), int(e.get("bar_offset", e.get("bar", 1))), "|".join(parts)))
            continue
        if op == "set_chord":
            allowed_c = {"op", "track", "staff", "bar", "voice", "beat", "name", "type",
                         "root", "bass", "diagram", "overwrite_notes"}
            bad = set(e) - allowed_c
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (set_chord) does not accept field(s): %s"
                               % (i, ", ".join(sorted(bad))))
            if int(e.get("voice", 0)) != 1:
                raise RpcError(-32602, "Invalid params: edits[%d] chord_voice_unsupported: set_chord only supports voice 1 (GP8 Beat::setChord requires voice index 0)" % i)
            name = e.get("name")
            if not isinstance(name, str) or name == "":
                raise RpcError(-32602, "Invalid params: edits[%d].name must be a non-empty string" % i)
            parts = ["name_hex=" + name.encode("utf-8").hex()]
            if "type" in e:
                parts.append("type=%d" % _chord_type_id(e["type"]))
            for nk in ("root", "bass"):
                if nk in e:
                    if not _chord_note_ok(e[nk]):
                        raise RpcError(-32602, "Invalid params: edits[%d].%s must be a note A-G with optional #/b/##/bb (got %r)" % (i, nk, e[nk]))
                    parts.append("%s=%s" % (nk, e[nk]))
            if "overwrite_notes" in e:
                if not isinstance(e["overwrite_notes"], bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].overwrite_notes must be boolean" % i)
                parts.append("overwrite_notes=%d" % (1 if e["overwrite_notes"] else 0))
            if "diagram" in e:
                dg = e["diagram"]
                if not isinstance(dg, dict):
                    raise RpcError(-32602, "Invalid params: edits[%d].diagram must be an object" % i)
                allowed_d = {"frets", "base_fret", "show_diagram", "show_name", "show_fingering", "barres"}
                bad_d = set(dg) - allowed_d
                if bad_d:
                    raise RpcError(-32602, "Invalid params: edits[%d].diagram does not accept field(s): %s"
                                   % (i, ", ".join(sorted(bad_d))))
                if "frets" in dg:
                    frets = dg["frets"]
                    if not isinstance(frets, list) or not (1 <= len(frets) <= 64):
                        raise RpcError(-32602, "Invalid params: edits[%d].diagram.frets must be an array of 1..64 integers" % i)
                    fvals = []
                    for fv in frets:
                        if isinstance(fv, bool) or not isinstance(fv, int) or fv < -1 or fv > 5:
                            raise RpcError(-32602, "Invalid params: edits[%d].diagram.frets entries must be -1 (muted/not played) or 0..5 (relative fret; >5 would be skipped by GP8 GPIF export)" % i)
                        fvals.append(int(fv))
                    parts.append("frets=" + "+".join(str(x) for x in fvals))
                elif "barres" in dg and dg["barres"]:
                    raise RpcError(-32602, "Invalid params: edits[%d].diagram.barres requires diagram.frets" % i)
                if "base_fret" in dg:
                    bv = dg["base_fret"]
                    if isinstance(bv, bool) or not isinstance(bv, int) or bv < 0 or bv > 24:
                        raise RpcError(-32602, "Invalid params: edits[%d].diagram.base_fret must be an integer 0..24" % i)
                    parts.append("base_fret=%d" % int(bv))
                for key in ("show_diagram", "show_name", "show_fingering"):
                    if key in dg:
                        if not isinstance(dg[key], bool):
                            raise RpcError(-32602, "Invalid params: edits[%d].diagram.%s must be boolean" % (i, key))
                        parts.append("%s=%d" % (key, 1 if dg[key] else 0))
                if "barres" in dg:
                    br = dg["barres"]
                    if not isinstance(br, list):
                        raise RpcError(-32602, "Invalid params: edits[%d].diagram.barres must be an array of integers 1..5" % i)
                    vals = []
                    for bv in br:
                        if isinstance(bv, bool) or not isinstance(bv, int) or bv < 1 or bv > 5:
                            raise RpcError(-32602, "Invalid params: edits[%d].diagram.barres entries must be 1..5 (relative fret)" % i)
                        if int(bv) not in vals:
                            vals.append(int(bv))
                    if vals:
                        parts.append("barres=" + "+".join(str(x) for x in vals))
            edit_tokens.append("setchord,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]),
                "|".join(parts)))
            continue
        if op == "unset_chord":
            allowed_u = {"op", "track", "staff", "bar", "voice", "beat", "bar_end"}
            bad = set(e) - allowed_u
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (unset_chord) does not accept field(s): %s"
                               % (i, ", ".join(sorted(bad))))
            if int(e.get("voice", 1)) != 1:
                raise RpcError(-32602, "Invalid params: edits[%d] chord_voice_unsupported: unset_chord only supports voice 1" % i)
            be = e.get("bar_end")
            if be is not None:
                if isinstance(be, bool) or not isinstance(be, int) or be < e["bar"] or be > 200000:
                    raise RpcError(-32602, "Invalid params: edits[%d].bar_end must be an integer >= bar" % i)
            extra = ("bar_end=%d" % int(be)) if be is not None else ""
            edit_tokens.append("unsetchord,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                int(e["track"]), int(e["staff"]), int(e["bar"]), int(e.get("voice", 1)),
                int(e.get("beat", 0)), extra))
            continue
        if op in ("seh", "seh_after_end"):
            # test-only SEH trigger; the production DLL rejects it (unsupported_op)
            edit_tokens.append("%s,%d,%d,%d,%d,%d,-1,i0,0," % (
                op, int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"])))
            continue
        if op in ("add_drum", "add_midi"):
            allowed_extra = {"midi", "articulation"} if op == "add_drum" else {"midi", "accidental"}
            bad = [k for k in e if k not in ("op", "track", "staff", "bar", "voice", "beat") and k not in allowed_extra]
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (%s) does not accept field(s): %s"
                               % (i, op, ", ".join(sorted(bad))))
            midi = e.get("midi")
            if not _is_int(midi) or midi < 0 or midi > 127:
                raise RpcError(-32602, "Invalid params: edits[%d].midi must be an integer 0..127" % i)
            if op == "add_drum":
                art = e.get("articulation", -1)
                if art is None:
                    art = -1
                if not _is_int(art) or art < -1 or art > 10000:
                    raise RpcError(-32602, "Invalid params: edits[%d].articulation must be -1 (auto) or an integer 0..10000" % i)
                extra = "-" if art < 0 else str(int(art))
            else:
                acc = e.get("accidental", -3)
                if acc is None:
                    acc = -3
                if not _is_int(acc) or acc < -3 or acc > 2:
                    raise RpcError(-32602, "Invalid params: edits[%d].accidental must be an integer -3..2 (-3 = automatic)" % i)
                extra = "-" if acc == -3 else str(int(acc))
            edit_tokens.append("%s,%d,%d,%d,%d,%d,-1,0,%d,%s" % (
                _EDIT_OP_MAP[op], int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]),
                int(e["beat"]), int(midi), extra))
            continue
        if op in ("bend", "slide", "hammer_on_pull_off", "palm_mute", "dead_note", "tie"):
            token = _EDIT_OP_MAP[op]
            extra = _tech_extra(e, token)
            scope_beat = (op == "tie" and e.get("scope") == "beat")
            note = e.get("note", -1)
            if scope_beat:
                if note is not None and note != -1:
                    raise RpcError(-32602, "Invalid params: edits[%d].note must be omitted or -1 for tie scope=beat" % i)
                note = -1
            elif not _is_int(note) or note < 0:
                raise RpcError(-32602, "Invalid params: edits[%d].note must be an integer >= 0 for %s" % (i, op))
            edit_tokens.append("%s,%d,%d,%d,%d,%d,%d,i0,0,%s" % (
                token, int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]),
                int(e["beat"]), int(note), extra))
            continue
        if op in _FX_TOKENS:
            token = _EDIT_OP_MAP[op]
            extra = _tech_extra(e, token)
            note = e.get("note", -1)
            if op in _FX_NOTE_OPS:
                if not _is_int(note) or note < 0:
                    raise RpcError(-32602, "Invalid params: edits[%d].note must be an integer >= 0 for %s" % (i, op))
            else:
                if note is not None and note != -1:
                    raise RpcError(-32602, "Invalid params: edits[%d].note must be omitted or -1 for beat-level %s" % (i, op))
                note = -1
            edit_tokens.append("%s,%d,%d,%d,%d,%d,%d,i0,0,%s" % (
                token, int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]),
                int(e["beat"]), int(note), extra))
            continue
        if op in ("set_dynamic", "set_free_text", "grace_notes", "set_tuplet_group"):
            token = _EDIT_OP_MAP[op]
            extra = _tech_extra(e, token)
            note = e.get("note", -1)
            if note is not None and note != -1:
                raise RpcError(-32602, "Invalid params: edits[%d].note must be omitted or -1 for beat-level %s" % (i, op))
            edit_tokens.append("%s,%d,%d,%d,%d,%d,-1,i0,0,%s" % (
                token, int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]),
                int(e["beat"]), extra))
            continue
        if op == "clear_beat":
            bad = set(e) - {"op", "track", "staff", "bar", "voice", "beat"}
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (clear_beat) does not accept field(s): %s"
                               % (i, ", ".join(sorted(bad))))
            edit_tokens.append("clearbeat,%d,%d,%d,%d,%d,-1,i0,0," % (
                int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"])))
            continue
        if op == "delete_drum":
            bad = set(e) - {"op", "track", "staff", "bar", "voice", "beat", "note"}
            if bad:
                raise RpcError(-32602, "Invalid params: edits[%d] (delete_drum) does not accept field(s): %s"
                               % (i, ", ".join(sorted(bad))))
            note = e.get("note")
            if not _is_int(note) or note < 0:
                raise RpcError(-32602, "Invalid params: edits[%d].note must be an integer >= 0 for delete_drum" % i)
            edit_tokens.append("deldrum,%d,%d,%d,%d,%d,%d,i0,0," % (
                int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]), int(e["beat"]), int(note)))
            continue
        for k in ("midi", "articulation", "accidental"):
            if k in e:
                raise RpcError(-32602, "Invalid params: edits[%d].%s is only valid for add_drum/add_midi" % (i, k))
        if op in ("set_rhythm", "set_dots"):
            if op == "set_rhythm":
                rhythm = e.get("rhythm")
                if rhythm not in _RHYTHM_NAMES:
                    raise RpcError(-32602, "Invalid params: edits[%d].rhythm must be one of %s"
                                   % (i, ", ".join(_RHYTHM_NAMES)))
                extra = rhythm
            else:
                d = e.get("dots")
                if not _is_int(d) or d < 0 or d > 3:
                    raise RpcError(-32602, "Invalid params: edits[%d].dots must be an integer 0..3" % i)
                extra = str(int(d))
            note = -1
            string_token = "i0"
            fret = 0
        else:
            fret = e.get("fret")
            if not _is_int(fret) or fret < 0 or fret > 48:
                raise RpcError(-32602, "Invalid params: edits[%d].fret must be an integer 0..48" % i)
            note = e.get("note")
            if op == "add_note":
                if note is not None and note != -1:
                    raise RpcError(-32602, "Invalid params: edits[%d].note must be omitted or -1 for add_note" % i)
                note = -1
            else:
                if note is None:
                    raise RpcError(-32602, "Invalid params: edits[%d].note is required for %s" % (i, op))
                if not _is_int(note) or note < 0:
                    raise RpcError(-32602, "Invalid params: edits[%d].note must be an integer >= 0" % i)
            # M2.5 string spec: exactly one of stringNumber (1-based, preferred) or
            # string (legacy GPIF 0-based index).
            sn = e.get("stringNumber")
            si = e.get("string")
            if sn is not None and si is not None:
                raise RpcError(-32602, "Invalid params: edits[%d] must give exactly one of stringNumber or string" % i)
            if sn is None and si is None:
                raise RpcError(-32602, "Invalid params: edits[%d] requires stringNumber (preferred) or string (legacy 0-based)" % i)
            if sn is not None:
                if not _is_int(sn) or sn < 1 or sn > 64:
                    raise RpcError(-32602, "Invalid params: edits[%d].stringNumber must be an integer >= 1" % i)
                string_token = "n%d" % int(sn)
            else:
                if not _is_int(si) or si < 0 or si > 32:
                    raise RpcError(-32602, "Invalid params: edits[%d].string must be an integer 0..32" % i)
                string_token = "i%d" % int(si)
                legacy_used = True
            extra = ""
            if "dead" in e:
                if op != "add_note":
                    raise RpcError(-32602, "Invalid params: edits[%d].dead is only valid for add_note" % i)
                dv = e["dead"]
                if not isinstance(dv, bool):
                    raise RpcError(-32602, "Invalid params: edits[%d].dead must be boolean" % i)
                if dv:
                    extra = "dead=1"
        edit_tokens.append("%s,%d,%d,%d,%d,%d,%d,%s,%d,%s" % (
            _EDIT_OP_MAP[op], int(e["track"]), int(e["staff"]), int(e["bar"]), int(e["voice"]),
            int(e["beat"]), int(note), string_token, int(fret), extra))
    bar_spec = "%d-%d" % (int(scope["bar_from"]), int(scope["bar_to"]))
    edits_spec = ";".join(edit_tokens) if edit_tokens else "-"
    cmd = "apply_edits %s %s %s %s %s %s %s %s %s" % (
        doc, rev, rid, undo_policy, tracks_spec, bar_spec, staffs_spec, voices_spec, edits_spec)
    opts = []
    if out.get("response_mode") == "compact":
        opts.append("response_mode=compact")
    if struct_tokens:
        cmd += " " + ";".join(struct_tokens)
    elif opts:
        cmd += " -"
    if opts:
        cmd += " " + ",".join(opts)
    return cmd, legacy_used


def _validate_catalog_ops(args: dict) -> None:
    """Send v1 ops to the catalog and retain source positions in mixed batches."""
    structures = args.get("structure_ops")
    positions = None
    if isinstance(structures, list):
        # The pickup extension has its own closed schema and wire validation.
        positions = [i for i, op in enumerate(structures)
                     if not (isinstance(op, dict) and op.get("op") == _ANACRUSIS_OP)]
        if len(positions) != len(structures):
            args = dict(args, structure_ops=[structures[i] for i in positions])
    try:
        _catalog_mcp.validate_apply_edits_request_or_raise(args)
    except _catalog_mcp.CatalogValidationError as exc:
        message = exc.message
        if positions and exc.errors and exc.errors[0].get("array") == "structure_ops":
            first = exc.errors[0]
            original = positions[first["index"]]
            if original != first["index"]:
                message = _format_validation_error(dict(first, index=original))
                if len(exc.errors) > 1:
                    message += " (+%d more)" % (len(exc.errors) - 1)
        raise RpcError(-32602, "Invalid params: " + message) from None


def _validate_arguments(tool: str, args) -> dict:
    if args is None:
        args = {}
    if not isinstance(args, dict):
        raise RpcError(-32602, "Invalid params: arguments must be an object")
    if tool not in _ALLOWED_ARGS:
        raise RpcError(-32602, "Invalid params: unknown tool %r" % (tool,))
    allowed = _ALLOWED_ARGS[tool]
    unknown = set(args) - allowed
    if unknown:
        raise RpcError(-32602, "Invalid params: unknown argument(s) for %s: %s"
                       % (tool, ", ".join(sorted(unknown))))
    out = dict(args)
    # Strict boolean safety switches: JSON Schema says boolean, but the server must not
    # treat truthy strings (e.g. "false") as true. Reject any non-bool before dispatch.
    for _bool_key in ("allow_automation", "bypass", "force", "clear_undo", "discard_unsaved",
                      "same_window", "close_only", "allow_launch",
                      "include_mix", "include_tabs", "include_lint", "new_tab", "activate", "mix_compact"):
        if _bool_key in out:
            _require_strict_bool(_bool_key, out[_bool_key])
    if tool in ("gp8_get_document_state", "gp8_save", "gp8_set_stylesheet") and "compact" in out:
        _require_strict_bool("compact", out["compact"])
    pid = out.get("pid")
    if pid is not None:
        if isinstance(pid, bool) or not isinstance(pid, int) or pid <= 0:
            raise RpcError(-32602, "Invalid params: pid must be a positive integer")
    if "depth" in out:
        depth = out.get("depth", 2)
        if depth is None:
            depth = 2
        if isinstance(depth, bool) or not isinstance(depth, int):
            raise RpcError(-32602, "Invalid params: depth must be an integer 0..8")
        out["depth"] = max(0, min(8, depth))

    # Batch 2-B2: set_tempo_automation.unit accepts integers 1..5 or names; normalize ints to
    # names on a copy so the catalog (SSOT param type=string) validates both spellings.
    if tool == "gp8_apply_edits" and isinstance(out.get("edits"), list):
        _unit_names = {1: "eighth", 2: "quarter", 3: "quarter_dotted", 4: "half", 5: "half_dotted"}
        _norm_edits = []
        _changed = False
        for _ed in out["edits"]:
            if (isinstance(_ed, dict) and _ed.get("op") == "set_tempo_automation"
                    and isinstance(_ed.get("unit"), int) and not isinstance(_ed.get("unit"), bool)):
                _ed2 = dict(_ed)
                _ed2["unit"] = _unit_names.get(_ed["unit"], str(_ed["unit"]))
                _norm_edits.append(_ed2)
                _changed = True
            elif (isinstance(_ed, dict) and _ed.get("op") == "set_chord"
                    and isinstance(_ed.get("type"), int) and not isinstance(_ed.get("type"), bool)):
                _ed2 = dict(_ed)
                _tv = _ed["type"]
                _ed2["type"] = _CHORD_TYPE_NAMES[_tv] if 0 <= _tv <= 28 else str(_tv)
                _norm_edits.append(_ed2)
                _changed = True
            else:
                _norm_edits.append(_ed)
        if _changed:
            out = dict(out)
            out["edits"] = _norm_edits
    # >>> GP8_CATALOG_V1 >>>
    if tool in _catalog_mcp.CATALOG_TOOL_NAMES:
        _catalog_err = _catalog_mcp.validate_tool_args(tool, out)
        if _catalog_err:
            raise RpcError(-32602, "Invalid params: " + _catalog_err)
    # <<< GP8_CATALOG_V1 <<<
    # >>> GP8_EFFECTS_CATALOG >>>
    if tool in _effects_catalog.EFFECTS_TOOL_NAMES:
        _effects_err = _effects_catalog.validate_effects_tool_args(tool, out)
        if _effects_err:
            raise RpcError(-32602, "Invalid params: " + _effects_err)
    # <<< GP8_EFFECTS_CATALOG <<<
    if tool in ("gp8_get_score_summary", "gp8_get_document_state"):
        doc = out.get("document_id")
        # Unfiltered doc_state historically also accepts "" for the current tab.
        implicit = tool == "gp8_get_document_state" and not out.get("include_mix") and doc == ""
        if doc is not None and not implicit and (not isinstance(doc, str) or not _no_whitespace(doc) or "\0" in doc):
            raise RpcError(-32602, "Invalid params: document_id must be a non-empty string without whitespace")
        if tool == "gp8_get_score_summary" and out.get("compact") is not None:
            _require_strict_bool("compact", out["compact"])

    if tool == "gp8_get_document_state" and out.get("mix_compact") and not out.get("include_mix"):
        raise RpcError(-32602, "Invalid params: mix_compact requires include_mix=true")

    if tool == "gp8_get_document_state" and "track" in out:
        if not out.get("include_mix"):
            raise RpcError(-32602, "Invalid params: track requires include_mix=true")
        if not _is_int(out["track"]) or out["track"] < 0:
            raise RpcError(-32602, "Invalid params: track must be an integer >= 0")

    if tool == "gp8_read_bars":
        tids = out.get("track_ids")
        if tids == "all":
            out["track_ids"] = []
            tids = []
        if tids is not None:
            if not isinstance(tids, list):
                raise RpcError(-32602, "Invalid params: track_ids must be an array of 0-based integers")
            if len(tids) > 64:
                raise RpcError(-32602, "Invalid params: track_ids has more than 64 entries")
            clean = []
            for v in tids:
                if isinstance(v, bool) or not isinstance(v, int) or v < 0:
                    raise RpcError(-32602, "Invalid params: track_ids entries must be integers >= 0")
                clean.append(v)
            out["track_ids"] = clean
        for key in ("bar_from", "bar_to"):
            if out.get(key) is None:
                raise RpcError(-32602, "Invalid params: %s is required" % key)
            v = out[key]
            if isinstance(v, bool) or not isinstance(v, int) or v < 1:
                raise RpcError(-32602, "Invalid params: %s must be an integer >= 1" % key)
        if out["bar_to"] < out["bar_from"]:
            raise RpcError(-32602, "Invalid params: bar_to must be >= bar_from")
        if out["bar_to"] - out["bar_from"] > 20000:
            raise RpcError(-32602, "Invalid params: bar range is too large (> 20000 bars)")
        doc = out.get("document_id")
        if doc is not None:
            if not isinstance(doc, str) or not _no_whitespace(doc):
                raise RpcError(-32602, "Invalid params: document_id must be a non-empty string without whitespace")
        if "omit_defaults" in out and out["omit_defaults"] is not None:
            out["omit_defaults"] = _require_strict_bool("omit_defaults", out["omit_defaults"])
        if "fields" in out and out["fields"] is not None:
            flds = out["fields"]
            if not isinstance(flds, list) or not flds:
                raise RpcError(-32602, "Invalid params: fields must be a non-empty array of section names")
            valid_groups = set(READ_BARS_FIELD_GROUPS)
            dedup = []
            for item in flds:
                if not isinstance(item, str) or item not in valid_groups:
                    raise RpcError(-32602, "Invalid params: unknown gp8_read_bars field %r (allowed: %s)"
                                   % (item, ", ".join(READ_BARS_FIELD_GROUPS)))
                if item not in dedup:
                    dedup.append(item)
            out["fields"] = dedup

    if tool == "gp8_get_changes":
        for key in ("document_id", "since_revision"):
            v = out.get(key)
            if not isinstance(v, str) or not _no_whitespace(v):
                raise RpcError(-32602, "Invalid params: %s must be a non-empty string without whitespace" % key)

    if tool in ("gp8_stack_state", "gp8_undo", "gp8_redo", "gp8_backup", "gp8_save",
                "gp8_set_track_visibility", "gp8_set_track_playback_state",
                "gp8_transport_control", "gp8_set_view_zoom", "gp8_add_track",
                "gp8_set_track_sound", "gp8_export_wav"):
        v = out.get("document_id")
        if not isinstance(v, str) or not _no_whitespace(v):
            raise RpcError(-32602, "Invalid params: document_id must be a non-empty string without whitespace")

    if tool == "gp8_export_wav":
        op = out.get("output_path")
        if not isinstance(op, str) or not op.strip():
            raise RpcError(-32602, "Invalid params: output_path must be a non-empty string")
        for bk in ("metronome", "countdown", "overwrite", "ensure_parent"):
            if bk in out and not isinstance(out[bk], bool):
                raise RpcError(-32602, "Invalid params: %s must be a boolean" % bk)
        if "max_seconds" in out:
            ms = out["max_seconds"]
            if not _is_int(ms) or ms < 1 or ms > 600:
                raise RpcError(-32602, "Invalid params: max_seconds must be an integer 1..600")
        has_bf = "bar_from" in out and out["bar_from"] is not None
        has_bt = "bar_to" in out and out["bar_to"] is not None
        if has_bf != has_bt:
            raise RpcError(-32602, "Invalid params: bar_from and bar_to must be provided together")
        if has_bf:
            bf, bt = out["bar_from"], out["bar_to"]
            if not _is_int(bf) or not _is_int(bt) or bf < 1 or bt < bf:
                raise RpcError(-32602, "Invalid params: bar_from/bar_to must satisfy 1 <= bar_from <= bar_to")
        if "track" in out and out["track"] is not None:
            tr = out["track"]
            if not _is_int(tr) or tr < 0:
                raise RpcError(-32602, "Invalid params: track must be an integer >= 0")

    if tool == "gp8_set_track_sound":
        tr = out.get("track")
        if not _is_int(tr) or tr < 0:
            raise RpcError(-32602, "Invalid params: track must be an integer >= 0")
        pid_s = out.get("patch_id")
        if not isinstance(pid_s, str) or not pid_s.strip():
            raise RpcError(-32602, "Invalid params: patch_id must be a non-empty string")
        if "sound" in out and (not _is_int(out["sound"]) or out["sound"] < 0 or out["sound"] > 31):
            raise RpcError(-32602, "Invalid params: sound must be an integer 0..31")

    if tool == "gp8_list_soundbanks":
        if "installed_only" in out and not isinstance(out["installed_only"], bool):
            raise RpcError(-32602, "Invalid params: installed_only must be a boolean")
        if "limit" in out and (not _is_int(out["limit"]) or out["limit"] < 1 or out["limit"] > 5000):
            raise RpcError(-32602, "Invalid params: limit must be an integer 1..5000")

    if tool == "gp8_get_ui_state":
        doc = out.get("document_id")
        if doc is not None and (not isinstance(doc, str) or not _no_whitespace(doc)):
            raise RpcError(-32602, "Invalid params: document_id must be a non-empty string without whitespace")

    if tool == "gp8_set_track_visibility":
        tr = out.get("track")
        if not _is_int(tr) or tr < 0:
            raise RpcError(-32602, "Invalid params: track must be an integer >= 0")
        if not isinstance(out.get("visible"), bool):
            raise RpcError(-32602, "Invalid params: visible must be a boolean")
        scope = out.get("scope", "active_view")
        if scope not in ("active_view", "all_views", "view_index"):
            raise RpcError(-32602, "Invalid params: scope must be active_view, all_views, or view_index")
        out["scope"] = scope
        if scope == "view_index":
            vi = out.get("view_index")
            if not _is_int(vi) or vi < 0:
                raise RpcError(-32602, "Invalid params: view_index must be an integer >= 0 when scope='view_index'")

    if tool == "gp8_set_track_playback_state":
        tr = out.get("track")
        if not _is_int(tr) or tr < 0:
            raise RpcError(-32602, "Invalid params: track must be an integer >= 0")
        st = out.get("state")
        if st not in ("Default", "Solo", "Mute"):
            raise RpcError(-32602, "Invalid params: state must be Default, Solo, or Mute")

    if tool == "gp8_set_view_zoom":
        if "zoom" not in out and "zoom_policy" not in out:
            raise RpcError(-32602, "Invalid params: at least one of zoom or zoom_policy is required")
        if "zoom" in out:
            zv = out["zoom"]
            if isinstance(zv, bool) or not isinstance(zv, (int, float)) or zv < 0.1 or zv > 10.0:
                raise RpcError(-32602, "Invalid params: zoom must be a number in 0.1..10.0")
        if "zoom_policy" in out:
            zp = out["zoom_policy"]
            if isinstance(zp, bool) or not isinstance(zp, (str, int)):
                raise RpcError(-32602, "Invalid params: zoom_policy must be a string or integer 0..3")
            if isinstance(zp, str) and not _no_whitespace(zp):
                raise RpcError(-32602, "Invalid params: zoom_policy string must be non-empty without whitespace")
            if isinstance(zp, int) and (zp < 0 or zp > 3):
                raise RpcError(-32602, "Invalid params: zoom_policy integer must be 0..3")

    if tool == "gp8_add_track":
        st = out.get("seed_track")
        if not _is_int(st) or st < 0:
            raise RpcError(-32602, "Invalid params: seed_track must be an integer >= 0")
        if "index" in out and (not _is_int(out["index"]) or out["index"] < 0):
            raise RpcError(-32602, "Invalid params: index must be an integer >= 0")
        if "clear_bars" in out and not isinstance(out["clear_bars"], bool):
            raise RpcError(-32602, "Invalid params: clear_bars must be a boolean")
        if "default_bar_count" in out and (not _is_int(out["default_bar_count"]) or out["default_bar_count"] < 1 or out["default_bar_count"] > 64):
            raise RpcError(-32602, "Invalid params: default_bar_count must be an integer in 1..64")
        for bk in ("apply_default_bar_count", "multi_rest", "allow_non_blank_seed"):
            if bk in out and not isinstance(out[bk], bool):
                raise RpcError(-32602, "Invalid params: %s must be a boolean" % bk)
        if "view_type" in out and (not _is_int(out["view_type"]) or out["view_type"] < 0 or out["view_type"] > 16):
            raise RpcError(-32602, "Invalid params: view_type must be an integer in 0..16")

    if tool == "gp8_transport_control":
        act = out.get("action")
        if act not in ("play", "stop", "seek", "set_loop", "set_metronome", "set_metronome_volume", "set_countdown"):
            raise RpcError(-32602, "Invalid params: invalid transport action")
        if act in ("set_loop", "set_metronome"):
            if not isinstance(out.get("enabled"), bool):
                raise RpcError(-32602, "Invalid params: enabled (boolean) is required for %s" % act)
        elif act == "set_metronome_volume":
            vol = out.get("volume")
            if isinstance(vol, bool) or not isinstance(vol, (int, float)) or vol < 0.0 or vol > 1.0:
                raise RpcError(-32602, "Invalid params: volume (0..1) is required for set_metronome_volume")
        elif act == "seek":
            if "bar" not in out and "position" not in out:
                raise RpcError(-32602, "Invalid params: seek requires bar and/or position")
            if "bar" in out and (not _is_int(out["bar"]) or out["bar"] < 1):
                raise RpcError(-32602, "Invalid params: bar must be an integer >= 1")
            if "position" in out and (not _is_int(out["position"]) or out["position"] < 0):
                raise RpcError(-32602, "Invalid params: position must be an integer >= 0")
        elif act == "set_countdown":
            if not any(k in out for k in ("enabled", "countdown_bars", "countdown_loop")):
                raise RpcError(-32602, "Invalid params: set_countdown requires enabled, countdown_bars, or countdown_loop")
            if "enabled" in out and not isinstance(out["enabled"], bool):
                raise RpcError(-32602, "Invalid params: enabled must be a boolean")
            if "countdown_bars" in out and (not _is_int(out["countdown_bars"]) or out["countdown_bars"] < 1 or out["countdown_bars"] > 8):
                raise RpcError(-32602, "Invalid params: countdown_bars must be 1..8")
            if "countdown_loop" in out and not isinstance(out["countdown_loop"], bool):
                raise RpcError(-32602, "Invalid params: countdown_loop must be a boolean")

    if tool == "gp8_undo":
        steps = out.get("steps")
        req = out.get("request_id")
        if steps is not None and req is not None:
            raise RpcError(-32602, "Invalid params: steps and request_id are mutually exclusive")
        if steps is not None and (not _is_int(steps) or steps < 1 or steps > 200):
            raise RpcError(-32602, "Invalid params: steps must be an integer 1..200")
        if req is not None and (not isinstance(req, str) or not _no_whitespace(req) or len(req) > 128):
            raise RpcError(-32602, "Invalid params: request_id must be a non-empty string without whitespace (<=128 chars)")

    if tool == "gp8_redo":
        steps = out.get("steps")
        if steps is not None and (not _is_int(steps) or steps < 1 or steps > 200):
            raise RpcError(-32602, "Invalid params: steps must be an integer 1..200")

    # >>> GP8_CATALOG_V1 >>>
    if tool == "gp8_apply_edits":
        if "response_mode" in out and out["response_mode"] is not None:
            rm = out["response_mode"]
            if not isinstance(rm, str) or rm not in ("full", "compact"):
                raise RpcError(-32602, "Invalid params: response_mode must be 'full' or 'compact'")
        # Normalize set_tuplet_group {num,den} ratio dict or integer level before SSOT catalog validation
        if isinstance(out.get("edits"), list):
            norm_edits = []
            for e in out["edits"]:
                if isinstance(e, dict) and e.get("op") == "set_tuplet_group":
                    e2 = dict(e)
                    if isinstance(e2.get("ratio"), dict) and _is_int(e2["ratio"].get("num")) and _is_int(e2["ratio"].get("den")):
                        e2["ratio"] = "%d:%d" % (int(e2["ratio"]["num"]), int(e2["ratio"]["den"]))
                    if _is_int(e2.get("level")):
                        e2["level"] = "primary" if e2["level"] == 0 else ("secondary" if e2["level"] == 1 else str(e2["level"]))
                    norm_edits.append(e2)
                else:
                    norm_edits.append(e)
            out["edits"] = norm_edits
        _validate_catalog_ops(out)
        cmd, legacy_used = _build_apply_edits_args(out)
    # <<< GP8_CATALOG_V1 <<<
        out["_pipe_command"] = cmd
        out["_legacy_string_used"] = legacy_used
    return out


_APPLY_COMPACT_KEEP = (
    "ok", "cmd", "tool", "pid", "documentId", "document_id",
    "requestId", "request_id", "undoPolicy", "undo_policy",
    "idempotent_replay", "replay",
    "before_revision", "new_revision", "newRevision", "revision_changed",
    "transaction_state",
    "applied_count", "noop_count", "structure_applied", "structure_ops_total",
    "structure_waves", "total_applied",
    "undo_steps_added", "undo_steps_planned", "undo_steps_expected",
    "undo_count_before", "undo_count", "maximum_undo",
    "undo_remaining", "undo_low_warning",
    "redo_count", "undo_available", "redo_available",
    "backup_id", "backup_level", "backup_path", "backup_sha256",
    "after_snap_mode", "timing_ms", "diff_summary", "edit_results_count", "cursor_summary",
    "warnings",
)

_READ_BAR_META_KEYS = frozenset({
    "tripletFeel", "tripletFeelRaw", "tripletFeelPresent",
    "repeatStart", "repeatEnd", "repeatCount",
    "alternateEndingMask", "alternateEndings", "directions",
    "tempo", "tempoChangesInBar", "timeSignature", "keySignature",
    "section", "hasAnacrusis", "hasFreeTime", "flagsOk",
})
_READ_BEAT_RHYTHM_KEYS = frozenset({
    "placeholder", "rest", "rhythm", "rhythmRaw", "dots",
    "tuplet", "secondaryTuplet", "duration",
})
_READ_BEAT_META_KEYS = frozenset({"freeText", "dynamicRaw", "ottaviaRaw", "soundIndex"})
_READ_BEAT_CHORD_KEYS = frozenset({"chordId", "chord"})
_READ_BEAT_EFFECT_KEYS = frozenset({
    "legatoOrigin", "legatoDestination", "dead", "deadSlapped",
    "pickStroke", "pickStroked", "golpe", "hasGolpe", "fadding", "hasFadding",
    "wah", "hasWah", "slashed", "hasTimer", "timer", "slapped", "popped",
    "wideVibrato", "hasWideVibrato", "hasCompleteLegato", "arpeggio", "hasArpeggio",
    "brush", "isBrushed", "rasgueado", "hasRasgueado", "graceType", "isGraced",
    "graceBeatCount", "hasTremolo", "tremoloNum", "tremoloDen",
    "hasWhammyBar", "whammyBarType", "whammyBarExtend", "whammyValues",
})
_READ_NOTE_CORE_KEYS = frozenset({
    "index", "midi", "string", "stringIndex", "stringNumber", "fret",
    "tieOrigin", "tieDestination", "velocity", "relativeVelocity",
    "accidental", "instrumentArticulation", "elementIndex",
    "palmMuted", "dead", "accentFlags", "antiAccent",
})
_READ_NOTE_TECH_KEYS = frozenset({
    "tieOrigin", "tieDestination", "palmMuted", "dead", "accentFlags", "antiAccent",
    "bended", "bendType", "bendTypeName",
    "bendOriginValue", "bendMiddleValue", "bendDestinationValue",
    "bendOriginOffset", "bendMiddleOffset1", "bendMiddleOffset2", "bendDestinationOffset",
    "bendValid", "slideFlags", "shiftSlide", "legatoSlide",
    "slideOutDownwards", "slideOutUpwards", "slideInFromBelow", "slideInFromAbove",
    "shiftSlideDestination", "legatoSlideDestination", "slided", "slideValid",
    "hopoOrigin", "hopoDestination", "hasCompleteHopo", "hasIncompleteHopo",
    "letRing", "tapped", "leftHandTapped",
    "ornament", "hasOrnament", "ornamentValid",
    "vibrato", "hasVibrato", "vibratoValid",
    "pickScrapeDown", "pickScrapeUp",
    "isHarmonic", "harmonicType", "harmonicFret",
    "isTrilled", "isTrillValid", "trillFret", "trillMidi",
})
_READ_NOTE_ALWAYS_KEEP = frozenset({"index", "midi", "stringIndex", "fret"})


def _is_default_val(v) -> bool:
    if v is None or v is False:
        return True
    if isinstance(v, (int, float)) and not isinstance(v, bool) and v == 0:
        return True
    if isinstance(v, str) and v in ("", "None"):
        return True
    if isinstance(v, (list, dict)) and len(v) == 0:
        return True
    return False


def _compact_apply_edits_payload(payload: dict) -> dict:
    """Trim verbose diff/readback/edit_results on successful gp8_apply_edits calls.

    Never trims failed responses (ok != True) so diagnostics remain intact.
    """
    if not isinstance(payload, dict) or payload.get("ok") is not True:
        return payload
    out = {k: payload[k] for k in _APPLY_COMPACT_KEEP if k in payload}
    out["response_mode"] = "compact"
    diff = payload.get("before_after_diff")
    if isinstance(diff, dict):
        summary = {k: diff[k] for k in ("changeCount", "totalChanges", "truncated") if k in diff}
        if summary:
            out["diff_summary"] = summary
    er = payload.get("edit_results")
    if isinstance(er, list):
        out["edit_results_count"] = len(er)
    cur = payload.get("cursor")
    if isinstance(cur, dict):
        cs = {k: cur[k] for k in ("captured", "restored", "matches_before", "effective_sound_matches") if k in cur}
        if cs:
            out["cursor_summary"] = cs
    return out


def _duration_is_short(check: dict) -> bool:
    if check.get("reason") in ("short", "duration_sum_short_of_theory"):
        return True
    actual = check.get("actual", check.get("durationSum"))
    theory = check.get("theory", check.get("theoryDuration"))
    if isinstance(actual, bool) or isinstance(theory, bool):
        return False
    try:
        return Fraction(actual) < Fraction(theory)
    except (TypeError, ValueError, ZeroDivisionError, OverflowError):
        return False


def _compute_score_lint(payload: dict) -> dict:
    """Summarize warnings by code, counting a bar only once across tracks and voices."""
    warnings = []
    if not (payload.get("title") or "").strip():
        warnings.append({"code": "empty_title", "message": "The score has no title."})

    bars = payload.get("masterBars") or []
    checks = payload.get("barDurationChecks")
    if checks is None:
        # Older score_summary builds serialize only the mismatching voice checks.
        checks = (payload.get("barDurationMismatch") or {}).get("issues") or []
    mismatches = set()
    short_first = False
    for check in checks:
        if not isinstance(check, dict) or check.get("mismatch") is not True:
            continue
        bar = check.get("bar")
        if _is_int(bar) and bar >= 1:
            mismatches.add(bar)
            if bar == 1 and _duration_is_short(check):
                short_first = True
    if mismatches:
        warnings.append({"code": "bar_duration_mismatch", "count": len(mismatches),
                         "sampleBars": sorted(mismatches)[:10]})

    empty_sections = []
    for index, mb in enumerate(bars, 1):
        if not isinstance(mb, dict):
            continue
        bar = mb.get("bar", index)
        if bar == 1 and short_first and mb.get("hasAnacrusis") is False:
            warnings.append({"code": "anacrusis_suspected", "bar": 1,
                             "message": "Bar 1 is short. Check whether it is a pickup bar."})
        if index == len(bars) and mb.get("hasFermata") is True:
            warnings.append({"code": "fermata_in_last_bar", "bar": bar,
                             "message": "Check the fermata beat position to avoid a mid-bar playback pause."})
        section = mb.get("section")
        if (isinstance(section, dict) and section.get("present") is not False
                and not any((section.get(k) or "").strip() for k in ("letter", "text"))):
            empty_sections.append(bar)
    if empty_sections:
        warnings.append({"code": "empty_section_labels", "count": len(empty_sections),
                         "sampleBars": empty_sections[:10]})
    return {"ok": not warnings, "warningCount": len(warnings), "warnings": warnings}


def _compact_master_bar_entry(mb: dict) -> dict:
    entry = {"bar": mb.get("bar")}
    ts = mb.get("timeSignature")
    if isinstance(ts, dict):
        entry["timeSignature"] = ts.get("text") or ("%s/%s" % (ts.get("numerator"), ts.get("denominator")))
    ks = mb.get("keySignature")
    if isinstance(ks, dict):
        entry["keySignature"] = {
            k: ks[k] for k in ("text", "accidentalCount", "isMajor") if k in ks
        }
    if mb.get("tripletFeelPresent") and mb.get("tripletFeel") not in (None, "", "None"):
        entry["tripletFeel"] = mb.get("tripletFeel")
    for bk in ("repeatStart", "repeatEnd", "hasAnacrusis", "hasFreeTime"):
        if mb.get(bk):
            entry[bk] = True
    if mb.get("repeatCount"):
        entry["repeatCount"] = mb["repeatCount"]
    if mb.get("alternateEndings"):
        entry["alternateEndings"] = mb["alternateEndings"]
    if mb.get("directions"):
        entry["directions"] = mb["directions"]
    sec = mb.get("section")
    if isinstance(sec, dict) and sec.get("present"):
        entry["section"] = {k: sec[k] for k in ("letter", "text") if sec.get(k)}
    if mb.get("tempoChangesInBar"):
        entry["tempoChangesInBar"] = mb["tempoChangesInBar"]
    return entry


def _compact_score_summary_payload(payload: dict) -> dict:
    """Trim gp8_get_score_summary from ~90-130 KB down to ~1.5-3 KB."""
    if not isinstance(payload, dict) or payload.get("ok") is not True:
        return payload
    out = {}
    for k in ("ok", "cmd", "tool", "pid", "documentId", "revision", "title", "path",
              "globalBarCount", "staves", "counts", "tempoOk", "tempoAutomations", "sections", "lint"):
        if k in payload:
            out[k] = payload[k]
    out["compact"] = True

    bdm = payload.get("barDurationMismatch")
    if isinstance(bdm, dict):
        cnt = bdm.get("count", 0)
        issues = bdm.get("issues") or []
        bdm_out = {"count": cnt}
        if cnt and issues:
            bdm_out["issues"] = issues[:20]
            if len(issues) > 20:
                bdm_out["issues_truncated"] = True
        out["barDurationMismatch"] = bdm_out

    mbs = payload.get("masterBars")
    if isinstance(mbs, list):
        out["masterBarCount"] = len(mbs)
        changes = []
        prev_sig = None
        for idx, mb in enumerate(mbs):
            if not isinstance(mb, dict):
                continue
            ts = mb.get("timeSignature") or {}
            ks = mb.get("keySignature") or {}
            sig = (
                ts.get("numerator"), ts.get("denominator"),
                ks.get("accidentalCount"), ks.get("isMajor"),
                mb.get("tripletFeel") if mb.get("tripletFeelPresent") else None,
            )
            has_event = bool(
                mb.get("repeatStart") or mb.get("repeatEnd") or mb.get("repeatCount")
                or mb.get("alternateEndings") or mb.get("directions")
                or mb.get("hasAnacrusis") or mb.get("hasFreeTime")
                or (isinstance(mb.get("section"), dict) and mb["section"].get("present"))
                or mb.get("tempoChangesInBar")
            )
            if idx == 0 or sig != prev_sig or has_event:
                changes.append(_compact_master_bar_entry(mb))
                prev_sig = sig
        out["masterBarChanges"] = changes

    tracks = payload.get("tracks")
    if isinstance(tracks, list):
        _DROP_TRACK_KEYS = {"rawName", "color", "icon", "midi", "channelStripOk", "channelStrip", "lyrics", "tunings", "tuning"}
        slim_tracks = []
        for t in tracks:
            if not isinstance(t, dict):
                continue
            # Denylist bulky metadata so future v0.25+ scalar fields (capo, clef, etc.) pass through automatically.
            st = {k: v for k, v in t.items() if k not in _DROP_TRACK_KEYS}
            if t.get("tuning") is not None:
                st["tuning"] = t["tuning"]
            if (t.get("staffCount") or 1) > 1 and isinstance(t.get("tunings"), list):
                st["tunings"] = t["tunings"]
            ly = t.get("lyrics")
            if isinstance(ly, dict):
                lines = ly.get("lines") if isinstance(ly.get("lines"), list) else []
                non_empty = sum(1 for ln in lines if isinstance(ln, dict) and ln.get("text"))
                if non_empty:
                    st["lyricsLineCount"] = non_empty
            slim_tracks.append(st)
        out["tracks"] = slim_tracks
    return out


def _shape_read_bars_payload(payload: dict, fields: list[str] | None, omit_defaults: bool) -> dict:
    """Project gp8_read_bars sections and/or strip default fields."""
    if not isinstance(payload, dict) or payload.get("ok") is not True:
        return payload
    if not fields and not omit_defaults:
        return payload
    groups = set(fields) if fields else set(READ_BARS_FIELD_GROUPS)
    need_voices = bool(groups & {"rhythm", "notes", "techniques", "chords", "effects"})

    out = {}
    top_always = ("ok", "cmd", "tool", "pid", "documentId", "revision",
                  "trackIds", "barFrom", "barTo", "globalBarCount")
    for k in top_always:
        if k in payload:
            out[k] = payload[k]
    if not omit_defaults:
        for k in ("dll", "dllVersion", "stringIndexBase", "normalized_side_effects",
                  "tempoOk", "tempoDetail", "unsupportedFields", "conventions"):
            if k in payload:
                out[k] = payload[k]
    if "meta" in groups:
        for k in ("tempoAutomations", "sections"):
            if k in payload and (not omit_defaults or payload[k]):
                out[k] = payload[k]
    if fields:
        out["fields"] = list(fields)
    if omit_defaults:
        out["omit_defaults"] = True

    bars_in = payload.get("bars")
    if not isinstance(bars_in, list):
        return out

    bars_out = []
    for bar in bars_in:
        if not isinstance(bar, dict):
            continue
        b_out = {k: bar[k] for k in ("track", "staff", "bar", "exists") if k in bar}
        if "empty" in bar and (not omit_defaults or bar["empty"]):
            b_out["empty"] = bar["empty"]

        if "meta" in groups:
            for k in _READ_BAR_META_KEYS:
                if k not in bar:
                    continue
                v = bar[k]
                if omit_defaults:
                    if k in ("tripletFeelRaw", "tripletFeelPresent", "flagsOk"):
                        continue
                    if k == "tripletFeel" and (not bar.get("tripletFeelPresent") or v in (None, "", "None")):
                        continue
                    if k == "section" and isinstance(v, dict) and not v.get("present"):
                        continue
                    if _is_default_val(v):
                        continue
                b_out[k] = v

        if "duration_check" in groups and "barDurationMismatch" in bar:
            bdm = bar["barDurationMismatch"]
            if not omit_defaults or (isinstance(bdm, dict) and bdm.get("mismatch")):
                b_out["barDurationMismatch"] = bdm

        if need_voices and isinstance(bar.get("voices"), list):
            v_out_list = []
            for voice in bar["voices"]:
                if not isinstance(voice, dict):
                    continue
                beats_in = voice.get("beats") or []
                if omit_defaults and not voice.get("present") and not beats_in:
                    continue
                beats_out = []
                for beat in beats_in:
                    if not isinstance(beat, dict):
                        continue
                    bt_out = {"beat": beat.get("beat")}
                    allowed_bt = set()
                    if "rhythm" in groups:
                        allowed_bt |= _READ_BEAT_RHYTHM_KEYS
                    if "meta" in groups:
                        allowed_bt |= _READ_BEAT_META_KEYS
                    if "chords" in groups:
                        allowed_bt |= _READ_BEAT_CHORD_KEYS
                    if "effects" in groups:
                        allowed_bt |= _READ_BEAT_EFFECT_KEYS
                    for k, v in beat.items():
                        if k in ("beat", "notes"):
                            continue
                        if k not in allowed_bt:
                            continue
                        if omit_defaults:
                            if k == "chord" and isinstance(v, dict) and not v.get("present", True):
                                continue
                            if _is_default_val(v):
                                continue
                        bt_out[k] = v
                    if ("notes" in groups or "techniques" in groups) and isinstance(beat.get("notes"), list):
                        notes_out = []
                        allowed_nt = set(_READ_NOTE_ALWAYS_KEEP) | {"stringNumber"}
                        if "notes" in groups:
                            allowed_nt |= _READ_NOTE_CORE_KEYS
                        if "techniques" in groups:
                            allowed_nt |= _READ_NOTE_TECH_KEYS
                        for note in beat["notes"]:
                            if not isinstance(note, dict):
                                continue
                            nt_out = {}
                            for k, v in note.items():
                                if k not in allowed_nt:
                                    continue
                                if omit_defaults:
                                    if k == "string":
                                        continue
                                    if k not in _READ_NOTE_ALWAYS_KEEP and _is_default_val(v):
                                        continue
                                nt_out[k] = v
                            notes_out.append(nt_out)
                        if not omit_defaults or notes_out:
                            bt_out["notes"] = notes_out
                    beats_out.append(bt_out)
                v_entry = {"voice": voice.get("voice"), "beats": beats_out}
                if not omit_defaults:
                    v_entry["present"] = voice.get("present")
                v_out_list.append(v_entry)
            b_out["voices"] = v_out_list
        bars_out.append(b_out)

    out["bars"] = bars_out
    return out


def _compact_mix(value):
    """Project both master and per-sound effects without copying parameter arrays."""
    if isinstance(value, list):
        return [_compact_mix(item) for item in value]
    if not isinstance(value, dict):
        return value
    out = {}
    for key, item in value.items():
        if key == "params" and isinstance(item, list):
            out["paramCount"] = len(item)
        else:
            out[key] = _compact_mix(item)
    return out


def _compact_document(doc, *, tab=False):
    out = {k: v for k, v in doc.items() if k not in ("dll", "dllVersion", "note")}
    if isinstance(out.get("openedFilePath"), str) and out.get("saveFilePath") == out["openedFilePath"]:
        out.pop("saveFilePath", None)
    if tab and out.get("isDirtyOk") is True:
        out.pop("isDirtyOk")
    return out


def _read_document_state(pid, args, timeout):
    doc = args.get("document_id")
    want_mix = bool(args.get("include_mix"))
    want_tabs = bool(args.get("include_tabs"))
    want_compact = bool(args.get("compact"))
    want_mix_compact = args.get("mix_compact", want_compact and want_mix)
    want_tabs_compact = want_compact and want_tabs
    legacy = "doc_state" + (" " + doc if doc else "")
    if not (want_mix or want_tabs or want_compact):
        return live_call("pipe_call", _T.pipe_call, pid, legacy, timeout)

    tokens = ["doc_state", doc or "-"]
    if want_mix:
        tokens.append("mix=%d" % args["track"] if "track" in args else "mix")
        if want_mix_compact:
            tokens.append("mix_compact")
    if want_tabs:
        tokens.append("tabs_compact" if want_tabs_compact else "tabs")
    if want_compact:
        tokens.append("compact")
    reply = _T.pipe_call_compat(pid, " ".join(tokens), timeout, legacy)
    if reply.get("ok") is not True:
        return reply
    payload = _compact_document(reply) if want_compact else dict(reply)
    if want_mix:
        if "mix" not in payload:
            base = "mix_state " + (doc or "-")
            if "track" in args:
                base += " %d" % args["track"]
            cmd = base
            if want_mix_compact:
                cmd += " compact" if "track" in args else " - compact"
            payload["mix"] = _T.pipe_call_compat(pid, cmd, timeout, base)
        mix = payload["mix"]
        if not isinstance(mix, dict) or mix.get("ok") is not True:
            error = mix.get("error") if isinstance(mix, dict) else None
            payload.update(ok=False, error=error or "mix_state_failed")
        elif (mix.get("documentId") and payload.get("documentId")
              and mix["documentId"] != payload["documentId"]):
            payload.update(ok=False, error="document_id_mismatch")
        else:
            if "mixRevision" in mix:
                payload["mixRevision"] = mix["mixRevision"]
            if want_mix_compact:
                payload["mix"] = _compact_mix(mix)
    if want_tabs:
        if "tabs" not in payload:
            cmd = "list_documents compact" if want_tabs_compact else "list_documents"
            payload["tabs"] = _T.pipe_call_compat(pid, cmd, timeout, "list_documents")
        tabs = payload["tabs"]
        if not isinstance(tabs, dict) or tabs.get("ok") is not True:
            payload["ok"] = False
            error = tabs.get("error") if isinstance(tabs, dict) else None
            payload.setdefault("error", error or "list_documents_failed")
        elif want_tabs_compact and isinstance(tabs.get("documents"), list):
            payload["tabs"] = {**tabs, "documents": [
                _compact_document(d, tab=True) if isinstance(d, dict) else d for d in tabs["documents"]]}
    return payload


SCORE_TOOL_NAMES = {
    "gp8_get_score_summary", "gp8_read_bars", "gp8_get_changes", "gp8_get_cursor_state",
    "gp8_get_document_state", "gp8_version_gate", "gp8_stack_state", "gp8_apply_edits",
    "gp8_undo", "gp8_redo", "gp8_backup", "gp8_save", "gp8_add_track",
}


def handle_score_tool(name: str, raw_args) -> dict:
    """Dispatch score/write/catalog tools. Contract identical to the original tool_call."""
    try:
        # >>> GP8_CATALOG_V1 >>>
        if name in _catalog_mcp.CATALOG_TOOL_NAMES:
            _catalog_args = live_call("_validate_arguments", _validate_arguments, name, raw_args)
            _catalog_payload = _catalog_mcp.call_catalog_tool(name, _catalog_args)
            return live_call("_tool_content", _tool_content, _catalog_payload,
                             _catalog_payload.get("ok") is False)
        # <<< GP8_CATALOG_V1 <<<
        # >>> GP8_EFFECTS_CATALOG >>>
        if name in _effects_catalog.EFFECTS_TOOL_NAMES:
            _effects_args = live_call("_validate_arguments", _validate_arguments, name, raw_args)
            _effects_payload = _effects_catalog.call_effects_tool(name, _effects_args)
            return live_call("_tool_content", _tool_content, _effects_payload,
                             _effects_payload.get("ok") is False)
        # <<< GP8_EFFECTS_CATALOG <<<
        if name not in _ALLOWED_ARGS:
            raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))
        args = live_call("_validate_arguments", _validate_arguments, name, raw_args)
        if name == "gp8_apply_edits":
            # protect is fail-closed in M2.5 Step 0: never silently ignore it.
            protect = args.get("protect")
            if protect not in (None, {}):
                payload = {
                    "ok": False,
                    "tool": name,
                    "error": "unsupported_parameter",
                    "parameter": "protect",
                    "message": ("protect is not supported in M2.5 Step 0 (fail-closed); "
                                "omit protect or pass {}. Zero writes performed."),
                    "writes": 0,
                }
                return live_call("_tool_content", _tool_content, payload, True)
        pid = live_call("_resolve_pid", _resolve_pid, args.get("pid"))
        timeout = _T.DEFAULT_WRITE_TIMEOUT if name in _WRITE_TOOLS else _T.PIPE_TIMEOUT
        legacy_cmd = None
        if name == "gp8_get_score_summary":
            doc = args.get("document_id")
            cmd = "score_summary" + ((" " + doc) if doc else "")
            if args.get("compact") or args.get("include_lint"):
                legacy_cmd = cmd
                cmd = "score_summary " + (doc or "-")
                if args.get("compact"):
                    cmd += " compact"
                if args.get("include_lint"):
                    cmd += " lint"
        elif name == "gp8_read_bars":
            tids = args.get("track_ids") or []
            track_spec = "all" if not tids else ",".join(str(int(x)) for x in tids)
            cmd = "read_bars %s %d %d" % (track_spec, int(args["bar_from"]), int(args["bar_to"]))
            doc = args.get("document_id")
            if doc:
                cmd += " " + doc
        elif name == "gp8_get_changes":
            cmd = "get_changes %s %s" % (args["document_id"], args["since_revision"])
        elif name == "gp8_stack_state":
            cmd = "stack_state %s" % args["document_id"]
        elif name == "gp8_get_cursor_state":
            cmd = "cursor_state"
        elif name == "gp8_version_gate":
            cmd = "version_gate"
        elif name == "gp8_get_document_state":
            payload = _read_document_state(pid, args, timeout)
        elif name == "gp8_apply_edits":
            cmd = args["_pipe_command"]
        elif name == "gp8_undo":
            cmd = "undo %s" % args["document_id"]
            if args.get("request_id"):
                cmd += " request %s" % args["request_id"]
            elif args.get("steps") is not None:
                cmd += " steps %d" % int(args["steps"])
        elif name == "gp8_redo":
            cmd = "redo %s" % args["document_id"]
            if args.get("steps") is not None:
                cmd += " steps %d" % int(args["steps"])
        elif name == "gp8_backup":
            cmd = "backup %s" % args["document_id"]
        elif name == "gp8_save":
            cmd = "save %s" % args["document_id"]
            if args.get("force"):
                cmd += " force"
            if args.get("clear_undo"):
                cmd += " clear_undo"
            if args.get("compact"):
                legacy_cmd = cmd
                cmd += " compact"
        elif name == "gp8_add_track":
            idx_tok = "-" if "index" not in args else str(int(args["index"]))
            dbc = int(args.get("default_bar_count", 4))
            cb = 1 if args.get("clear_bars", True) else 0
            adbc = 1 if args.get("apply_default_bar_count", False) else 0
            mr = 1 if args.get("multi_rest", False) else 0
            vt = int(args.get("view_type", 0))
            anbs = 1 if args.get("allow_non_blank_seed", True) else 0
            cmd = "add_track %s %d %s %d %d %d %d %d %d" % (
                args["document_id"], int(args["seed_track"]), idx_tok, dbc, cb, adbc, mr, vt, anbs)
        else:
            raise RpcError(-32602, "Invalid params: unknown tool %r" % (name,))
        if name != "gp8_get_document_state":
            payload = _T.pipe_call_compat(pid, cmd, timeout, legacy_cmd)
        payload = post_process_pipe_payload(name, payload, args, pid)
        if name == "gp8_apply_edits" and args.get("response_mode") == "compact":
            payload = _compact_apply_edits_payload(payload)
        elif name == "gp8_get_score_summary" and payload.get("ok") is True:
            if args.get("include_lint") and "lint" not in payload:
                payload["lint"] = _compute_score_lint(payload)
            if args.get("compact") and payload.get("compact") is not True:
                payload = _compact_score_summary_payload(payload)
        elif name == "gp8_save" and args.get("compact") and payload.get("ok") is True:
            payload = {k: v for k, v in payload.items()
                       if k not in ("dll", "dllVersion", "note") and not k.endswith("Before")}
        elif name == "gp8_read_bars" and (args.get("fields") or args.get("omit_defaults")):
            payload = _shape_read_bars_payload(payload, args.get("fields"), bool(args.get("omit_defaults")))
        is_error = payload.get("ok") is not True
        return live_call("_tool_content", _tool_content, payload, is_error)
    except PipeFailure as e:
        return live_call("_tool_content", _tool_content, pipe_failure_result(name, e), True)
