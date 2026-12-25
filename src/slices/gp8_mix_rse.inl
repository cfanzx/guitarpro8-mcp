// Extracted verbatim from Gp8HandM25.cpp: track meta/mix, channel strip,
// effect parameters, master volume/pan, effect bypass (RSE mix path).
static std::string setTrackMetaJson(const std::string &arg)
{
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 9)
        return errorJson("track_meta", "invalid_argument", "usage: track_meta <doc> <track> <name_hex|-> <short_hex|-> <color_rrggbb|-> <icon|-> <midi|-> <volume|-> <pan|->");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("track_meta", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"track_meta\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    int track = -1;
    if (!parseExactInt(t[1], track) || track < 0)
        return errorJson("track_meta", "invalid_track", "track index must be >=0");
    auto unhex = [](const std::string &h, std::string &out) -> bool {
        out.clear();
        if (h == "-") return true;
        if (h.size() % 2) return false;
        for (size_t z = 0; z < h.size(); z += 2) {
            auto hv = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hv(h[z]), lo = hv(h[z + 1]);
            if (hi < 0 || lo < 0) return false;
            out.push_back((char)((hi << 4) | lo));
        }
        return true;
    };
    std::string name, shortName;
    if (!unhex(t[2], name) || !unhex(t[3], shortName))
        return errorJson("track_meta", "invalid_hex", "name/short must be hex or '-'");
    std::string colorBytes;
    bool hasColor = (t[4] != "-");
    if (hasColor && (!unhex(t[4], colorBytes) || colorBytes.size() != 3))
        return errorJson("track_meta", "invalid_color", "color must be 6 hex digits RRGGBB or '-'");
    int iconId = 0; bool hasIcon = (t[5] != "-");
    if (hasIcon && (!parseExactInt(t[5], iconId) || iconId < 0 || iconId > 10000))
        return errorJson("track_meta", "invalid_icon", "icon must be integer 0..10000 or '-'");
    int midiPort = -1, midiPrimary = -1, midiSecondary = -1, midiForce = -1;
    if (t[6] != "-") {
        std::vector<std::string> mf = splitBy(t[6], ',');
        if (mf.size() != 4) return errorJson("track_meta", "invalid_midi", "midi must be port,primary,secondary,force with '-' for unchanged");
        auto parseOpt = [](const std::string &s, int &v) -> bool {
            if (s == "-") return true;
            if (!parseExactInt(s, v)) return false;
            // "-" is the only "unchanged" sentinel. An explicit negative
            // number (e.g. -1) must be rejected, not treated as unchanged.
            return v >= 0;
        };
        if (!parseOpt(mf[0], midiPort) || !parseOpt(mf[1], midiPrimary) ||
            !parseOpt(mf[2], midiSecondary) || !parseOpt(mf[3], midiForce))
            return errorJson("track_meta", "invalid_midi", "midi fields must be integers or '-'");
        if ((midiPort >= 0 && (midiPort < 0 || midiPort > 3)) || (midiPrimary >= 0 && (midiPrimary < 0 || midiPrimary > 15)) ||
            (midiSecondary >= 0 && (midiSecondary < 0 || midiSecondary > 15)) ||
            (midiForce >= 0 && midiForce > 1))
            return errorJson("track_meta", "invalid_midi", "port 0..3, primary/secondary 0..15, force 0/1");
    }
    bool hasMidi = (t[6] != "-");
    if (hasMidi && (midiPort > 3))
        return errorJson("track_meta", "invalid_midi_port", "GP8 MIDI port must be 0..3 (port 4/5 crashed GP8 in isolated tests)");
    bool hasVolume = (t[7] != "-"), hasPan = (t[8] != "-");
    double volume = 0.0, pan = 0.0;
    if (hasVolume) volume = strtod(t[7].c_str(), nullptr);
    if (hasPan) pan = strtod(t[8].c_str(), nullptr);
    if (hasVolume && (volume < -100.0 || volume > 100.0)) return errorJson("track_meta", "invalid_volume", "volume out of range");
    if (hasPan && (pan < -100.0 || pan > 100.0)) return errorJson("track_meta", "invalid_pan", "pan out of range");
    std::shared_ptr<Snapshot> before = makeSnapshot();
    if (!before || !before->ok)
        return errorJson("track_meta", "pre_snapshot_failed", before ? before->error : "null");
    if ((size_t)track >= before->tracks.size())
        return errorJson("track_meta", "track_index_out_of_range", "track not found");
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("track_meta", "gpcore_missing", "GPCore.dll not loaded");
    uintptr_t trackPtr = (uintptr_t)before->tracks[(size_t)track].rawPtr;
    if (!trackPtr)
        return errorJson("track_meta", "track_unavailable", "track pointer unavailable");
    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("track_meta", "write_ctx_failed", werr);
    try {
        bool any = !name.empty() || !shortName.empty() || hasColor || hasIcon || hasMidi || hasVolume || hasPan;
        if (any) wrBeginMacro(w);
        if (!name.empty())
            ((void (__cdecl *)(void *, void *, const std::string *))(w.gpcoreBase + 0x20EDC0))(
                w.score, (void *)trackPtr, &name);
        if (!shortName.empty())
            ((void (__cdecl *)(void *, void *, const std::string *))(w.gpcoreBase + 0x211380))(
                w.score, (void *)trackPtr, &shortName);
        if (hasColor) {
            unsigned char rgb[3] = {(unsigned char)colorBytes[0], (unsigned char)colorBytes[1], (unsigned char)colorBytes[2]};
            ((void (__cdecl *)(void *, void *, const void *))(w.gpcoreBase + 0x209600))(
                w.score, (void *)trackPtr, (const void *)rgb);
        }
        if (hasIcon)
            ((void (__cdecl *)(void *, void *, int))(w.gpcoreBase + 0x20B040))(
                w.score, (void *)trackPtr, iconId);
        if (hasMidi) {
            uintptr_t mp = 0;
            if (!safeCallPtr(w.gpcoreBase + 0x33BCD0, (void *)trackPtr, mp) || mp < 0x10000)
                throw std::runtime_error("midi_settings_unavailable");
            // Deep copy via MIDISettings copy ctor (0x39FB00) on the heap: the
            // command path retains/references the MIDISettings object after
            // this call; a stack buffer caused GP8 to exit after track_meta.
            // Small intentional leak; one 16-byte object per MIDI metadata edit.
            unsigned char *mbuf = new unsigned char[16];
            ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + 0x39FB00))(
                (void *)mbuf, (const void *)mp);
            if (midiPort >= 0)
                ((void (__cdecl *)(void *, int))(w.gpcoreBase + 0x39FD10))((void *)mbuf, midiPort);
            if (midiPrimary >= 0)
                ((void (__cdecl *)(void *, int))(w.gpcoreBase + 0x39FD20))((void *)mbuf, midiPrimary);
            if (midiSecondary >= 0)
                ((void (__cdecl *)(void *, int))(w.gpcoreBase + 0x39FD30))((void *)mbuf, midiSecondary);
            if (midiForce >= 0)
                ((void (__cdecl *)(void *, bool))(w.gpcoreBase + 0x39FD00))((void *)mbuf, midiForce != 0);
            ((void (__cdecl *)(void *, void *, const void *))(w.gpcoreBase + 0x20C920))(
                w.score, (void *)trackPtr, (const void *)mbuf);
        }
        if (hasVolume)
            ((void (__cdecl *)(void *, void *, unsigned, float))(w.gpcoreBase + 0x206A10))(
                w.score, (void *)trackPtr, 0xCu, (float)volume);
        if (hasPan)
            ((void (__cdecl *)(void *, void *, unsigned, float))(w.gpcoreBase + 0x206A10))(
                w.score, (void *)trackPtr, 0xBu, (float)pan);
        if (any) wrEndMacro(w, true, true);
    } catch (...) {
        return errorJson("track_meta", "track_meta_exception", "setTrackName/ShortName/Color/Icon/ChannelStrip threw");
    }
    std::shared_ptr<Snapshot> after = makeSnapshot();
    bool nameOk = after && after->ok && (size_t)track < after->tracks.size() &&
                  (name.empty() || after->tracks[(size_t)track].name == name);
    std::string o = "{\"ok\":"; o += nameOk ? "true" : "false";
    o += ",\"cmd\":\"track_meta\",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track);
    o += ",\"name\":"; appendJsonString(o, name);
    o += ",\"shortNameApplied\":"; o += (!shortName.empty()) ? "true" : "false";
    o += ",\"nameReadback\":"; appendJsonString(o, (after && after->ok && (size_t)track < after->tracks.size()) ? after->tracks[(size_t)track].name : std::string());
    o += ",\"shortNameReadback\":"; appendJsonString(o, (after && after->ok && (size_t)track < after->tracks.size()) ? after->tracks[(size_t)track].shortName : std::string());
    o += ",\"undoStepsAdded\":"; o += (!name.empty() || !shortName.empty() || hasColor || hasIcon || hasMidi || hasVolume || hasPan) ? "1" : "0";
    if (after && after->ok && (size_t)track < after->tracks.size()) {
        const TrackMeta &am = after->tracks[(size_t)track];
        o += ",\"colorReadback\":{\"r\":" + std::to_string((int)am.colorR) + ",\"g\":" + std::to_string((int)am.colorG) + ",\"b\":" + std::to_string((int)am.colorB) + "}";
        o += ",\"iconReadback\":" + std::to_string(am.iconId);
        o += ",\"volumeReadback\":" + std::to_string(am.volume);
        o += ",\"panReadback\":" + std::to_string(am.pan);
    }
    if (!nameOk) o += ",\"error\":\"track_name_readback_mismatch\"";
    o += ",\"note\":\"commandized: Name 0x20EDC0, ShortName 0x211380, Color 0x209600, Icon 0x20B040, ChannelStrip volume/pan 0x206A10 (0xc/0xb), one macro undo; MIDI settings readback only, hide/playback/trim/createTrack not implemented\"}";
    return o;
}

static bool getEffectState(uintptr_t gb, uintptr_t score, bool master, uintptr_t trackPtr,
                           unsigned sound, unsigned effect, bool &bypass, std::string &id,
                           uintptr_t *effOut);

static std::string setChannelStripParamJson(const std::string &arg)
{
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 4) return errorJson("channelstrip_param", "invalid_argument", "usage: channelstrip_param <doc> <track> <index 0..15> <value>");
    ChainInfo ci; if (!resolveChain(ci)) return errorJson("channelstrip_param", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) return errorJson("channelstrip_param", "document_id_mismatch", "document id mismatch");
    int track = -1, index = -1;
    if (!parseExactInt(t[1], track) || track < 0) return errorJson("channelstrip_param", "invalid_track", "track must be >=0");
    if (!parseExactInt(t[2], index) || index < 0 || index > 15) return errorJson("channelstrip_param", "invalid_index", "ChannelStrip index must be 0..15");
    double value = strtod(t[3].c_str(), nullptr);
    if (value < 0.0 || value > 1.0) return errorJson("channelstrip_param", "invalid_value", "value must be 0..1");
    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap || !snap->ok || (size_t)track >= snap->tracks.size()) return errorJson("channelstrip_param", "invalid_track", "track not found");
    uintptr_t trackPtr = (uintptr_t)snap->tracks[(size_t)track].rawPtr;
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (!gb || !trackPtr) return errorJson("channelstrip_param", "gpcore_missing", "GPCore missing");
    uintptr_t cs = 0;
    if (!safeCallPtr(gb + 0x33E4E0, (const void *)trackPtr, cs) || !cs) return errorJson("channelstrip_param", "channelstrip_missing", "channelStrip unavailable");
    float beforeV = 0.0f;
    if (!safeCallFloatU32(gb + 0x39C9E0, (const void *)cs, (uint32_t)index, beforeV)) return errorJson("channelstrip_param", "read_failed", "parameter read failed");
    if (beforeV == (float)value) {
        return "{\"ok\":true,\"cmd\":\"channelstrip_param\",\"noop\":true,\"undoStepsAdded\":0,\"track\":" + std::to_string(track) + ",\"index\":" + std::to_string(index) + ",\"value\":" + std::to_string(beforeV) + "}";
    }
    WriteCtx w; std::string werr;
    if (!makeWriteCtx(ci, w, werr)) return errorJson("channelstrip_param", "write_ctx_failed", werr);
    try {
        ((void (__cdecl *)(void *, void *, unsigned, float))(w.gpcoreBase + 0x206A10))(
            w.score, (void *)trackPtr, (unsigned)index, (float)value);
    } catch (...) {
        return errorJson("channelstrip_param", "channelstrip_exception", "setTrackChannelStripParameter threw");
    }
    float afterV = 0.0f;
    bool afterOk = safeCallFloatU32(gb + 0x39C9E0, (const void *)cs, (uint32_t)index, afterV);
    std::string o = "{\"ok\":"; o += (afterOk && afterV != (float)value) ? "false" : "true";
    o += ",\"cmd\":\"channelstrip_param\",\"track\":" + std::to_string(track) + ",\"index\":" + std::to_string(index);
    o += ",\"beforeValue\":" + std::to_string(beforeV) + ",\"afterValue\":" + std::to_string(afterV);
    o += ",\"noop\":false,\"undoStepsAdded\":1,\"note\":\"Score::setTrackChannelStripParameter 0x206A10; index 0..15 only; automation guard at MCP (DSPParam_11/12)\"}";
    return o;
}

static std::string setEffectParameterJson(const std::string &arg)
{
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 6)
        return errorJson("effect_param", "invalid_argument", "usage: effect_param <doc> <track(-1=master)> <sound> <effect> <param> <value>");
    ChainInfo ci;
    if (!resolveChain(ci)) return errorJson("effect_param", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) return errorJson("effect_param", "document_id_mismatch", "document id mismatch");
    int track = -2, sound = -1, effect = -1, param = -1;
    if (!parseExactInt(t[1], track) || track < -1) return errorJson("effect_param", "invalid_track", "track must be >=0 or -1");
    if (!parseExactInt(t[2], sound) || sound < 0 || sound > 31) return errorJson("effect_param", "invalid_sound", "sound out of range");
    if (!parseExactInt(t[3], effect) || effect < 0 || effect > 63) return errorJson("effect_param", "invalid_effect", "effect out of range");
    if (track < 0 && effect > 2) return errorJson("effect_param", "invalid_effect", "master setEffect supports stages 0..2 only (stage3 I01 not replaceable)");
    if (!parseExactInt(t[4], param) || param < 0 || param > 63) return errorJson("effect_param", "invalid_param", "param out of range");
    double value = strtod(t[5].c_str(), nullptr);
    if (value < 0.0 || value > 1.0) return errorJson("effect_param", "invalid_value", "value must be 0..1");
    WriteCtx w; std::string werr;
    if (!makeWriteCtx(ci, w, werr)) return errorJson("effect_param", "write_ctx_failed", werr);
    uintptr_t trackPtr = 0;
    if (track >= 0) {
        std::shared_ptr<Snapshot> snap = makeSnapshot();
        if (snap && snap->ok && (size_t)track < snap->tracks.size()) trackPtr = (uintptr_t)snap->tracks[(size_t)track].rawPtr;
    }
    bool bb = false; std::string id; uintptr_t eff = 0;
    if (!getEffectState(w.gpcoreBase, (uintptr_t)w.score, track < 0, trackPtr, sound, effect, bb, id, &eff) || !eff)
        return errorJson("effect_param", "invalid_effect", "effect target not found");
    float beforeV = 0.0f;
    if (!safeCallFloatU32(w.gpcoreBase + 0x39C9E0, (const void *)eff, param, beforeV))
        return errorJson("effect_param", "parameter_read_failed", "Effect::parameter failed");
    if (beforeV == (float)value) {
        std::string o = "{\"ok\":true,\"cmd\":\"effect_param\",\"noop\":true,\"undoStepsAdded\":0,\"documentId\":"; appendJsonString(o, curDoc);
        o += ",\"effectId\":"; appendJsonString(o, id);
        o += ",\"param\":" + std::to_string(param) + ",\"value\":" + std::to_string(value) + "}";
        return o;
    }
    uintptr_t clone = 0;
    if (!safeCallPtr(w.gpcoreBase + 0x39C8E0, (const void *)eff, clone) || !clone)
        return errorJson("effect_param", "clone_failed", "Effect::cloneEffect failed");
    try {
        ((void (__cdecl *)(void *, unsigned, float))(w.gpcoreBase + 0x39CB50))((void *)clone, (unsigned)param, (float)value);
        ((void (__cdecl *)(void *, int, unsigned, unsigned, const void *))(w.gpcoreBase + 0x4FC020))(
            w.score, track, (unsigned)sound, (unsigned)effect, (const void *)clone);
    } catch (...) {
        return errorJson("effect_param", "effect_param_exception", "setEffect clone path threw");
    }
    bool ab = false; std::string aid; uintptr_t aeff = 0;
    float afterV = beforeV;
    bool afterOk = getEffectState(w.gpcoreBase, (uintptr_t)w.score, track < 0, trackPtr, sound, effect, ab, aid, &aeff) &&
                   safeCallFloatU32(w.gpcoreBase + 0x39C9E0, (const void *)aeff, param, afterV);
    std::string o = "{\"ok\":"; o += (afterOk && afterV != (float)value) ? "false" : "true";
    o += ",\"cmd\":\"effect_param\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track) + ",\"sound\":" + std::to_string(sound) + ",\"effect\":" + std::to_string(effect);
    o += ",\"effectId\":"; appendJsonString(o, afterOk ? aid : id);
    o += ",\"param\":" + std::to_string(param);
    o += ",\"beforeValue\":" + std::to_string(beforeV) + ",\"afterValue\":" + std::to_string(afterV);
    o += ",\"afterBypass\":"; o += ab ? "true" : "false";
    o += ",\"noop\":false,\"undoStepsAdded\":1";
    o += ",\"note\":\"Effect::cloneEffect 0x39C8E0 + setParameter 0x39CB50 + Score::setEffect 0x4FC020; preserves bypass/automation by clone\"}";
    return o;
}

static std::string setMasterVolPanJson(const std::string &arg)
{
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 3)
        return errorJson("master_volpan", "invalid_argument", "usage: master_volpan <doc> <volume|pan> <value>");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("master_volpan", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) return errorJson("master_volpan", "document_id_mismatch", "document id mismatch");
    unsigned type = 0;
    if (t[1] == "volume") type = 0x100;
    else if (t[1] == "pan") type = 0x101;
    else return errorJson("master_volpan", "invalid_control", "control must be volume or pan");
    double value = strtod(t[2].c_str(), nullptr);
    if (value < -1.0 || value > 1.0) return errorJson("master_volpan", "invalid_value", "value must be -1..1");
    WriteCtx w; std::string werr;
    if (!makeWriteCtx(ci, w, werr)) return errorJson("master_volpan", "write_ctx_failed", werr);
    try {
        ((void (__cdecl *)(void *, unsigned, float))(w.gpcoreBase + 0x194610))(
            w.score, type, (float)value);
    } catch (...) {
        return errorJson("master_volpan", "master_volpan_exception", "setMasterTrackVolumePan threw");
    }
    std::string o = "{\"ok\":true,\"cmd\":\"master_volpan\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"control\":"; appendJsonString(o, t[1]);
    o += ",\"value\":" + std::to_string(value);
    o += ",\"undoStepsAdded\":1,\"note\":\"Score::setMasterTrackVolumePan 0x194610; automation static-write guard pending; readback via GPIF/save\"}";
    return o;
}

static bool getEffectState(uintptr_t gb, uintptr_t score, bool master, uintptr_t trackPtr,
                           unsigned sound, unsigned effect, bool &bypass, std::string &id,
                           uintptr_t *effOut = nullptr)
{
    uintptr_t eff = 0;
    if (master) {
        // Score::masterTrack returns shared_ptr<MasterTrack> BY VALUE (hidden
        // sret second); calling it as a plain pointer return caused SEH.
        unsigned char mtBuf[16] = {0};
        if (!safeCallHiddenSecond(gb + 0x384890, (const void *)score, mtBuf)) return false;
        uintptr_t mt = 0;
        if (!readU64((uintptr_t)mtBuf, mt) || !mt) return false;
        uintptr_t mst = 0;
        if (!safeCallPtr(gb + 0x2F70C0, (const void *)mt, mst) || !mst) return false;
        if (!safeCallPtrU32(gb + 0x39FA70, (const void *)mst, effect, eff) || !eff) return false;
    } else {
        uintptr_t vec = 0;
        if (!safeCallPtr(gb + 0x33D610, (const void *)trackPtr, vec) || !vec) return false;
        uintptr_t begin = 0, end = 0;
        if (!readU64(vec, begin) || !readU64(vec + 8, end)) return false;
        uintptr_t count = (end >= begin) ? (end - begin) / 8 : 0;
        if (sound >= count) return false;
        uintptr_t snd = 0;
        if (!readU64(begin + (uintptr_t)sound * 8, snd) || !snd) return false;
        uintptr_t rse = 0, chain = 0;
        if (!safeCallPtr(gb + 0x3A2BD0, (const void *)snd, rse) || !rse) return false;
        if (!safeCallPtr(gb + 0x3A15C0, (const void *)rse, chain) || !chain) return false;
        if (!safeCallPtrU32(gb + 0x4FD290, (const void *)chain, effect, eff) || !eff) return false;
    }
    if (effOut) *effOut = eff;
    bool b = false;
    if (!safeCallBool(gb + 0x39C9D0, (const void *)eff, b)) return false;
    bypass = b;
    uintptr_t idp = 0;
    if (safeCallPtr(gb + 0x39C9C0, (const void *)eff, idp) && idp >= 0x10000) readMsvcString(idp, id);
    return true;
}

static std::string setEffectBypassJson(const std::string &arg)
{
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 5)
        return errorJson("effect_bypass", "invalid_argument", "usage: effect_bypass <doc> <track(-1=master)> <sound> <effect> <0|1>");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("effect_bypass", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc)
        return errorJson("effect_bypass", "document_id_mismatch", "document id mismatch");
    int track = -2, sound = -1, effect = -1, bypass = -1;
    if (!parseExactInt(t[1], track) || track < -1) return errorJson("effect_bypass", "invalid_track", "track must be >=0 or -1 for master");
    if (!parseExactInt(t[2], sound) || sound < 0 || sound > 31) return errorJson("effect_bypass", "invalid_sound", "sound out of range");
    if (!parseExactInt(t[3], effect) || effect < 0 || effect > 63) return errorJson("effect_bypass", "invalid_effect", "effect out of range");
    if (track < 0 && effect > 3) return errorJson("effect_bypass", "invalid_effect", "master effect index must be 0..3");
    if (!parseExactInt(t[4], bypass) || (bypass != 0 && bypass != 1)) return errorJson("effect_bypass", "invalid_bypass", "bypass must be 0 or 1");
    WriteCtx w; std::string werr;
    if (!makeWriteCtx(ci, w, werr)) return errorJson("effect_bypass", "write_ctx_failed", werr);
    uintptr_t trackPtr = 0;
    if (track >= 0) {
        std::shared_ptr<Snapshot> snap = makeSnapshot();
        if (snap && snap->ok && (size_t)track < snap->tracks.size())
            trackPtr = (uintptr_t)snap->tracks[(size_t)track].rawPtr;
    }
    bool beforeB = false, afterB = false, beforeOk = false, afterOk = false;
    std::string beforeId, afterId;
    beforeOk = getEffectState(w.gpcoreBase, (uintptr_t)w.score, track < 0, trackPtr, sound, effect, beforeB, beforeId);
    try {
        ((void (__cdecl *)(void *, int, unsigned, unsigned, bool))(w.gpcoreBase + 0x1F1C00))(
            w.score, track, (unsigned)sound, (unsigned)effect, bypass != 0);
    } catch (...) {
        return errorJson("effect_bypass", "effect_bypass_exception", "setEffectBypass threw");
    }
    afterOk = getEffectState(w.gpcoreBase, (uintptr_t)w.score, track < 0, trackPtr, sound, effect, afterB, afterId);
    std::string eid = afterOk ? afterId : beforeId;
    bool noop = beforeOk && afterOk && beforeB == afterB;
    bool applied = afterOk && (afterB == (bypass != 0));
    std::string o = "{\"ok\":"; o += (afterOk && !applied) ? "false" : "true";
    o += ",\"cmd\":\"effect_bypass\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track) + ",\"sound\":" + std::to_string(sound) + ",\"effect\":" + std::to_string(effect);
    o += ",\"requestedBypass\":"; o += bypass ? "true" : "false";
    o += ",\"effectId\":"; appendJsonString(o, eid);
    o += ",\"beforeBypass\":"; if (beforeOk) o += beforeB ? "true" : "false"; else o += "null";
    o += ",\"afterBypass\":"; if (afterOk) o += afterB ? "true" : "false"; else o += "null";
    o += ",\"readbackOk\":"; o += (beforeOk && afterOk) ? "true" : "false";
    o += ",\"noop\":"; o += noop ? "true" : "false";
    o += ",\"undoStepsAdded\":"; o += (!noop && afterOk) ? "1" : "0";
    if (afterOk && !applied) o += ",\"error\":\"effect_bypass_not_applied\"";
    o += ",\"note\":\"Score::setEffectBypass 0x1F1C00; helper no-ops when requested==isBypass; readback Effect::isBypass 0x39C9D0\"}";
    return o;
}

// ---- Track C helpers: unhex + UTF-8 -> UTF-16 ----
static bool mixUnhex(const std::string &h, std::string &out)
{
    out.clear();
    if (h == "-") return true;
    if (h.size() % 2) return false;
    for (size_t z = 0; z < h.size(); z += 2) {
        auto hv = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        int hi = hv(h[z]), lo = hv(h[z + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back((char)((hi << 4) | lo));
    }
    return true;
}

static std::wstring utf8ToWide(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string listSoundbanksJson(const std::string &arg)
{
    // arg: [query_hex|-] [installed_only:0|1] [limit]
    std::string queryLower;
    bool installedOnly = false;
    int limit = 500;
    if (!arg.empty()) {
        std::vector<std::string> t = splitBy(arg, ' ');
        if (t.size() >= 1 && t[0] != "-") {
            std::string q;
            if (!mixUnhex(t[0], q)) return errorJson("list_soundbanks", "invalid_hex", "query_hex invalid");
            queryLower = lowerCopy(q);
        }
        if (t.size() >= 2) {
            int io = 0;
            if (parseExactInt(t[1], io)) installedOnly = (io != 0);
        }
        if (t.size() >= 3) {
            int lim = 500;
            if (parseExactInt(t[2], lim) && lim > 0 && lim <= 5000) limit = lim;
        }
    }
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000) return errorJson("list_soundbanks", "gpcore_missing", "GPCore.dll not loaded");
    uintptr_t corePtr = 0;
    if (!safeCallPtrNoArg(gb + RVA_CORE_INSTANCE, corePtr) || corePtr < 0x10000)
        return errorJson("list_soundbanks", "core_unavailable", "Core::instance failed");
    uintptr_t mapPtr = 0;
    if (!safeCallPtr(gb + RVA_CORE_SOUNDBANK_PATCHES, (const void *)corePtr, mapPtr) || mapPtr < 0x10000)
        return errorJson("list_soundbanks", "soundbank_map_unavailable", "Core::soundbankPatches failed");

    const auto *mp = reinterpret_cast<const std::unordered_map<std::string, std::shared_ptr<void>> *>(mapPtr);
    std::string items;
    int matched = 0, total = 0;
    for (auto it = mp->begin(); it != mp->end(); ++it) {
        total++;
        const std::string &key = it->first;
        const void *patch = it->second.get();
        if (!patch) continue;
        bool inst = false;
        safeCallBool(gb + RVA_SBPATCH_INSTALLED, patch, inst);
        if (installedOnly && !inst) continue;
        std::string pname, instrSet;
        uintptr_t pnp = 0, isp = 0;
        if (safeCallPtr(gb + RVA_SBPATCH_NAME, patch, pnp) && pnp >= 0x10000) readMsvcString(pnp, pname);
        if (safeCallPtr(gb + RVA_SBPATCH_INSTRSETNAME, patch, isp) && isp >= 0x10000) readMsvcString(isp, instrSet);
        bool pitched = false;
        safeCallBool(gb + RVA_SBPATCH_ISPITCHED, patch, pitched);
        if (!queryLower.empty()) {
            std::string hay = lowerCopy(key + " " + pname + " " + instrSet);
            if (hay.find(queryLower) == std::string::npos) continue;
        }
        if (matched < limit) {
            if (matched) items += ",";
            items += "{\"id\":"; appendJsonString(items, key);
            items += ",\"name\":"; appendJsonString(items, pname);
            items += ",\"instrumentSetName\":"; appendJsonString(items, instrSet);
            items += ",\"isPitched\":"; items += pitched ? "true" : "false";
            items += ",\"installed\":"; items += inst ? "true" : "false";
            items += "}";
        }
        matched++;
    }
    std::string o = "{\"ok\":true,\"cmd\":\"list_soundbanks\",\"total\":" + std::to_string(total) +
                    ",\"matched\":" + std::to_string(matched) +
                    ",\"truncated\":" + std::string(matched > limit ? "true" : "false") +
                    ",\"soundbanks\":[" + items + "]}";
    return o;
}

static std::string readSoundPatchId(uintptr_t gb, uintptr_t snd)
{
    uintptr_t rse = 0;
    if (!snd || !safeCallPtr(gb + RVA_SOUND_RSE, (const void *)snd, rse) || rse < 0x10000)
        return std::string();
    uintptr_t spPtr = 0;
    if (!safeCallPtr(gb + RVA_RSESOUND_PATCH, (const void *)rse, spPtr) || spPtr < 0x10000)
        return std::string();
    uintptr_t patch = 0;
    if (!readU64(spPtr, patch) || patch < 0x10000)
        return std::string();
    uintptr_t idp = 0;
    std::string id;
    if (safeCallPtr(gb + RVA_SBPATCH_ID, (const void *)patch, idp) && idp >= 0x10000)
        readMsvcString(idp, id);
    return id;
}

static std::string setTrackSoundJson(const std::string &arg)
{
    // usage: set_track_sound <doc> <track> <sound> <patch_hex> [name_hex|-] [label_hex|-]
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() < 4 || t.size() > 6)
        return errorJson("set_track_sound", "invalid_argument",
                         "usage: set_track_sound <doc> <track> <sound> <patch_hex> [name_hex|-] [label_hex|-]");
    ChainInfo ci;
    if (!resolveChain(ci)) return errorJson("set_track_sound", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) return errorJson("set_track_sound", "document_id_mismatch", "document id mismatch");
    int track = -1, sound = -1;
    if (!parseExactInt(t[1], track) || track < 0) return errorJson("set_track_sound", "invalid_track", "track >= 0");
    if (!parseExactInt(t[2], sound) || sound < 0 || sound > 31) return errorJson("set_track_sound", "invalid_sound", "sound 0..31");
    std::string patchId, newName, newLabel;
    if (!mixUnhex(t[3], patchId) || patchId.empty())
        return errorJson("set_track_sound", "invalid_patch_id", "patch_hex must decode to non-empty id");
    if (t.size() >= 5 && t[4] != "-" && !mixUnhex(t[4], newName))
        return errorJson("set_track_sound", "invalid_hex", "name_hex invalid");
    if (t.size() >= 6 && t[5] != "-" && !mixUnhex(t[5], newLabel))
        return errorJson("set_track_sound", "invalid_hex", "label_hex invalid");
    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap || !snap->ok) return errorJson("set_track_sound", "snapshot_failed", snap ? snap->error : "null");
    if ((size_t)track >= snap->tracks.size()) return errorJson("set_track_sound", "track_index_out_of_range", "track not found");
    uintptr_t trackPtr = (uintptr_t)snap->tracks[(size_t)track].rawPtr;
    WriteCtx w; std::string werr;
    if (!makeWriteCtx(ci, w, werr)) return errorJson("set_track_sound", "write_ctx_failed", werr);
    uintptr_t gb = w.gpcoreBase;
    unsigned uc = wrUndoCount(w), maxUc = wrMaximumUndo(w);
    if (maxUc > 0 && uc >= maxUc)
        return errorJson("set_track_sound", "undo_capacity_insufficient", "undo stack full");

    uintptr_t corePtr = 0;
    if (!safeCallPtrNoArg(gb + RVA_CORE_INSTANCE, corePtr) || corePtr < 0x10000)
        return errorJson("set_track_sound", "core_unavailable", "Core::instance failed");
    std::shared_ptr<void> patchSp;
    typedef void (__cdecl *FindPatchFn)(const void *, void *, const std::string *);
    ((FindPatchFn)(gb + RVA_CORE_FIND_SOUNDBANK_PATCH))((const void *)corePtr, &patchSp, &patchId);
    if (!patchSp)
        return errorJson("set_track_sound", "soundbank_patch_not_found", "no soundbank patch with id: " + patchId);

    uintptr_t vec = 0, begin = 0, end = 0, curSnd = 0;
    if (!safeCallPtr(gb + RVA_TRACK_SOUNDS, (const void *)trackPtr, vec) || !vec ||
        !readU64(vec, begin) || !readU64(vec + 8, end))
        return errorJson("set_track_sound", "sounds_unavailable", "Track::sounds failed");
    uintptr_t cnt = (end >= begin) ? (end - begin) / 8 : 0;
    if ((uintptr_t)sound >= cnt)
        return errorJson("set_track_sound", "sound_index_out_of_range", "sound index out of range");
    if (!readU64(begin + (uintptr_t)sound * 8, curSnd) || curSnd < 0x10000)
        return errorJson("set_track_sound", "sound_pointer_null", "current sound pointer is null");

    std::string beforePatch = readSoundPatchId(gb, curSnd);
    std::vector<unsigned char> sndBuf(4096, 0);
    bool copied = false;
    try {
        ((void (__cdecl *)(void *, const void *))(gb + RVA_SOUND_COPY_CTOR))(sndBuf.data(), (const void *)curSnd);
        copied = true;
        void *rse = ((void *(__cdecl *)(void *))(gb + RVA_SOUND_MUTABLE_RSE))(sndBuf.data());
        ((void (__cdecl *)(void *, const void *))(gb + RVA_RSESOUND_SET_PATCH))(rse, &patchSp);
        if (!newName.empty())
            ((void (__cdecl *)(void *, const std::string *))(gb + RVA_SOUND_SET_NAME))(sndBuf.data(), &newName);
        if (!newLabel.empty())
            ((void (__cdecl *)(void *, const std::string *))(gb + RVA_SOUND_SET_LABEL))(sndBuf.data(), &newLabel);
        ((void (__cdecl *)(void *, void *, unsigned, const void *, bool))(gb + RVA_SCORE_SET_TRACK_SOUND))(
            w.score, (void *)trackPtr, (unsigned)sound, sndBuf.data(), true);
        ((void (__cdecl *)(void *))(gb + RVA_SOUND_DTOR))(sndBuf.data());
        copied = false;
    } catch (const std::exception &ex) {
        if (copied) { try { ((void (__cdecl *)(void *))(gb + RVA_SOUND_DTOR))(sndBuf.data()); } catch (...) {} }
        return errorJson("set_track_sound", "set_track_sound_exception", ex.what());
    } catch (...) {
        if (copied) { try { ((void (__cdecl *)(void *))(gb + RVA_SOUND_DTOR))(sndBuf.data()); } catch (...) {} }
        return errorJson("set_track_sound", "set_track_sound_exception", "unknown");
    }

    uintptr_t afterVec = 0, abegin = 0, aend = 0, afterSnd = 0;
    std::string afterPatch;
    if (safeCallPtr(gb + RVA_TRACK_SOUNDS, (const void *)trackPtr, afterVec) && afterVec &&
        readU64(afterVec, abegin) && readU64(afterVec + 8, aend) &&
        (uintptr_t)sound < ((aend >= abegin) ? (aend - abegin) / 8 : 0) &&
        readU64(abegin + (uintptr_t)sound * 8, afterSnd) && afterSnd >= 0x10000) {
        afterPatch = readSoundPatchId(gb, afterSnd);
    }
    unsigned ucAfter = wrUndoCount(w);
    bool ok = (afterPatch == patchId);
    std::string o = "{\"ok\":"; o += ok ? "true" : "false";
    o += ",\"cmd\":\"set_track_sound\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"track\":" + std::to_string(track) + ",\"sound\":" + std::to_string(sound);
    o += ",\"patchIdBefore\":"; appendJsonString(o, beforePatch);
    o += ",\"patchIdAfter\":"; appendJsonString(o, afterPatch);
    o += ",\"undo_count\":" + std::to_string((unsigned long)ucAfter);
    o += ",\"maximum_undo\":" + std::to_string((unsigned long)maxUc);
    if (!ok) o += ",\"error\":\"verification_failed\"";
    o += "}";
    return o;
}

static bool writeWavFile16Stereo(const std::wstring &path, uint32_t sampleRate,
                                 const std::vector<int16_t> &interleavedPcm,
                                 uint64_t &bytesWritten)
{
    bytesWritten = 0;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint32_t dataBytes = (uint32_t)(interleavedPcm.size() * 2);
    uint32_t riffSize = 36 + dataBytes;
    uint16_t channels = 2;
    uint16_t bits = 16;
    uint32_t byteRate = sampleRate * channels * (bits / 8);
    uint16_t blockAlign = channels * (bits / 8);
    uint16_t audioFmt = 1;
    uint32_t fmtSize = 16;
    unsigned char hdr[44];
    memcpy(hdr + 0, "RIFF", 4);
    memcpy(hdr + 4, &riffSize, 4);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    memcpy(hdr + 16, &fmtSize, 4);
    memcpy(hdr + 20, &audioFmt, 2);
    memcpy(hdr + 22, &channels, 2);
    memcpy(hdr + 24, &sampleRate, 4);
    memcpy(hdr + 28, &byteRate, 4);
    memcpy(hdr + 32, &blockAlign, 2);
    memcpy(hdr + 34, &bits, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &dataBytes, 4);
    DWORD w1 = 0, w2 = 0;
    BOOL ok1 = WriteFile(h, hdr, 44, &w1, nullptr);
    BOOL ok2 = (dataBytes == 0) ? TRUE : WriteFile(h, interleavedPcm.data(), dataBytes, &w2, nullptr);
    CloseHandle(h);
    if (!ok1 || w1 != 44 || !ok2 || w2 != dataBytes) return false;
    bytesWritten = (uint64_t)w1 + (uint64_t)w2;
    return true;
}

static std::string exportWavJson(const std::string &arg)
{
    // usage: export_wav <doc> <path_hex> <metronome:0|1> <countdown:0|1> <max_seconds> [bar_from|- bar_to|- track|-]
    std::vector<std::string> t = splitBy(arg, ' ');
    if (t.size() != 5 && t.size() != 8)
        return errorJson("export_wav", "invalid_argument",
                         "usage: export_wav <doc> <path_hex> <metronome:0|1> <countdown:0|1> <max_seconds> [bar_from|- bar_to|- track|-]");
    ChainInfo ci;
    if (!resolveChain(ci)) return errorJson("export_wav", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) return errorJson("export_wav", "document_id_mismatch", "document id mismatch");
    std::string outPathUtf8;
    if (!mixUnhex(t[1], outPathUtf8) || outPathUtf8.empty())
        return errorJson("export_wav", "invalid_path", "path_hex invalid");
    int met = 0, cdown = 0, maxSec = 30;
    if (!parseExactInt(t[2], met) || (met != 0 && met != 1))
        return errorJson("export_wav", "invalid_argument", "metronome must be 0 or 1");
    if (!parseExactInt(t[3], cdown) || (cdown != 0 && cdown != 1))
        return errorJson("export_wav", "invalid_argument", "countdown must be 0 or 1");
    if (!parseExactInt(t[4], maxSec) || maxSec < 1 || maxSec > 600)
        return errorJson("export_wav", "invalid_argument", "max_seconds must be 1..600");

    bool hasRange = false;
    int barFrom = 0, barTo = 0;
    bool hasTrack = false;
    int trackIdx = -1;
    if (t.size() == 8) {
        bool bfSet = (t[5] != "-");
        bool btSet = (t[6] != "-");
        if (bfSet != btSet)
            return errorJson("export_wav", "invalid_argument", "bar_from and bar_to must be provided together");
        if (bfSet) {
            if (!parseExactInt(t[5], barFrom) || !parseExactInt(t[6], barTo) || barFrom < 1 || barTo < barFrom)
                return errorJson("export_wav", "invalid_argument", "bar_from/bar_to must satisfy 1 <= bar_from <= bar_to");
            hasRange = true;
        }
        if (t[7] != "-") {
            if (!parseExactInt(t[7], trackIdx) || trackIdx < 0)
                return errorJson("export_wav", "invalid_argument", "track must be an integer >= 0");
            hasTrack = true;
        }
    }

    uintptr_t gb = moduleBase(L"GPCore.dll");
    uintptr_t rb = moduleBase(L"GPRSE.dll");
    if (gb < 0x10000) return errorJson("export_wav", "gpcore_missing", "GPCore.dll not loaded");
    if (rb < 0x10000) return errorJson("export_wav", "gprse_missing", "GPRSE.dll not loaded");

    if (hasTrack || hasRange) {
        std::shared_ptr<Snapshot> snap = makeSnapshot();
        if (!snap || !snap->ok)
            return errorJson("export_wav", "snapshot_failed", snap ? snap->error : "null");
        if (hasTrack && (size_t)trackIdx >= snap->tracks.size())
            return errorJson("export_wav", "track_out_of_range", "track index out of range");
        if (hasRange) {
            int maxBars = 0;
            if (!snap->tracks.empty() && !snap->tracks[0].staffBarCounts.empty())
                maxBars = (int)snap->tracks[0].staffBarCounts[0];
            if (maxBars > 0 && barTo > maxBars)
                return errorJson("export_wav", "bar_out_of_range", "bar_to exceeds score bar count");
        }
    }

    if (hasRange) {
        WriteCtx w; std::string werr;
        if (!makeWriteCtx(ci, w, werr))
            return errorJson("export_wav", "write_ctx_unavailable", werr);
        int selTrack = hasTrack ? trackIdx : 0;
        Handle8 idxFrom, idxTo;
        try {
            wrIndexCtor(w, idxFrom, selTrack, barFrom - 1, -1, 0, 0);
            wrIndexCtor(w, idxTo, selTrack, barTo - 1, -1, 0, 0);
            wrCursorSelectRange(w, idxFrom, idxTo);
            wrIndexDtor(w, idxTo);
            wrIndexDtor(w, idxFrom);
        } catch (...) {
            wrIndexDtor(w, idxTo);
            wrIndexDtor(w, idxFrom);
            return errorJson("export_wav", "selection_failed", "ScoreCursor::select failed for bar range");
        }
    }

    std::shared_ptr<void> scoreSp;
    try {
        ((void (__cdecl *)(void *, void *))(gb + RVA_SCORE_SHARED_FROM_THIS))((void *)ci.score, &scoreSp);
    } catch (...) {
        return errorJson("export_wav", "score_shared_ptr_unavailable", "Score::shared_from_this threw");
    }
    if (!scoreSp)
        return errorJson("export_wav", "score_shared_ptr_unavailable", "Score::shared_from_this returned null");

    const uint32_t sampleRate = 44100;
    const int64_t maxFrames = (int64_t)maxSec * (int64_t)sampleRate;
    std::vector<unsigned char> aemBuf(512, 0);
    bool aemConstructed = false;
    int64_t soundingLen = 0;
    int64_t totalFrames = 0;
    std::vector<int16_t> pcm;
    double sumSq = 0.0;
    try {
        ((void (__cdecl *)(void *, const void *))(rb + RVA_RSE_AEM_CTOR))(aemBuf.data(), &scoreSp);
        aemConstructed = true;
        ((void (__cdecl *)(void *, bool))(rb + RVA_RSE_AEM_SET_COUNTDOWN))(aemBuf.data(), cdown != 0);
        ((void (__cdecl *)(void *, bool))(rb + RVA_RSE_AEM_SET_METRONOME))(aemBuf.data(), met != 0);
        ((void (__cdecl *)(void *, bool))(rb + RVA_RSE_AEM_SET_SELECTION))(aemBuf.data(), hasRange);
        ((void (__cdecl *)(void *, bool))(rb + RVA_RSE_AEM_SET_SEPARATE))(aemBuf.data(), hasTrack);
        std::optional<int> optTrack = hasTrack ? std::optional<int>(trackIdx) : std::nullopt;
        ((void (__cdecl *)(void *, const void *))(rb + RVA_RSE_AEM_PREPARE))(aemBuf.data(), &optTrack);
        soundingLen = ((int64_t (__cdecl *)(const void *))(rb + RVA_RSE_AEM_SOUNDING_LEN))(aemBuf.data());
        std::vector<float> left, right;
        left.reserve(4096);
        right.reserve(4096);
        int zeroRuns = 0;
        while (totalFrames < maxFrames) {
            left.clear();
            right.clear();
            unsigned n = ((unsigned (__cdecl *)(void *, void *, void *))(rb + RVA_RSE_AEM_PROCESS_FRAME))(
                aemBuf.data(), &left, &right);
            if (n == 0 && totalFrames == 0 && zeroRuns == 0) {
                // Retry once with pre-sized buffers if callee reads size() instead of pushing/resizing.
                left.assign(2048, 0.0f);
                right.assign(2048, 0.0f);
                n = ((unsigned (__cdecl *)(void *, void *, void *))(rb + RVA_RSE_AEM_PROCESS_FRAME))(
                    aemBuf.data(), &left, &right);
            }
            if (n == 0) {
                if (++zeroRuns >= 3) break;
                continue;
            }
            zeroRuns = 0;
            size_t take = (size_t)n;
            if (left.size() < take) take = left.size();
            if (right.size() < take) take = right.size();
            if (take == 0) {
                if (++zeroRuns >= 3) break;
                continue;
            }
            if (totalFrames + (int64_t)take > maxFrames)
                take = (size_t)(maxFrames - totalFrames);
            for (size_t k = 0; k < take; ++k) {
                float fl = left[k]; if (fl > 1.0f) fl = 1.0f; else if (fl < -1.0f) fl = -1.0f;
                float fr = right[k]; if (fr > 1.0f) fr = 1.0f; else if (fr < -1.0f) fr = -1.0f;
                sumSq += (double)fl * (double)fl + (double)fr * (double)fr;
                pcm.push_back((int16_t)(fl * 32767.0f));
                pcm.push_back((int16_t)(fr * 32767.0f));
            }
            totalFrames += (int64_t)take;
        }
        ((void (__cdecl *)(void *))(rb + RVA_RSE_AEM_DTOR))(aemBuf.data());
        aemConstructed = false;
    } catch (const std::exception &ex) {
        if (aemConstructed) { try { ((void (__cdecl *)(void *))(rb + RVA_RSE_AEM_DTOR))(aemBuf.data()); } catch (...) {} }
        return errorJson("export_wav", "export_wav_exception", ex.what());
    } catch (...) {
        if (aemConstructed) { try { ((void (__cdecl *)(void *))(rb + RVA_RSE_AEM_DTOR))(aemBuf.data()); } catch (...) {} }
        return errorJson("export_wav", "export_wav_exception", "unknown");
    }

    std::wstring wpath = utf8ToWide(outPathUtf8);
    uint64_t bytesWritten = 0;
    if (!writeWavFile16Stereo(wpath, sampleRate, pcm, bytesWritten))
        return errorJson("export_wav", "wav_write_failed", "failed to write wav file");

    double dur = (double)totalFrames / (double)sampleRate;
    double rms = (totalFrames > 0) ? std::sqrt(sumSq / (2.0 * (double)totalFrames)) : 0.0;
    std::string o = "{\"ok\":true,\"cmd\":\"export_wav\",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"path\":"; appendJsonString(o, outPathUtf8);
    o += ",\"sampleRate\":" + std::to_string((unsigned long)sampleRate);
    o += ",\"channels\":2,\"bitsPerSample\":16";
    o += ",\"frames\":" + std::to_string((long long)totalFrames);
    o += ",\"durationSeconds\":" + std::to_string(dur);
    o += ",\"rms\":" + std::to_string(rms);
    o += ",\"bytes\":" + std::to_string((unsigned long long)bytesWritten);
    o += ",\"soundingLengthInFrames\":" + std::to_string((long long)soundingLen);
    if (hasRange) o += ",\"barRange\":[" + std::to_string(barFrom) + "," + std::to_string(barTo) + "]";
    else o += ",\"barRange\":null";
    if (hasTrack) o += ",\"track\":" + std::to_string(trackIdx);
    else o += ",\"track\":null";
    o += "}";
    return o;
}

