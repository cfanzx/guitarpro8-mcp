// Extracted verbatim from Gp8HandM25.cpp: window/action diagnostics and
// A-class UI switches / views / playbackState / zoom / transport.
// ---------------------------------------------------- diagnostics (v0 merged)

static void appendWidgetFields(std::string &out, QWidget *w)
{
    out += "\"title\":";
    appendJsonString(out, toUtf8(w->windowTitle()));
    out += ",\"visible\":";
    out += w->isVisible() ? "true" : "false";
    out += ",\"minimized\":";
    out += w->isMinimized() ? "true" : "false";
    out += ",\"geometry\":[";
    out += std::to_string((long)w->x()) + "," + std::to_string((long)w->y()) + "," +
           std::to_string((long)w->width()) + "," + std::to_string((long)w->height());
    out += "]";
}

static std::string buildListWindows()
{
    const QList<QWidget *> ws = QApplication::topLevelWidgets();
    std::string out = "{\"ok\":true,\"cmd\":\"list_windows\",\"count\":" +
                      std::to_string((long long)ws.size()) + ",\"windows\":[";
    bool first = true;
    for (QWidget *w : ws) {
        if (!w)
            continue;
        if (!first)
            out += ",";
        first = false;
        out += "{\"class\":";
        appendJsonString(out, classNameOf(w));
        out += ",\"objectName\":";
        appendJsonString(out, toUtf8(w->objectName()));
        out += ",\"ptr\":";
        appendJsonString(out, ptrString(w));
        out += ",";
        appendWidgetFields(out, w);
        out += "}";
    }
    out += "]}";
    return out;
}

static void appendNodeJson(std::string &out, QObject *o, int depth, int maxDepth)
{
    out += "{\"class\":";
    appendJsonString(out, classNameOf(o));
    out += ",\"objectName\":";
    appendJsonString(out, toUtf8(o->objectName()));
    if (o->isWidgetType()) {
        QWidget *w = static_cast<QWidget *>(o);
        out += ",";
        appendWidgetFields(out, w);
    }
    if (depth < maxDepth) {
        const QObjectList &kids = o->children();
        out += ",\"children\":[";
        bool first = true;
        for (QObject *k : kids) {
            if (!k)
                continue;
            if (!first)
                out += ",";
            first = false;
            appendNodeJson(out, k, depth + 1, maxDepth);
        }
        out += "]";
    }
    out += "}";
}

static std::string buildDumpTree(int maxDepth)
{
    const QList<QWidget *> ws = QApplication::topLevelWidgets();
    std::string out = "{\"ok\":true,\"cmd\":\"dump_tree\",\"depth\":" +
                      std::to_string((long)maxDepth) + ",\"roots\":[";
    bool first = true;
    for (QWidget *w : ws) {
        if (!w)
            continue;
        if (!first)
            out += ",";
        first = false;
        appendNodeJson(out, w, 0, maxDepth);
    }
    out += "]}";
    return out;
}

static std::string buildDumpActions()
{
    std::vector<QAction *> acts;
    std::set<QAction *> seen;
    auto addAction = [&](QAction *a) {
        if (a && seen.insert(a).second) acts.push_back(a);
    };
    const QList<QWidget *> ws = QApplication::allWidgets();
    for (QWidget *w : ws) {
        if (!w) continue;
        for (QAction *a : w->actions()) addAction(a);
        for (QAction *a : w->findChildren<QAction *>()) addAction(a);
    }
    wchar_t actW[1024] = L"";
    buildDefaultTempPath(actW, 1024, L"logs", L"actions-runtime.json");
    int actLen = WideCharToMultiByte(CP_UTF8, 0, actW, -1, nullptr, 0, nullptr, nullptr);
    std::string path;
    if (actLen > 1) {
        path.resize((size_t)actLen - 1);
        WideCharToMultiByte(CP_UTF8, 0, actW, -1, &path[0], actLen, nullptr, nullptr);
    } else {
        path = "actions-runtime.json";
    }
    std::string out = "{\"ok\":true,\"cmd\":\"dump_actions\",\"count\":" + std::to_string((long long)acts.size()) + ",\"actions\":[";
    bool first = true;
    for (QAction *a : acts) {
        if (!first) out += ",";
        first = false;
        out += "{\"objectName\":"; appendJsonString(out, toUtf8(a->objectName()));
        out += ",\"text\":"; appendJsonString(out, toUtf8(a->text()));
        out += ",\"iconText\":"; appendJsonString(out, toUtf8(a->iconText()));
        out += ",\"shortcut\":"; appendJsonString(out, toUtf8(a->shortcut().toString()));
        out += ",\"toolTip\":"; appendJsonString(out, toUtf8(a->toolTip()));
        out += ",\"statusTip\":"; appendJsonString(out, toUtf8(a->statusTip()));
        out += ",\"enabled\":"; out += a->isEnabled() ? "true" : "false";
        out += ",\"visible\":"; out += a->isVisible() ? "true" : "false";
        out += ",\"checkable\":"; out += a->isCheckable() ? "true" : "false";
        out += ",\"checked\":"; out += a->isChecked() ? "true" : "false";
        out += ",\"separator\":"; out += a->isSeparator() ? "true" : "false";
        QMenu *m = a->menu();
        out += ",\"hasMenu\":"; out += m ? "true" : "false";
        out += ",\"menuTitle\":"; appendJsonString(out, m ? toUtf8(m->title()) : std::string());
        out += ",\"parentClass\":"; appendJsonString(out, a->parent() ? classNameOf(a->parent()) : std::string());
        out += ",\"parentObjectName\":"; appendJsonString(out, a->parent() ? toUtf8(a->parent()->objectName()) : std::string());
        out += ",\"hierarchy\":[";
        bool hf = true;
        for (QObject *p = a->parent(); p; p = p->parent()) {
            if (!hf) out += ",";
            hf = false;
            std::string hs = classNameOf(p);
            std::string on = toUtf8(p->objectName());
            if (!on.empty()) hs += ":" + on;
            if (p->isWidgetType()) {
                std::string wt = toUtf8(static_cast<QWidget *>(p)->windowTitle());
                if (!wt.empty()) hs += "[" + wt + "]";
            }
            appendJsonString(out, hs);
        }
        out += "],\"associatedWidgets\":[";
        bool af = true;
        for (QWidget *w : a->associatedWidgets()) {
            if (!af) out += ",";
            af = false;
            std::string s = classNameOf(w);
            std::string on = toUtf8(w->objectName());
            if (!on.empty()) s += ":" + on;
            appendJsonString(out, s);
        }
        out += "]}";
    }
    out += "]}";
    try {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (f) f.write(out.data(), (std::streamsize)out.size());
    } catch (...) {
    }
    std::string summary = "{\"ok\":true,\"cmd\":\"dump_actions\",\"count\":" + std::to_string((long long)acts.size()) + ",\"path\":";
    appendJsonString(summary, path);
    summary += ",\"bytes\":" + std::to_string((long long)out.size()) + "}";
    return summary;
}

static std::string buildScoreChain()
{
    uintptr_t exeBase = moduleBase(nullptr);
    uintptr_t gpcoreBase = moduleBase(L"GPCore.dll");
    ChainInfo ci;
    bool ok = resolveChain(ci);
    std::string out = "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"cmd\":\"score_chain\",\"pid\":";
    out += std::to_string((unsigned long)GetCurrentProcessId());
    if (!ok) {
        out += ",\"error\":";
        appendJsonString(out, ci.error);
        out += ",\"viewCount\":" + std::to_string((long long)ci.viewCount);
        out += "}";
        return out;
    }
    out += ",\"exeBase\":";
    appendJsonString(out, ptrString(exeBase));
    out += ",\"gpcoreBase\":";
    appendJsonString(out, ptrString(gpcoreBase));
    out += ",\"windowTitle\":";
    appendJsonString(out, mainWindowTitle());
    out += ",\"viewCount\":" + std::to_string((long long)ci.viewCount);
    out += ",\"view\":{\"ptr\":";
    appendJsonString(out, ptrString(ci.viewPtr));
    out += ",\"class\":";
    appendJsonString(out, ci.viewClass);
    out += ",\"objectName\":";
    appendJsonString(out, ci.viewObjectName);
    out += ",\"visible\":";
    out += ci.viewVisible ? "true" : "false";
    out += ",\"isCurrentInStack\":";
    out += ci.viewCurrent ? "true" : "false";
    out += "}";
    out += ",\"chain\":{\"view\":";
    appendJsonString(out, ptrString(ci.viewPtr));
    out += ",\"impl\":";
    appendJsonString(out, ptrString(ci.impl));
    out += ",\"idoc\":";
    appendJsonString(out, ptrString(ci.idoc));
    out += ",\"idocCtrl\":";
    appendJsonString(out, ptrString(ci.idocCtrl));
    out += ",\"data\":";
    appendJsonString(out, ptrString(ci.data));
    out += ",\"score\":";
    appendJsonString(out, ptrString(ci.score));
    out += ",\"scoreCtrl\":";
    appendJsonString(out, ptrString(ci.scoreCtrl));
    out += "}";

    uint32_t tc = 0;
    bool tcOk = safeCallU32(gpcoreBase + RVA_SCORE_TRACKCOUNT, (const void *)ci.score, tc);
    out += ",\"trackCountCallOk\":";
    out += tcOk ? "true" : "false";
    if (tcOk)
        out += ",\"trackCountCall\":" + std::to_string((unsigned long)tc);
    int32_t sid = 0;
    bool idOk = safeCallI32(gpcoreBase + RVA_SCORE_ID, (const void *)ci.score, sid);
    out += ",\"scoreIdCallOk\":";
    out += idOk ? "true" : "false";
    if (idOk)
        out += ",\"scoreId\":" + std::to_string((long long)sid);
    uint64_t sm = 0;
    bool smOk = readU64(ci.score + 0x38, sm);
    out += ",\"scoreModelPtrOk\":";
    out += (smOk && sm >= 0x10000) ? "true" : "false";
    if (smOk)
        out += ",\"scoreModelPtr\":";
    if (smOk)
        appendJsonString(out, ptrString((uintptr_t)sm));
    uintptr_t exeCursor = 0;
    bool curOk = safeCallPtrNoArg(exeBase + RVA_EXE_ACTIVE_CURSOR, exeCursor);
    out += ",\"exeCursorCallOk\":";
    out += curOk ? "true" : "false";
    out += ",\"cursorMatchesScorePlus0x50\":";
    out += (curOk && exeCursor != 0 && exeCursor == ci.score + 0x50) ? "true" : "false";
    uintptr_t ps = 0;
    bool psOk = curOk && exeCursor != 0 &&
                safeCallPtr(gpcoreBase + RVA_CURSOR_PARENTSCORE_C, (const void *)exeCursor, ps);
    out += ",\"parentScoreCallOk\":";
    out += psOk ? "true" : "false";
    out += ",\"parentScoreMatches\":";
    out += (psOk && ps == ci.score) ? "true" : "false";

    std::string title;
    out += ",\"docPath\":";
    std::string p30, p38;
    readQStringValue(ci.data + 0x30, p30);
    readQStringValue(ci.data + 0x38, p38);
    appendJsonString(out, !p30.empty() ? p30 : p38);
    out += "}";
    return out;
}


// -------------------------------------------------- Batch 1 Step 1: UI switches & transport

static bool readDocDirtyFlag(const ChainInfo &ci, bool &dirtyOk)
{
    dirtyOk = false;
    QObject *docObj = reinterpret_cast<QObject *>(ci.idoc);
    QVariant vDirty;
    if (readQtProperty(docObj, "isDirty", vDirty)) {
        dirtyOk = true;
        return vDirty.toBool();
    }
    unsigned char b = 0;
    if (ci.data >= 0x10000 && safeCopy(&b, (const void *)(ci.data + 0x0a), 1)) {
        dirtyOk = true;
        return b != 0;
    }
    return false;
}

static std::string playbackStateName(int32_t raw)
{
    switch (raw) {
    case 0: return "Default";
    case 1: return "Solo";
    case 2: return "Mute";
    default: return "Unknown(" + std::to_string(raw) + ")";
    }
}

static bool parsePlaybackStateName(const std::string &s, int32_t &out)
{
    std::string l = lowerCopy(s);
    if (l == "default" || l == "0") { out = 0; return true; }
    if (l == "solo"    || l == "1") { out = 1; return true; }
    if (l == "mute"    || l == "2") { out = 2; return true; }
    return false;
}

static std::string layoutEnumName(int32_t raw)
{
    switch (raw) {
    case 0: return "Page - Vertical";
    case 1: return "Page - Horizontal";
    case 2: return "Page - Grid";
    case 3: return "Page - Parchment";
    case 4: return "Screen - Vertical";
    case 5: return "Screen - Horizontal";
    default: return "Unknown(" + std::to_string(raw) + ")";
    }
}

static std::string readZoomPolicyString(uintptr_t gb, int32_t raw)
{
    if (gb >= 0x10000) {
        unsigned char sbuf[32];
        memset(sbuf, 0, sizeof(sbuf));
        if (safeCallHiddenFirstI32(gb + RVA_ZOOMPOLICY_TO_STRING, sbuf, raw)) {
            std::string s;
            if (readMsvcString((uintptr_t)sbuf, s) && !s.empty())
                return s;
        }
    }
    return "Unknown(" + std::to_string(raw) + ")";
}

static bool parseZoomPolicyArg(uintptr_t gb, const std::string &arg, int32_t &outRaw, std::string &outName)
{
    int iv = -1;
    if (parseExactInt(arg, iv)) {
        if (iv < 0 || iv > 3) return false;
        outRaw = iv;
        outName = readZoomPolicyString(gb, iv);
        return true;
    }
    if (gb < 0x10000) return false;
    // Match against zoomPolicyToString(0..3) case-insensitively so unknown strings are rejected fail-closed.
    std::string target = lowerCopy(arg);
    for (int32_t i = 0; i <= 3; ++i) {
        std::string nm = readZoomPolicyString(gb, i);
        if (lowerCopy(nm) == target) {
            outRaw = i;
            outName = nm;
            return true;
        }
    }
    return false;
}

static bool resolveConductorController(uintptr_t &ccOut, uintptr_t &rseBaseOut, std::string &reason)
{
    ccOut = 0;
    rseBaseOut = 0;
    uintptr_t exeBase = moduleBase(nullptr);
    uintptr_t rseBase = moduleBase(L"GPRSE.dll");
    if (exeBase < 0x10000) { reason = "exe_base_missing"; return false; }
    if (rseBase < 0x10000) { reason = "gprse_not_loaded"; return false; }
    uintptr_t cc = 0;
    if (!safeCallPtrNoArg(exeBase + RVA_EXE_CONDUCTOR_CONTROLLER, cc)) {
        reason = "conductor_controller_getter_seh";
        return false;
    }
    if (cc < 0x10000) {
        reason = "conductor_controller_null";
        return false;
    }
    char cname[128] = {0};
    if (!safeReadQObjectClassName(cc, cname, sizeof(cname))) {
        reason = "conductor_controller_metaobject_invalid";
        return false;
    }
    if (std::string(cname).find("ConductorController") == std::string::npos) {
        reason = std::string("unexpected_class:") + cname;
        return false;
    }
    ccOut = cc;
    rseBaseOut = rseBase;
    return true;
}

struct TransportState {
    bool available = false;
    std::string reason;
    bool isPlaying = false, isPlayingOk = false;
    bool isLoop = false, isLoopOk = false;
    bool isCountingDown = false, isCountingDownOk = false;
    bool isCountdownLoop = false, isCountdownLoopOk = false;
    bool metronomeEnabled = false, metronomeEnabledOk = false;
    float metronomeVolume = 0.0f; bool metronomeVolumeOk = false;
    bool countdownEnabled = false, countdownEnabledOk = false;
    uint32_t countdownBarCount = 0; bool countdownBarCountOk = false;
    bool playheadOk = false;
    bool phValid = false;
    int32_t phBarIndex = 0;
    int32_t phField08 = 0;
    uint32_t phField0c = 0;
    int32_t phField10 = 0;
    int32_t phField14 = 0;
    int64_t phTick64 = 0;
    int32_t phField20 = 0;
    int32_t phTempoUnit = 0;
    float phFloat28 = 0.0f;
    float phFloat2c = 0.0f;
};

static TransportState readTransportState()
{
    TransportState ts;
    uintptr_t cc = 0, rse = 0;
    if (!resolveConductorController(cc, rse, ts.reason)) {
        ts.available = false;
        return ts;
    }
    ts.available = true;
    ts.isPlayingOk = safeCallBool(rse + RVA_RSE_CC_ISPLAYING, (const void *)cc, ts.isPlaying);
    ts.isLoopOk = safeCallBool(rse + RVA_RSE_CC_ISLOOP, (const void *)cc, ts.isLoop);
    ts.isCountingDownOk = safeCallBool(rse + RVA_RSE_CC_ISCOUNTINGDOWN, (const void *)cc, ts.isCountingDown);
    ts.isCountdownLoopOk = safeCallBool(rse + RVA_RSE_CC_ISCOUNTDOWNLOOP, (const void *)cc, ts.isCountdownLoop);
    ts.metronomeVolumeOk = safeCallFloat(rse + RVA_RSE_CC_METRONOMEVOLUME, (const void *)cc, ts.metronomeVolume);
    uintptr_t met = 0;
    if (safeCallPtr(rse + RVA_RSE_CC_METRONOME, (const void *)cc, met) && met >= 0x10000) {
        ts.metronomeEnabledOk = safeCallBool(rse + RVA_RSE_MET_ISENABLED, (const void *)met, ts.metronomeEnabled);
        ts.countdownEnabledOk = safeCallBool(rse + RVA_RSE_MET_ISCOUNTDOWN, (const void *)met, ts.countdownEnabled);
        ts.countdownBarCountOk = safeCallU32(rse + RVA_RSE_MET_COUNTDOWNBARS, (const void *)met, ts.countdownBarCount);
    }
    alignas(16) unsigned char phBuf[256];
    memset(phBuf, 0, sizeof(phBuf));
    if (safeCallHiddenSecond(rse + RVA_RSE_CC_PLAYHEAD, (const void *)cc, phBuf)) {
        ts.playheadOk = true;
        ts.phValid = (phBuf[0] != 0);
        memcpy(&ts.phBarIndex, phBuf + 0x04, 4);
        memcpy(&ts.phField08, phBuf + 0x08, 4);
        memcpy(&ts.phField0c, phBuf + 0x0c, 4);
        memcpy(&ts.phField10, phBuf + 0x10, 4);
        memcpy(&ts.phField14, phBuf + 0x14, 4);
        memcpy(&ts.phTick64, phBuf + 0x18, 8);
        memcpy(&ts.phField20, phBuf + 0x20, 4);
        memcpy(&ts.phTempoUnit, phBuf + 0x24, 4);
        memcpy(&ts.phFloat28, phBuf + 0x28, 4);
        memcpy(&ts.phFloat2c, phBuf + 0x2c, 4);
        safeCallVoid(rse + RVA_RSE_PLAYHEAD_DTOR, phBuf);
    }
    return ts;
}

static void appendTransportJson(std::string &o, const TransportState &ts)
{
    o += "{\"transport_available\":"; o += ts.available ? "true" : "false";
    if (!ts.available) {
        o += ",\"reason\":"; appendJsonString(o, ts.reason);
        o += "}";
        return;
    }
    o += ",\"is_playing\":"; if (ts.isPlayingOk) o += ts.isPlaying ? "true" : "false"; else o += "null";
    o += ",\"is_loop_enabled\":"; if (ts.isLoopOk) o += ts.isLoop ? "true" : "false"; else o += "null";
    o += ",\"is_counting_down\":"; if (ts.isCountingDownOk) o += ts.isCountingDown ? "true" : "false"; else o += "null";
    o += ",\"is_countdown_loop_enabled\":"; if (ts.isCountdownLoopOk) o += ts.isCountdownLoop ? "true" : "false"; else o += "null";
    o += ",\"metronome_enabled\":"; if (ts.metronomeEnabledOk) o += ts.metronomeEnabled ? "true" : "false"; else o += "null";
    o += ",\"metronome_volume\":"; if (ts.metronomeVolumeOk) o += std::to_string(ts.metronomeVolume); else o += "null";
    o += ",\"countdown_enabled\":"; if (ts.countdownEnabledOk) o += ts.countdownEnabled ? "true" : "false"; else o += "null";
    o += ",\"countdown_bar_count\":"; if (ts.countdownBarCountOk) o += std::to_string(ts.countdownBarCount); else o += "null";
    o += ",\"playhead\":{";
    o += "\"ok\":"; o += ts.playheadOk ? "true" : "false";
    if (ts.playheadOk) {
        o += ",\"valid\":"; o += ts.phValid ? "true" : "false";
        o += ",\"bar_index\":" + std::to_string(ts.phBarIndex);
        o += ",\"field_08\":" + std::to_string(ts.phField08);
        o += ",\"field_0c\":" + std::to_string(ts.phField0c);
        o += ",\"field_10\":" + std::to_string(ts.phField10);
        o += ",\"field_14\":" + std::to_string(ts.phField14);
        o += ",\"tick_i64\":" + std::to_string((long long)ts.phTick64);
        o += ",\"field_20\":" + std::to_string(ts.phField20);
        o += ",\"tempo_unit\":" + std::to_string(ts.phTempoUnit);
        o += ",\"float_28\":" + std::to_string(ts.phFloat28);
        o += ",\"float_2c\":" + std::to_string(ts.phFloat2c);
    }
    o += "}}";
}

static std::string getUiStateJson(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    std::string reqDoc = t.empty() ? std::string() : t[0];
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("ui_state", "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson("ui_state", "no_active_document", "no_current_document_view");
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (!reqDoc.empty() && reqDoc != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"ui_state\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, reqDoc); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("ui_state", "gpcore_missing", "GPCore.dll not loaded");

    bool dirtyOk = false;
    bool isDirty = readDocDirtyFlag(ci, dirtyOk);
    StylesheetSnap stylesheet;
    readStylesheetState(gb, ci.score, stylesheet);
    std::shared_ptr<Snapshot> snap = makeSnapshot();

    uintptr_t svc = 0;
    bool svcOk = safeCallPtr(gb + RVA_SCORE_VIEWS, (const void *)ci.score, svc) && svc >= 0x10000;
    uint32_t vCount = 0;
    uintptr_t activeView = 0;
    double zoomVal = 0.0; bool zoomOk = false;
    int32_t zoomPolRaw = -1; bool zoomPolOk = false;
    int32_t layoutRaw = -1; bool layoutOk = false;
    if (svcOk) {
        safeCallU32(gb + RVA_SVC_VIEWCOUNT, (const void *)svc, vCount);
        safeCallPtr(gb + RVA_SVC_ACTIVEVIEW, (const void *)svc, activeView);
        zoomOk = safeCallDouble(gb + RVA_SVC_ZOOM, (const void *)svc, zoomVal);
        zoomPolOk = safeCallI32(gb + RVA_SVC_ZOOMPOLICY, (const void *)svc, zoomPolRaw);
        layoutOk = safeCallI32(gb + RVA_SVC_LAYOUT, (const void *)svc, layoutRaw);
    }
    double focusFactor = 0.0; bool focusOk = false;
    uintptr_t prefs = 0;
    if (safeCallPtr(gb + RVA_SCORE_PREFERENCES, (const void *)ci.score, prefs) && prefs >= 0x10000) {
        focusOk = safeCopy(&focusFactor, (const void *)(prefs + 0x30), sizeof(double));
    }

    int activeIdx = -1;
    int32_t activeId = -1;
    std::string viewsJson = "[";
    if (svcOk && vCount <= 1024) {
        for (uint32_t i = 0; i < vCount; ++i) {
            if (i > 0) viewsJson += ",";
            uintptr_t sv = 0;
            bool svOk = safeCallPtrU32(gb + RVA_SVC_VIEW, (const void *)svc, i, sv) && sv >= 0x10000;
            int32_t vid = -1;
            uint32_t tvgCount = 0, visCount = 0;
            bool isMultiTrack = false;
            std::string vname;
            bool isActive = (svOk && activeView >= 0x10000 && sv == activeView);
            if (svOk) {
                safeCallI32(gb + RVA_SCOREVIEW_ID, (const void *)sv, vid);
                safeCallBool(gb + RVA_SCOREVIEW_ISMULTITRACK, (const void *)sv, isMultiTrack);
                uintptr_t namePtr = 0;
                if (safeCallPtr(gb + RVA_SCOREVIEW_NAME, (const void *)sv, namePtr) && namePtr >= 0x10000)
                    readMsvcString(namePtr, vname);
                safeCallU32(gb + RVA_SCOREVIEW_TVG_COUNT, (const void *)sv, tvgCount);
                safeCallU32(gb + RVA_SCOREVIEW_VISIBLE_TVG_CNT, (const void *)sv, visCount);
            }
            if (isActive) { activeIdx = (int)i; activeId = vid; }
            viewsJson += "{\"index\":" + std::to_string(i);
            viewsJson += ",\"id\":" + std::to_string(vid);
            viewsJson += ",\"name\":"; appendJsonString(viewsJson, vname);
            viewsJson += ",\"is_multi_track\":"; viewsJson += isMultiTrack ? "true" : "false";
            viewsJson += ",\"gpsv_file\":";
            if (vid >= 0) appendJsonString(viewsJson, "Content/ScoreViews/" + std::to_string(vid) + ".gpsv");
            else viewsJson += "null";
            viewsJson += ",\"is_active\":"; viewsJson += isActive ? "true" : "false";
            viewsJson += ",\"track_view_group_count\":" + std::to_string(tvgCount);
            viewsJson += ",\"visible_count\":" + std::to_string(visCount);
            viewsJson += ",\"tracks\":[";
            if (svOk && tvgCount <= 512) {
                for (uint32_t g = 0; g < tvgCount; ++g) {
                    if (g > 0) viewsJson += ",";
                    uintptr_t tvg = 0;
                    bool vis = false;
                    uint32_t trIdx = g;
                    bool tvOk = safeCallPtrU32(gb + RVA_SCOREVIEW_TVG, (const void *)sv, g, tvg) &&
                                tvg >= 0x10000 &&
                                safeCallBool(gb + RVA_TVG_ISVISIBLE, (const void *)tvg, vis);
                    if (tvOk) safeCallU32(gb + RVA_TVG_TRACKINDEX, (const void *)tvg, trIdx);
                    viewsJson += "{\"group_index\":" + std::to_string(g);
                    viewsJson += ",\"track\":" + std::to_string(trIdx);
                    viewsJson += ",\"visible\":";
                    if (tvOk) viewsJson += vis ? "true" : "false"; else viewsJson += "null";
                    viewsJson += "}";
                }
            }
            viewsJson += "]}";
        }
    }
    viewsJson += "]";

    std::string tracksJson = "[";
    if (snap && snap->ok) {
        for (size_t i = 0; i < snap->tracks.size(); ++i) {
            if (i > 0) tracksJson += ",";
            uintptr_t tp = (uintptr_t)snap->tracks[i].rawPtr;
            int32_t pbRaw = -1;
            bool pbOk = (tp >= 0x10000) && safeCallI32(gb + RVA_TRACKBASE_PLAYBACKSTATE, (const void *)tp, pbRaw);
            tracksJson += "{\"track\":" + std::to_string(i);
            tracksJson += ",\"name\":"; appendJsonString(tracksJson, snap->tracks[i].name);
            tracksJson += ",\"playback_state\":";
            if (pbOk) appendJsonString(tracksJson, playbackStateName(pbRaw)); else tracksJson += "null";
            tracksJson += ",\"playback_state_raw\":";
            if (pbOk) tracksJson += std::to_string(pbRaw); else tracksJson += "null";
            tracksJson += "}";
        }
    }
    tracksJson += "]";

    TransportState ts = readTransportState();

    std::string o = "{\"ok\":true,\"cmd\":\"ui_state\",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"revision\":";
    if (snap && snap->ok) appendJsonString(o, snap->revision); else o += "null";
    o += ",\"isDirty\":"; o += isDirty ? "true" : "false";
    o += ",\"isDirtyOk\":"; o += dirtyOk ? "true" : "false";
    o += ",\"stylesheet\":"; appendStylesheetJson(o, stylesheet);
    o += ",\"view_count\":" + std::to_string(vCount);
    o += ",\"active_view_index\":" + std::to_string(activeIdx);
    o += ",\"active_view_id\":" + std::to_string(activeId);
    o += ",\"zoom\":"; if (zoomOk) o += std::to_string(zoomVal); else o += "null";
    o += ",\"zoom_policy\":";
    if (zoomPolOk) appendJsonString(o, readZoomPolicyString(gb, zoomPolRaw)); else o += "null";
    o += ",\"zoom_policy_raw\":"; if (zoomPolOk) o += std::to_string(zoomPolRaw); else o += "null";
    o += ",\"layout\":";
    if (layoutOk) appendJsonString(o, layoutEnumName(layoutRaw)); else o += "null";
    o += ",\"layout_raw\":"; if (layoutOk) o += std::to_string(layoutRaw); else o += "null";
    o += ",\"focus_factor\":"; if (focusOk) o += std::to_string(focusFactor); else o += "null";
    o += ",\"views\":" + viewsJson;
    o += ",\"tracks\":" + tracksJson;
    o += ",\"transport\":"; appendTransportJson(o, ts);
    o += ",\"note\":\"Read-only UI state: ScoreViewCollection (views/visibility/zoom/layout; does NOT use isTrackVisibleInMultiTrack), TrackBase::playbackState, GPDocumentPreferences::focus_factor (read-only), and GPRSE ConductorController transport\"}";
    return o;
}

static std::string setTrackVisibilityJson(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() < 4 || t.size() > 5)
        return errorJson("set_track_visibility", "invalid_argument",
                         "usage: set_track_visibility <doc> <track> <0|1> <active_view|all_views|view_index> [view_index]");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("set_track_visibility", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"set_track_visibility\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    int track = -1, visInt = -1;
    if (!parseExactInt(t[1], track) || track < 0)
        return errorJson("set_track_visibility", "invalid_track", "track index must be >= 0");
    if (!parseExactInt(t[2], visInt) || (visInt != 0 && visInt != 1))
        return errorJson("set_track_visibility", "invalid_visible", "visible must be 0 or 1");
    bool wantVis = (visInt != 0);
    std::string scope = lowerCopy(t[3]);
    int reqViewIdx = -1;
    if (scope == "view_index") {
        if (t.size() != 5 || !parseExactInt(t[4], reqViewIdx) || reqViewIdx < 0)
            return errorJson("set_track_visibility", "invalid_view_index", "scope=view_index requires non-negative view_index");
    } else if (scope != "active_view" && scope != "all_views") {
        return errorJson("set_track_visibility", "invalid_scope", "scope must be active_view, all_views, or view_index");
    }
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("set_track_visibility", "gpcore_missing", "GPCore.dll not loaded");

    uintptr_t svc = 0;
    if (!safeCallPtr(gb + RVA_SCORE_VIEWS, (const void *)ci.score, svc) || svc < 0x10000)
        return errorJson("set_track_visibility", "views_unavailable", "Score::views() failed");
    uint32_t vCount = 0;
    if (!safeCallU32(gb + RVA_SVC_VIEWCOUNT, (const void *)svc, vCount) || vCount == 0 || vCount > 1024)
        return errorJson("set_track_visibility", "views_empty", "no ScoreViews found");
    uintptr_t activeView = 0;
    safeCallPtr(gb + RVA_SVC_ACTIVEVIEW, (const void *)svc, activeView);

    std::vector<uint32_t> targets;
    if (scope == "all_views") {
        for (uint32_t i = 0; i < vCount; ++i) targets.push_back(i);
    } else if (scope == "view_index") {
        if ((uint32_t)reqViewIdx >= vCount)
            return errorJson("set_track_visibility", "view_index_out_of_range", "view_index >= viewCount");
        targets.push_back((uint32_t)reqViewIdx);
    } else {
        for (uint32_t i = 0; i < vCount; ++i) {
            uintptr_t sv = 0;
            if (safeCallPtrU32(gb + RVA_SVC_VIEW, (const void *)svc, i, sv) && sv == activeView && sv >= 0x10000) {
                targets.push_back(i);
                break;
            }
        }
        if (targets.empty())
            return errorJson("set_track_visibility", "active_view_not_found", "activeView not matched in ScoreViewCollection");
    }

    // Pre-validate every target view before any write (fail-closed).
    // Note: Single-track ScoreViews only contain TrackViewGroup(s) for their own track(s),
    // so we resolve by TrackViewGroup::trackIndex() (0x3E19F0), not by assuming group index == track index.
    struct ViewTarget {
        uint32_t idx = 0;
        int32_t id = -1;
        bool isActive = false;
        uint32_t groupIdx = 0;
        uintptr_t tvg = 0;
        bool before = false;
        bool after = false;
    };
    std::vector<ViewTarget> vts;
    uint32_t skippedViewsWithoutTrack = 0;
    for (uint32_t vi : targets) {
        uintptr_t sv = 0;
        if (!safeCallPtrU32(gb + RVA_SVC_VIEW, (const void *)svc, vi, sv) || sv < 0x10000)
            return errorJson("set_track_visibility", "view_unavailable", "ScoreViewCollection::view failed");
        uint32_t tvgCount = 0;
        if (!safeCallU32(gb + RVA_SCOREVIEW_TVG_COUNT, (const void *)sv, tvgCount) || tvgCount > 512)
            return errorJson("set_track_visibility", "tvg_count_failed", "ScoreView::trackViewGroupCount failed");
        uintptr_t foundTvg = 0;
        uint32_t foundGroupIdx = 0;
        for (uint32_t g = 0; g < tvgCount; ++g) {
            uintptr_t cand = 0;
            uint32_t trIdx = 0xFFFFFFFFu;
            if (safeCallPtrU32(gb + RVA_SCOREVIEW_TVG, (const void *)sv, g, cand) &&
                cand >= 0x10000 &&
                safeCallU32(gb + RVA_TVG_TRACKINDEX, (const void *)cand, trIdx) &&
                trIdx == (uint32_t)track) {
                foundTvg = cand;
                foundGroupIdx = g;
                break;
            }
        }
        if (!foundTvg) {
            if (scope == "all_views") {
                ++skippedViewsWithoutTrack;
                continue;
            }
            return errorJson("set_track_visibility", "track_not_in_view",
                             "target ScoreView does not contain a TrackViewGroup for this track");
        }
        ViewTarget vt;
        vt.idx = vi;
        safeCallI32(gb + RVA_SCOREVIEW_ID, (const void *)sv, vt.id);
        vt.isActive = (activeView >= 0x10000 && sv == activeView);
        vt.groupIdx = foundGroupIdx;
        vt.tvg = foundTvg;
        if (!safeCallBool(gb + RVA_TVG_ISVISIBLE, (const void *)foundTvg, vt.before))
            return errorJson("set_track_visibility", "read_failed", "TrackViewGroup::isVisible failed");
        vts.push_back(vt);
    }
    if (vts.empty())
        return errorJson("set_track_visibility", "track_index_out_of_range",
                         "no ScoreView contains a TrackViewGroup for this track");

    bool dirtyBeforeOk = false;
    bool dirtyBefore = readDocDirtyFlag(ci, dirtyBeforeOk);

    bool anyChanged = false;
    bool allApplied = true;
    for (auto &vt : vts) {
        if (!safeCallVoidBool(gb + RVA_TVG_SETVISIBLE, (void *)vt.tvg, wantVis))
            return errorJson("set_track_visibility", "set_visible_seh", "TrackViewGroup::setVisible SEH");
        if (!safeCallBool(gb + RVA_TVG_ISVISIBLE, (const void *)vt.tvg, vt.after))
            allApplied = false;
        if (vt.after != wantVis) allApplied = false;
        if (vt.before != vt.after) anyChanged = true;
    }

    bool dirtyAfterOk = false;
    bool dirtyAfter = readDocDirtyFlag(ci, dirtyAfterOk);

    std::string o = "{\"ok\":"; o += allApplied ? "true" : "false";
    o += ",\"cmd\":\"set_track_visibility\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track);
    o += ",\"requested_visible\":"; o += wantVis ? "true" : "false";
    o += ",\"scope\":"; appendJsonString(o, scope);
    o += ",\"views\":[";
    for (size_t i = 0; i < vts.size(); ++i) {
        if (i > 0) o += ",";
        o += "{\"view_index\":" + std::to_string(vts[i].idx);
        o += ",\"view_id\":" + std::to_string(vts[i].id);
        o += ",\"group_index\":" + std::to_string(vts[i].groupIdx);
        o += ",\"is_active\":"; o += vts[i].isActive ? "true" : "false";
        o += ",\"before\":"; o += vts[i].before ? "true" : "false";
        o += ",\"after\":"; o += vts[i].after ? "true" : "false";
        o += ",\"changed\":"; o += (vts[i].before != vts[i].after) ? "true" : "false";
        o += "}";
    }
    o += "],\"skipped_views_without_track\":" + std::to_string(skippedViewsWithoutTrack);
    o += ",\"any_changed\":"; o += anyChanged ? "true" : "false";
    o += ",\"undoable\":false,\"persists_on_save\":true,\"storage\":\"ScoreViews/*.gpsv\",\"rev3_changed\":false";
    o += ",\"dirty_before\":"; o += dirtyBefore ? "true" : "false";
    o += ",\"dirty_after\":"; o += dirtyAfter ? "true" : "false";
    if (!allApplied) o += ",\"error\":\"visibility_not_applied\"";
    o += ",\"note\":\"TrackViewGroup::setVisible 0x3E1890; direct setter without CommandStack/signal/auto-dirty; use gp8_save(force=true) when dirty_after is false\"}";
    return o;
}

static std::string setTrackPlaybackStateJson(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() != 3)
        return errorJson("set_track_playback_state", "invalid_argument",
                         "usage: set_track_playback_state <doc> <track> <Default|Solo|Mute>");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("set_track_playback_state", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"set_track_playback_state\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    int track = -1;
    if (!parseExactInt(t[1], track) || track < 0)
        return errorJson("set_track_playback_state", "invalid_track", "track must be >= 0");
    int32_t wantRaw = -1;
    if (!parsePlaybackStateName(t[2], wantRaw))
        return errorJson("set_track_playback_state", "invalid_state", "state must be Default, Solo, or Mute");
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("set_track_playback_state", "gpcore_missing", "GPCore.dll not loaded");

    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap || !snap->ok || (size_t)track >= snap->tracks.size())
        return errorJson("set_track_playback_state", "track_index_out_of_range", "track not found");
    uintptr_t trackPtr = (uintptr_t)snap->tracks[(size_t)track].rawPtr;
    if (trackPtr < 0x10000)
        return errorJson("set_track_playback_state", "track_unavailable", "track pointer unavailable");

    bool dirtyBeforeOk = false;
    bool dirtyBefore = readDocDirtyFlag(ci, dirtyBeforeOk);
    int32_t beforeRaw = -1;
    if (!safeCallI32(gb + RVA_TRACKBASE_PLAYBACKSTATE, (const void *)trackPtr, beforeRaw))
        return errorJson("set_track_playback_state", "read_failed", "TrackBase::playbackState failed");

    if (!safeCallVoidPtrI32(gb + RVA_SCORE_SET_TRACK_PLAYBACK, (void *)ci.score, (void *)trackPtr, wantRaw))
        return errorJson("set_track_playback_state", "set_playback_state_seh", "Score::setTrackPlaybackState SEH");

    int32_t afterRaw = -1;
    bool afterOk = safeCallI32(gb + RVA_TRACKBASE_PLAYBACKSTATE, (const void *)trackPtr, afterRaw);
    bool dirtyAfterOk = false;
    bool dirtyAfter = readDocDirtyFlag(ci, dirtyAfterOk);
    bool applied = afterOk && (afterRaw == wantRaw);

    std::string o = "{\"ok\":"; o += applied ? "true" : "false";
    o += ",\"cmd\":\"set_track_playback_state\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track);
    o += ",\"previous_value\":"; appendJsonString(o, playbackStateName(beforeRaw));
    o += ",\"value\":"; appendJsonString(o, afterOk ? playbackStateName(afterRaw) : std::string("unknown"));
    o += ",\"previous_raw\":" + std::to_string(beforeRaw);
    o += ",\"value_raw\":" + std::to_string(afterRaw);
    o += ",\"changed\":"; o += (afterOk && beforeRaw != afterRaw) ? "true" : "false";
    o += ",\"undoable\":false,\"persists_on_save\":true,\"storage\":\"score.gpif:<PlaybackState>\",\"rev3_changed\":false";
    o += ",\"dirty_before\":"; o += dirtyBefore ? "true" : "false";
    o += ",\"dirty_after\":"; o += dirtyAfter ? "true" : "false";
    if (!applied) o += ",\"error\":\"playback_state_not_applied\"";
    o += ",\"note\":\"Score::setTrackPlaybackState 0x386410; direct setter + evt::TrackPlayback (no CommandStack)\"}";
    return o;
}

static std::string setViewZoomJson(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() != 3)
        return errorJson("set_view_zoom", "invalid_argument",
                         "usage: set_view_zoom <doc> <zoom|-> <zoom_policy|->");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("set_view_zoom", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"set_view_zoom\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    bool hasZoom = (t[1] != "-");
    bool hasPolicy = (t[2] != "-");
    if (!hasZoom && !hasPolicy)
        return errorJson("set_view_zoom", "invalid_argument", "at least one of zoom or zoom_policy must be specified");
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("set_view_zoom", "gpcore_missing", "GPCore.dll not loaded");

    double wantZoom = 0.0;
    if (hasZoom) {
        char *ep = nullptr;
        wantZoom = strtod(t[1].c_str(), &ep);
        if (!ep || *ep != '\0' || wantZoom < 0.1 || wantZoom > 10.0)
            return errorJson("set_view_zoom", "invalid_zoom", "zoom must be a number in 0.1..10.0");
    }
    int32_t wantPolRaw = -1;
    std::string wantPolName;
    if (hasPolicy && !parseZoomPolicyArg(gb, t[2], wantPolRaw, wantPolName))
        return errorJson("set_view_zoom", "invalid_zoom_policy", "zoom_policy must be a valid ZoomPolicy name (e.g. Value/FitWidth/FitHeight/FitPage) or integer 0..3");

    uintptr_t svc = 0;
    if (!safeCallPtr(gb + RVA_SCORE_VIEWS, (const void *)ci.score, svc) || svc < 0x10000)
        return errorJson("set_view_zoom", "views_unavailable", "Score::views() failed");

    bool dirtyBeforeOk = false;
    bool dirtyBefore = readDocDirtyFlag(ci, dirtyBeforeOk);
    double prevZoom = 0.0; int32_t prevPolRaw = -1;
    if (!safeCallDouble(gb + RVA_SVC_ZOOM, (const void *)svc, prevZoom) ||
        !safeCallI32(gb + RVA_SVC_ZOOMPOLICY, (const void *)svc, prevPolRaw))
        return errorJson("set_view_zoom", "read_failed", "ScoreViewCollection::zoom/zoomPolicy read failed");
    std::string prevPolName = readZoomPolicyString(gb, prevPolRaw);

    if (hasPolicy) {
        if (!safeCallVoidI32(gb + RVA_SVC_SETZOOMPOLICY, (void *)svc, wantPolRaw))
            return errorJson("set_view_zoom", "set_zoom_policy_seh", "ScoreViewCollection::setZoomPolicy SEH");
    }
    if (hasZoom) {
        if (!safeCallVoidDouble(gb + RVA_SVC_SETZOOM, (void *)svc, wantZoom))
            return errorJson("set_view_zoom", "set_zoom_seh", "ScoreViewCollection::setZoom SEH");
    }

    double afterZoom = prevZoom; int32_t afterPolRaw = prevPolRaw;
    bool afterOk = safeCallDouble(gb + RVA_SVC_ZOOM, (const void *)svc, afterZoom) &&
                   safeCallI32(gb + RVA_SVC_ZOOMPOLICY, (const void *)svc, afterPolRaw);
    std::string afterPolName = readZoomPolicyString(gb, afterPolRaw);
    bool dirtyAfterOk = false;
    bool dirtyAfter = readDocDirtyFlag(ci, dirtyAfterOk);

    std::string o = "{\"ok\":"; o += afterOk ? "true" : "false";
    o += ",\"cmd\":\"set_view_zoom\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"previous_value\":{\"zoom\":" + std::to_string(prevZoom) + ",\"zoom_policy\":";
    appendJsonString(o, prevPolName);
    o += ",\"zoom_policy_raw\":" + std::to_string(prevPolRaw) + "}";
    o += ",\"value\":{\"zoom\":" + std::to_string(afterZoom) + ",\"zoom_policy\":";
    appendJsonString(o, afterPolName);
    o += ",\"zoom_policy_raw\":" + std::to_string(afterPolRaw) + "}";
    o += ",\"undoable\":false,\"persists_on_save\":true,\"storage\":\"score.gpif:<ScoreZoom>\",\"rev3_changed\":false";
    o += ",\"dirty_before\":"; o += dirtyBefore ? "true" : "false";
    o += ",\"dirty_after\":"; o += dirtyAfter ? "true" : "false";
    o += ",\"note\":\"ScoreViewCollection::setZoom 0x3E0450 / setZoomPolicy 0x3E04C0; layout/focus remain read-only in ui_state\"}";
    return o;
}

static std::string transportControlJson(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() < 2)
        return errorJson("transport_control", "invalid_argument",
                         "usage: transport_control <doc> <play|stop|seek|set_loop|set_metronome|set_metronome_volume|set_countdown> [args...]");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("transport_control", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"transport_control\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    std::string action = lowerCopy(t[1]);
    uintptr_t cc = 0, rse = 0;
    std::string reason;
    if (!resolveConductorController(cc, rse, reason)) {
        std::string o = "{\"ok\":false,\"cmd\":\"transport_control\",\"error\":\"transport_unavailable\",\"reason\":";
        appendJsonString(o, reason); o += ",\"documentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }

    bool dirtyBeforeOk = false;
    bool dirtyBefore = readDocDirtyFlag(ci, dirtyBeforeOk);
    TransportState beforeTs = readTransportState();
    bool callOk = false;

    if (action == "play") {
        callOk = safeCallVoid(rse + RVA_RSE_CC_PLAY, (void *)cc);
    } else if (action == "stop") {
        callOk = safeCallVoid(rse + RVA_RSE_CC_STOP, (void *)cc);
    } else if (action == "seek") {
        // seek <bar|-> <pos>
        if (t.size() != 4)
            return errorJson("transport_control", "invalid_argument", "seek requires <bar_1based|-> <pos>");
        int pos = 0;
        if (!parseExactInt(t[3], pos) || pos < 0)
            return errorJson("transport_control", "invalid_position", "position must be integer >= 0");
        if (t[2] == "-") {
            callOk = safeCallVoidI32(rse + RVA_RSE_CC_SEEK_INT, (void *)cc, (int32_t)pos);
        } else {
            int bar1 = 0;
            if (!parseExactInt(t[2], bar1) || bar1 < 1)
                return errorJson("transport_control", "invalid_bar", "bar must be 1-based integer >= 1");
            callOk = safeCallVoidU32I32(rse + RVA_RSE_CC_SEEK_BAR_INT, (void *)cc, (uint32_t)(bar1 - 1), (int32_t)pos);
        }
    } else if (action == "set_loop") {
        int en = -1;
        if (t.size() != 3 || !parseExactInt(t[2], en) || (en != 0 && en != 1))
            return errorJson("transport_control", "invalid_argument", "set_loop requires 0 or 1");
        callOk = safeCallVoidBool(rse + RVA_RSE_CC_SETLOOP, (void *)cc, en != 0);
    } else if (action == "set_metronome") {
        int en = -1;
        if (t.size() != 3 || !parseExactInt(t[2], en) || (en != 0 && en != 1))
            return errorJson("transport_control", "invalid_argument", "set_metronome requires 0 or 1");
        callOk = safeCallVoidBool(rse + RVA_RSE_CC_SETMETRONOME, (void *)cc, en != 0);
    } else if (action == "set_metronome_volume") {
        if (t.size() != 3)
            return errorJson("transport_control", "invalid_argument", "set_metronome_volume requires float 0..1");
        char *ep = nullptr;
        double vol = strtod(t[2].c_str(), &ep);
        if (!ep || *ep != '\0' || vol < 0.0 || vol > 1.0)
            return errorJson("transport_control", "invalid_volume", "metronome volume must be in 0..1");
        callOk = safeCallVoidFloat(rse + RVA_RSE_CC_SETMETRONOMEVOL, (void *)cc, (float)vol);
    } else if (action == "set_countdown") {
        // set_countdown <enabled:0|1|-> <bars:1..8|-> <loop:0|1|->
        if (t.size() != 5)
            return errorJson("transport_control", "invalid_argument", "set_countdown requires <0|1|-> <bars|-> <loop:0|1|->");
        bool anyArg = false;
        callOk = true;
        if (t[2] != "-") {
            int en = -1;
            if (!parseExactInt(t[2], en) || (en != 0 && en != 1))
                return errorJson("transport_control", "invalid_argument", "countdown enabled must be 0 or 1");
            anyArg = true;
            callOk = callOk && safeCallVoidBool(rse + RVA_RSE_CC_SETCOUNTDOWN, (void *)cc, en != 0);
        }
        if (t[3] != "-") {
            int bars = 0;
            if (!parseExactInt(t[3], bars) || bars < 1 || bars > 8)
                return errorJson("transport_control", "invalid_countdown_bars", "countdown_bars must be 1..8");
            anyArg = true;
            callOk = callOk && safeCallVoidU32(rse + RVA_RSE_CC_SETCOUNTDOWNBARS, (void *)cc, (uint32_t)bars);
        }
        if (t[4] != "-") {
            int cl = -1;
            if (!parseExactInt(t[4], cl) || (cl != 0 && cl != 1))
                return errorJson("transport_control", "invalid_argument", "countdown_loop must be 0 or 1");
            anyArg = true;
            callOk = callOk && safeCallVoidBool(rse + RVA_RSE_CC_SETCOUNTDOWNLOOP, (void *)cc, cl != 0);
        }
        if (!anyArg)
            return errorJson("transport_control", "invalid_argument", "set_countdown requires at least one parameter");
    } else {
        return errorJson("transport_control", "invalid_action",
                         "action must be play, stop, seek, set_loop, set_metronome, set_metronome_volume, or set_countdown");
    }

    TransportState afterTs = readTransportState();
    bool dirtyAfterOk = false;
    bool dirtyAfter = readDocDirtyFlag(ci, dirtyAfterOk);

    std::string o = "{\"ok\":"; o += callOk ? "true" : "false";
    o += ",\"cmd\":\"transport_control\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"action\":"; appendJsonString(o, action);
    o += ",\"before\":"; appendTransportJson(o, beforeTs);
    o += ",\"after\":"; appendTransportJson(o, afterTs);
    o += ",\"undoable\":false,\"persists_on_save\":false";
    o += ",\"storage\":\"runtime_session (note: UI actions for loop/metronome/countdown may also sync HKCU registry widgets/transportBar and widgets/metronome)\"";
    o += ",\"rev3_changed\":false";
    o += ",\"dirty_before\":"; o += dirtyBefore ? "true" : "false";
    o += ",\"dirty_after\":"; o += dirtyAfter ? "true" : "false";
    if (!callOk) o += ",\"error\":\"transport_call_seh\"";
    o += ",\"note\":\"GPRSE ConductorController runtime transport control; setTrackAudioEngineStateAsync is intentionally never exposed\"}";
    return o;
}

