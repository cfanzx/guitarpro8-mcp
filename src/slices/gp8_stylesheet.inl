// Live Score stylesheet. All calls run on the GUI thread after the version gate.
static bool readDocDirtyFlag(const ChainInfo &ci, bool &dirtyOk); // gp8_ui_window.inl

struct StyleOpt8 {
    int32_t value;
    uint8_t engaged;
    uint8_t pad[3];
};
static_assert(sizeof(StyleOpt8) == 8, "optional<enum> must be 8 bytes");

// Table order is the pipe order. Name indices are native enum values (0..2).
static constexpr const char *kStyleVisibility[] = {"visible", "hidden", "gone"};
static constexpr const char *kStyleDisplay[] = {"visible", "hidden", "auto"};
static constexpr const char *kStyleHideEmpty[] = {"after_first_system", "all_systems", "never"};

struct StyleField {
    const char *key;
    uint32_t getter;
    uint32_t setter;
    const char *const (&names)[3];
};
static constexpr StyleField kStyleFields[] = {
    {"headerDiagrams",   RVA_STYLE_GET_HEADER_DIAG_VIS,   RVA_STYLE_SET_HEADER_DIAG_VIS,   kStyleVisibility},
    {"scoreDiagrams",    RVA_STYLE_GET_SCORE_DIAG_VIS,    RVA_STYLE_SET_SCORE_DIAG_VIS,    kStyleVisibility},
    {"headerChordNames", RVA_STYLE_GET_HEADER_CHORD_NAME, RVA_STYLE_SET_HEADER_CHORD_NAME, kStyleDisplay},
    {"scoreChordNames",  RVA_STYLE_GET_SCORE_CHORD_NAME,  RVA_STYLE_SET_SCORE_CHORD_NAME,  kStyleDisplay},
    {"hideEmptyStaves",  RVA_STYLE_GET_HIDE_EMPTY_STAVES, RVA_STYLE_SET_HIDE_EMPTY_STAVES, kStyleHideEmpty},
};
static constexpr size_t kStyleFieldCount = _countof(kStyleFields);

struct StylesheetSnap {
    bool ok = false;
    uintptr_t style = 0; // Borrowed from Score. Never dereference across processEvents.
    std::string values[kStyleFieldCount];
};

static bool readStylesheetState(uintptr_t gb, uintptr_t score, StylesheetSnap &out)
{
    out.ok = false;
    uintptr_t shared = 0;
    if (gb < 0x10000 || score < 0x10000 ||
        !safeCallPtr(gb + RVA_SCORE_NEW_STYLESHEET, (const void *)score, shared) ||
        !readU64(shared, out.style) || out.style < 0x10000)
        return false;

    for (size_t i = 0; i < kStyleFieldCount; ++i) {
        const StyleField &field = kStyleFields[i];
        int32_t value = -1;
        if (!safeCallI32(gb + field.getter, (const void *)out.style, value) || value < 0 || value > 2)
            return false;
        out.values[i] = field.names[value];
    }
    out.ok = true;
    return true;
}

static void appendStylesheetJson(std::string &o, const StylesheetSnap &st)
{
    o += "{\"ok\":" + jsonBool(st.ok);
    for (size_t i = 0; i < kStyleFieldCount; ++i) {
        o += ",\"";
        o += kStyleFields[i].key;
        o += "\":";
        if (st.ok) appendJsonString(o, st.values[i]); else o += "null";
    }
    o += "}";
}

static bool safeSetStyleField(uintptr_t fn, uintptr_t style, const StyleOpt8 *option) noexcept
{
    __try {
        ((void (__cdecl *)(void *, const StyleOpt8 *))fn)((void *)style, option);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static std::string setStylesheetJson(const std::string &arg)
{
    const char *cmd = "set_stylesheet";
    const auto t = splitTokens(arg);
    const bool compact = t.size() == 2 + kStyleFieldCount && t.back() == "compact";
    if (!compact && t.size() != 1 + kStyleFieldCount)
        return errorJson(cmd, "invalid_argument", "expected document id and five stylesheet fields [compact]");

    // Validate the entire patch before the first setter. A zeroed option clears
    // the override, while '-' skips the setter even if the effective value matches.
    StyleOpt8 options[kStyleFieldCount] = {};
    bool specified = false;
    for (size_t i = 0; i < kStyleFieldCount; ++i) {
        const std::string &token = t[i + 1];
        if (token == "-") continue;
        specified = true;
        if (token == "clear") continue;
        for (int32_t n = 0; n < 3; ++n) {
            if (token == kStyleFields[i].names[n]) {
                options[i] = StyleOpt8{n, 1, {0, 0, 0}};
                break;
            }
        }
        if (!options[i].engaged)
            return errorJson(cmd, "invalid_argument", kStyleFields[i].key);
    }
    if (!specified) return errorJson(cmd, "no_fields_specified");

    ChainInfo ci;
    if (!resolveChain(ci)) return errorJson(cmd, "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson(cmd, "no_active_document", "no_current_document_view");
    const std::string doc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != doc) {
        std::string o = "{\"ok\":false,\"cmd\":\"set_stylesheet\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, doc); o += "}";
        return o;
    }
    const uintptr_t gb = moduleBase(L"GPCore.dll");
    const uintptr_t exeBase = moduleBase(nullptr);
    if (gb < 0x10000) return errorJson(cmd, "gpcore_missing");
    if (exeBase < 0x10000) return errorJson(cmd, "exe_missing");

    StylesheetSnap before, after;
    if (!readStylesheetState(gb, ci.score, before))
        return errorJson(cmd, "stylesheet_unavailable");
    bool dirtyOk = false;
    const bool dirtyBefore = readDocDirtyFlag(ci, dirtyOk);
    if (!dirtyOk) return errorJson(cmd, "dirty_state_unknown");

    // Inherited values are indistinguishable from explicit overrides. Always
    // apply "clear", even if it may leave the effective value unchanged.
    bool needsWrite = false;
    for (size_t i = 0; i < kStyleFieldCount; ++i) {
        const auto &token = t[i + 1];
        if (token != "-" && (token == "clear" || token != before.values[i])) needsWrite = true;
    }
    ChainInfo current = ci;
    bool verified = true;
    if (needsWrite) {
        for (size_t i = 0; i < kStyleFieldCount; ++i) {
            if (t[i + 1] == "-") continue;
            if (!safeSetStyleField(gb + kStyleFields[i].setter, before.style, &options[i]))
                return errorJson(cmd, "stylesheet_set_failed", std::string(kStyleFields[i].key) + ": possible partial write");
        }
        if (!safeCallVoid(gb + RVA_SCORE_UPDATE_TRANSPOSITION_PITCHES, (void *)ci.score))
            return errorJson(cmd, "transposition_update_failed", "stylesheet already written");
        uint64_t evSlot[2] = {0, 0};
        if (!safeCallVoidPtr2(exeBase + RVA_EXE_EMIT_STYLESHEET_CHANGED, (void *)ci.score, nullptr, evSlot))
            return errorJson(cmd, "stylesheet_notification_failed", "stylesheet already written");

        // Retry only the readback. Queued work can replace the document, so
        // rebind on each pass before accessing the score or setting dirty.
        QCoreApplication::sendPostedEvents(nullptr, 0);
        for (int budget : {15, 30}) {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, budget);
            current = ChainInfo{};
            if (!resolveChain(current) || (current.viewCount > 1 && !current.viewCurrent) ||
                ensureDocumentId(current.view, current.idoc, current.score) != doc)
                return errorJson(cmd, "document_id_mismatch", "active document changed after stylesheet write");
            verified = readStylesheetState(gb, current.score, after);
            for (size_t i = 0; verified && i < kStyleFieldCount; ++i) {
                if (options[i].engaged && after.values[i] != t[i + 1]) verified = false;
            }
            if (verified) break;
        }
        if (!after.ok) return errorJson(cmd, "stylesheet_readback_failed", "stylesheet already written");
    } else {
        after = before;
    }

    bool changed = false;
    for (size_t i = 0; i < kStyleFieldCount; ++i)
        if (before.values[i] != after.values[i]) changed = true;
    bool dirtyAfter = needsWrite ? readDocDirtyFlag(current, dirtyOk) : dirtyBefore;
    if (changed && dirtyOk && !dirtyAfter) {
        if (!safeCallVoidBool(exeBase + RVA_EXE_IDOC_SET_DIRTY, (void *)current.idoc, true))
            return errorJson(cmd, "set_dirty_failed", "stylesheet already written");
        dirtyAfter = readDocDirtyFlag(current, dirtyOk);
    }

    const bool ok = verified && dirtyOk && (!changed || dirtyAfter);
    std::string o = "{\"ok\":" + jsonBool(ok) + ",\"cmd\":\"set_stylesheet\",\"documentId\":";
    appendJsonString(o, doc);
    o += ",\"changed\":" + jsonBool(changed);
    if (!compact) {
        o += ",\"before\":"; appendStylesheetJson(o, before);
    }
    o += ",\"after\":"; appendStylesheetJson(o, after);
    if (!compact) o += ",\"isDirtyBefore\":" + jsonBool(dirtyBefore);
    o += ",\"isDirtyAfter\":"; o += dirtyOk ? jsonBool(dirtyAfter) : "null";
    o += ",\"notified\":" + jsonBool(needsWrite);
    if (!verified) o += ",\"error\":\"stylesheet_readback_mismatch\"";
    else if (!dirtyOk) o += ",\"error\":\"dirty_state_unknown\"";
    else if (!ok) o += ",\"error\":\"set_dirty_failed\"";
    o += "}";
    return o;
}
