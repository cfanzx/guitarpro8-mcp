static void appendMixStatus(std::string &o, const ChainInfo &ci, uintptr_t gb,
                            const std::string &revision, bool includeMaximum)
{
    o += ",\"mixRevision\":" + jsonStrOrNull(!revision.empty(), revision);
    appendDocumentDirty(o, ci);
    uintptr_t stack = 0;
    bool haveStack = gb >= 0x10000 && safeCallPtr(gb + RVA_SCORE_COMMANDSTACK, (const void *)ci.score, stack)
                     && stack >= 0x10000;
    uint32_t undo = 0, maximum = 0;
    bool undoOk = haveStack && safeCallU32(gb + RVA_CMD_UNDOCOUNT, (const void *)stack, undo);
    o += ",\"undoCount\":" + jsonOptInt(undoOk, undo);
    if (includeMaximum) {
        bool maxOk = haveStack && safeCallU32(gb + RVA_CMD_MAXIMUM_UNDO, (const void *)stack, maximum);
        o += ",\"maximumUndo\":" + jsonOptInt(maxOk, maximum);
    }
}

static std::string docStateJson(const std::string &arg)
{
    const auto tokens = splitTokens(arg);
    std::string requestedDoc;
    bool lite = false, compact = false, includeMix = false, mixCompact = false;
    bool includeTabs = false, tabsCompact = false;
    int filter = -1;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto &flag = tokens[i];
        if (flag == "lite" && !lite) lite = true;
        else if (flag == "compact" && !compact) compact = true;
        else if (flag == "mix_compact" && !mixCompact) mixCompact = true;
        else if ((flag == "mix" || flag.compare(0, 4, "mix=") == 0) && !includeMix) {
            includeMix = true;
            if (flag != "mix" && !parseMixTrack(flag.substr(4), filter))
                return errorJson("doc_state", "invalid_argument", "expected mix=<nonnegative track>");
        } else if ((flag == "tabs" || flag == "tabs_compact") && !includeTabs) {
            includeTabs = true;
            tabsCompact = flag == "tabs_compact";
        } else if (i == 0) {
            if (flag != "-") requestedDoc = flag;
        } else {
            return errorJson("doc_state", "invalid_argument", "unknown or duplicate flag: " + flag);
        }
    }
    if (lite && includeMix) return errorJson("doc_state", "invalid_argument", "lite conflicts with mix");
    if (mixCompact && !includeMix) return errorJson("doc_state", "invalid_argument", "mix_compact requires mix");

    ChainInfo ci;
    std::vector<DocumentTab> tabs;
    if (!resolveChain(ci, includeTabs ? &tabs : nullptr))
        return errorJson("doc_state", "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson("doc_state", "no_active_document", "no_current_document_view");
    const std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (!requestedDoc.empty() && requestedDoc != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"doc_state\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, requestedDoc);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, curDoc);
        o += "}";
        return o;
    }
    const uintptr_t gb = moduleBase(L"GPCore.dll");
    if (includeMix && gb < 0x10000) return errorJson("doc_state", "gpcore_missing");
    if (includeMix && mixTrackOutOfRange(gb, ci.score, filter))
        return errorJson("doc_state", "track_index_out_of_range");

    std::string o = "{\"ok\":true,\"cmd\":\"doc_state\"";
    if (!compact) {
        o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
        appendJsonString(o, kDllVersion);
    }
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    std::shared_ptr<Snapshot> snap;
    std::string mixRevision;
    if (!lite) {
        snap = makeSnapshot();
        if (snap && snap->ok && snap->documentId != curDoc)
            return errorJson("doc_state", "document_id_mismatch", "active document changed during snapshot");
        if (includeMix) {
            o += ",\"mix\":";
            mixRevision = scanMix(gb, ci.score, snap.get(), filter, &o, mixCompact, true);
            if (mixRevision.empty()) return errorJson("doc_state", "mix_read_failed");
        } else {
            mixRevision = computeMixRevision(gb, ci.score, snap.get());
        }
    }
    appendMixStatus(o, ci, gb, mixRevision, true);
    appendDocumentPaths(o, ci, nullptr, compact);
    o += ",\"revision\":";
    if (snap && snap->ok) appendJsonString(o, snap->revision);
    else o += "null";
    if (!compact) o += ",\"note\":\"isDirty/openedFilePath/saveFilePath via IDocument Qt properties\"";
    if (includeTabs) {
        std::string error;
        const auto result = documentListJson(tabs, ci.viewCurrent ? ci.view : nullptr, tabsCompact, error);
        if (result.empty()) return errorJson("doc_state", "document_view_unavailable", error);
        o += ",\"tabs\":";
        o += result;
    }
    o += "}";
    return o;
}

struct UndoCounts {
    unsigned undo = 0, redo = 0, maximum = 0;
};

static bool readUndoCountsSeh(const WriteCtx &w, UndoCounts &counts) noexcept
{
    __try {
        counts.undo = wrUndoCount(w);
        counts.redo = wrRedoCount(w);
        counts.maximum = wrMaximumUndo(w);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void appendSaveUndoResult(std::string &o, QWidget *savedView, const std::string &docId,
                                 bool savedClean, bool compact)
{
    ChainInfo ci;
    UndoCounts before, after;
    WriteCtx w;
    std::string err, ctxError;
    bool beforeOk = false, afterOk = false, dirtyOk = false, dirty = false, cleared = false;
    if (!savedClean) {
        err = "save_not_effective";
    } else if (!resolveViewChain(ci, savedView) || ensureDocumentId(ci.view, ci.idoc, ci.score) != docId) {
        // Save may run UI callbacks. Never clear a replaced view's score.
        err = "document_view_changed";
    } else if (!makeWriteCtx(ci, w, ctxError)) {
        err = ctxError;
    } else if (readMacroDepth((uintptr_t)w.commandStack) != 0) {
        err = "clear_undo_while_macro";
    } else if (!readUndoCountsSeh(w, before)) {
        err = "undo_counts_unavailable";
    } else {
        beforeOk = true;
        QPointer<QObject> doc(reinterpret_cast<QObject *>(ci.idoc));
        const bool called = safeCallVoid(w.gpcoreBase + RVA_SCORE_CLEAR_UNDO, w.score);
        // Preserve request replay protection, but never let a recycled stack
        // depth authorize undo of later edits, even after a partial clear.
        {
            std::lock_guard<std::mutex> lk(g_reqRecMutex);
            for (auto &entry : g_reqRecords)
                if (entry.second.docId == docId) entry.second.undoHistoryInvalidated = true;
        }
        afterOk = readUndoCountsSeh(w, after);
        QVariant v;
        dirtyOk = readQtProperty(doc, "isDirty", v) && v.type() == QVariant::Bool;
        dirty = dirtyOk && v.toBool();
        if (!called) err = "clear_undo_failed";
        else if (!afterOk || !dirtyOk) err = "clear_undo_readback_unavailable";
        else if (after.undo || after.redo || dirty) err = "clear_undo_not_effective";
        else cleared = true;
    }
    const unsigned remaining = after.maximum > after.undo ? after.maximum - after.undo : 0;
    o += ",\"undoCleared\":" + jsonBool(cleared);
    if (!compact) o += ",\"undoCountBefore\":" + jsonOptInt(beforeOk, before.undo);
    o += ",\"undoCountAfter\":" + jsonOptInt(afterOk, after.undo);
    if (!compact) {
        o += ",\"redoCountBefore\":" + jsonOptInt(beforeOk, before.redo);
        o += ",\"redoCountAfter\":" + jsonOptInt(afterOk, after.redo);
        o += ",\"maximumUndoBefore\":" + jsonOptInt(beforeOk, before.maximum);
        o += ",\"maximumUndoAfter\":" + jsonOptInt(afterOk, after.maximum);
    }
    o += ",\"undoRemainingAfter\":" + jsonOptInt(afterOk, remaining);
    o += ",\"isDirtyAfterClear\":";
    o += dirtyOk ? jsonBool(dirty) : "null";
    if (!err.empty()) {
        o += ",\"undoClearError\":";
        appendJsonString(o, err);
    }
}

static std::string saveDocumentJson(const std::string &arg)
{
    const auto st = splitTokens(arg);
    if (st.empty()) return errorJson("save", "invalid_argument", "usage: save <doc> [force] [clear_undo] [compact]");
    const std::string &requestedDoc = st[0];
    bool forceSave = false, clearUndo = false, compact = false;
    for (size_t i = 1; i < st.size(); ++i) {
        const std::string flag = lowerCopy(st[i]);
        if (flag == "force" && !forceSave) forceSave = true;
        else if (flag == "clear_undo" && !clearUndo) clearUndo = true;
        else if (flag == "compact" && !compact) compact = true;
        else return errorJson("save", "invalid_argument", "usage: save <doc> [force] [clear_undo] [compact]");
    }
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("save", "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson("save", "no_active_document", "no_current_document_view");
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (requestedDoc != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"save\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, requestedDoc);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, curDoc);
        o += "}";
        return o;
    }
    QPointer<QWidget> savedView(ci.view);
    QPointer<QObject> docObj(reinterpret_cast<QObject *>(ci.idoc));
    QVariant vDirty, vOpened, vSave;
    bool dirtyOk = readQtProperty(docObj, "isDirty", vDirty);
    bool openedOk = readQtProperty(docObj, "openedFilePath", vOpened);
    bool saveOk = readQtProperty(docObj, "saveFilePath", vSave);
    if (!dirtyOk || !openedOk || !saveOk)
        return errorJson("save", "document_state_unavailable", "isDirty/openedFilePath/saveFilePath properties unavailable");
    bool dirty = vDirty.toBool();
    std::string opened = qstringBytes(vOpened).constData();
    std::string savePath = qstringBytes(vSave).constData();
    if (!dirty && !forceSave)
        return errorJson("save", "save_not_dirty", "document is not dirty; nothing to save");
    if (opened.empty() || savePath.empty())
        return errorJson("save", "unsaved_document_unbound", "openedFilePath/saveFilePath is empty");
    if (opened != savePath)
        return errorJson("save", "save_binding_mismatch", "openedFilePath != saveFilePath");
    if (savePath.find("://") != std::string::npos)
        return errorJson("save", "save_path_not_local", "saveFilePath is not a local filesystem path");
    if (savePath.size() < 3 || (savePath[savePath.size() - 3] != '.') ||
        (tolower((unsigned char)savePath[savePath.size() - 2]) != 'g') ||
        (tolower((unsigned char)savePath[savePath.size() - 1]) != 'p'))
        return errorJson("save", "save_path_not_gp", "saveFilePath must end with .gp");
    QString qSavePath = vSave.toString();
    std::wstring wSavePath(reinterpret_cast<const wchar_t *>(qSavePath.utf16()), (size_t)qSavePath.size());
    DWORD attr = GetFileAttributesW(wSavePath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
        return errorJson("save", "save_path_missing", "bound .gp file does not exist");
    HANDLE h = CreateFileW(wSavePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return errorJson("save", "save_path_not_writable", "bound .gp file is not writable");
    CloseHandle(h);
    {
        WriteCtx wchk;
        std::string werr;
        if (makeWriteCtx(ci, wchk, werr)) {
            if (readMacroDepth((uintptr_t)wchk.commandStack) != 0)
                return errorJson("save", "save_while_macro", "a macro/operation is active; refusing to save");
        }
    }
    uintptr_t mainBase = moduleBase(nullptr);
    bool ret = false;
    // task-71 B1: true Ctrl+S Save path = IDocument::save(SavePermissionOption=0), RVA 0x3D3580.
    if (mainBase < 0x10000 || !safeCallBoolU32(mainBase + RVA_EXE_IDOC_SAVE, (void *)ci.idoc, 0, ret))
        return errorJson("save", "save_ui_error", "IDocument::save threw");
    QVariant vDirty2, vOpened2, vSave2;
    bool dirtyOk2 = readQtProperty(docObj, "isDirty", vDirty2) && vDirty2.type() == QVariant::Bool;
    bool openedOk2 = readQtProperty(docObj, "openedFilePath", vOpened2);
    bool saveOk2 = readQtProperty(docObj, "saveFilePath", vSave2);
    bool dirty2 = dirtyOk2 ? vDirty2.toBool() : true;
    std::string opened2 = openedOk2 ? std::string(qstringBytes(vOpened2).constData()) : std::string();
    std::string save2 = saveOk2 ? std::string(qstringBytes(vSave2).constData()) : std::string();
    WIN32_FILE_ATTRIBUTE_DATA fad;
    unsigned long long fsize = 0;
    bool fileOk = GetFileAttributesExW(wSavePath.c_str(), GetFileExInfoStandard, &fad) != 0;
    if (fileOk) fsize = ((unsigned long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    bool effective = ret && dirtyOk2 && !dirty2 && opened2 == opened && save2 == savePath;
    std::string o = "{\"ok\":";
    o += effective ? "true" : "false";
    o += ",\"cmd\":\"save\"";
    if (!compact) {
        o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
        appendJsonString(o, kDllVersion);
    }
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"saved\":"; o += effective ? "true" : "false";
    o += ",\"forced\":"; o += forceSave ? "true" : "false";
    o += ",\"rawReturn\":"; o += ret ? "true" : "false";
    if (!compact) o += ",\"isDirtyBefore\":" + jsonBool(dirty);
    o += ",\"isDirtyAfter\":"; o += dirty2 ? "true" : "false";
    o += ",\"isDirtyOkAfter\":"; o += dirtyOk2 ? "true" : "false";
    o += ",\"saveFilePath\":"; appendJsonString(o, save2);
    o += ",\"openedFilePath\":"; appendJsonString(o, opened2);
    o += ",\"fileExistsAfter\":"; o += fileOk ? "true" : "false";
    o += ",\"fileSizeAfter\":" + std::to_string(fsize);
    if (clearUndo)
        appendSaveUndoResult(o, savedView.data(), curDoc, effective && !dirty2, compact);
    if (!effective) {
        o += ",\"error\":\"save_not_effective\",\"detail\":\"IDocument::save(0) returned but isDirty/paths/file were not verified\"";
    } else if (!compact) {
        o += ",\"note\":\"true IDocument::save(SavePermissionOption=0); saveToFile is not used. Save Error modal on write failure and UI auto-backup side effect are not reproduced; preflight checks are fail-closed before the call.\"";
    }
    o += '}';
    return o;
}
