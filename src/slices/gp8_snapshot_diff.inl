// Extracted verbatim from Gp8HandM25.cpp: snapshot model, computeRevision,
// normalizeSnapshot, snapshot cache, diffSnapshots/changesJson/getChangesJson and
// the per-bar semantic hash helpers (buildBarSemanticHashes).
// -------------------------------------------------------------- snapshot model

struct NoteSample {
    int32_t midi = 0;
    uint32_t stringNo = 0;
    int32_t fret = 0;
    bool midiOk = false;
    bool stringOk = false;
    bool fretOk = false;
    bool tieOrigin = false;
    bool tieDestination = false;
    bool tieOk = false;
    // Step 2 prework: hidden numeric fields (not in revision hash; additive read-only)
    int32_t midiVelocity = 0;
    int32_t relativeVelocity = 0;
    bool midiVelocityOk = false;
    bool relativeVelocityOk = false;
    int32_t accidental = 0;     // gp::core::Accidental enum (numeric)
    bool accidentalOk = false;
    int32_t instrumentArticulation = 0; // Note::instrumentArticulation() index (drums etc.)
    bool instrumentArticulationOk = false;
    int32_t elementIndex = 0;   // InstrumentSetElement::index() derived from instrumentArticulation (drums)
    bool elementIndexOk = false;
    bool palmMuted = false;
    bool palmMutedOk = false;
    bool dead = false;
    bool deadOk = false;
    // task-53 technique readback
    bool bended = false, bendedOk = false;
    int32_t bendType = 0; bool bendTypeOk = false;
    float bendOriginValue = 0, bendMiddleValue = 0, bendDestValue = 0;
    float bendOriginOffset = 0, bendMiddleOffset1 = 50, bendMiddleOffset2 = 50, bendDestOffset = 100;
    bool bendValuesOk = false;
    bool bendValid = false, bendValidOk = false;
    uint32_t slideFlags = 0; bool slideFlagsOk = false;
    bool hasShiftSlide = false, hasLegatoSlide = false, hasOutDownwardsSlide = false, hasOutUpwardsSlide = false;
    bool hasInFromBelowSlide = false, hasInFromAboveSlide = false;
    bool shiftSlideDestination = false, legatoSlideDestination = false;
    bool slided = false, slideValid = false;
    bool slideFlagsDerivedOk = false;
    bool hopoOrigin = false, hopoDestination = false;
    bool hopoOk = false;
    bool hasCompleteHopo = false, hasIncompleteHopo = false;
    bool hopoDerivedOk = false;
    // task-56 second-batch note effects
    bool letRing = false; bool letRingOk = false;
    bool tapped = false; bool tappedOk = false;
    bool leftHandTapped = false; bool leftHandTappedOk = false;
    int32_t ornament = 0; bool ornamentOk = false;
    bool hasOrnament = false, ornamentValid = false; bool ornamentDerivedOk = false;
    int32_t vibrato = 0; bool vibratoOk = false;
    bool hasVibrato = false, vibratoValid = false; bool vibratoDerivedOk = false;
    bool pickScrapeDown = false, pickScrapeUp = false; bool pickScrapeOk = false;
    // Batch 2-B1 note accent readback (included in rev3)
    uint32_t accentFlags = 0; bool accentFlagsOk = false;
    int32_t antiAccent = 0; bool antiAccentOk = false;
    // Track B note readback: harmonic / trill
    bool harmonicOk = false, isHarmonic = false;
    int32_t harmonicType = 0; float harmonicFret = 0.0f;
    bool trillOk = false, isTrilled = false, isTrillValid = false;
    int32_t trillFret = -1; uint32_t trillMidi = 0;
};

struct BeatSample {
    uint32_t track = 0; // 0-based track index
    uint32_t staff = 0; // 1-based staff
    uint32_t bar = 0;   // 1-based global bar
    uint32_t voice = 0; // 1-based voice slot
    uint32_t beat = 0;  // 0-based beat index within the voice
    bool placeholder = false;
    bool placeholderOk = false;
    bool rest = false;
    bool restOk = false;
    bool hasFreeText = false;
    bool hasFreeTextOk = false;
    bool freeTextOk = false;
    std::string freeText;
    bool notesOk = false;
    uint32_t noteCount = 0;
    std::vector<NoteSample> notes;
    // M2.5 rhythm / duration
    bool rhythmOk = false;
    uint32_t rhythmValue = 0;   // raw RhythmValue::Value enum
    uint32_t dots = 0;
    bool hasTuplet = false;
    bool hasSecondaryTuplet = false; uint8_t secondaryNum = 0, secondaryDen = 0;
    uint8_t tupletNum = 0;
    uint8_t tupletDen = 0;
    int32_t durationNum = 0;    // whole-note fraction numerator
    int32_t durationDen = 1;    // whole-note fraction denominator
    std::string rhythmName;     // canonical ("whole".."128th" / "unknown")
    // Step 2 prework: hidden fields (not in revision hash; additive read-only)
    int32_t dynamicRaw = 0;     // am::music::Dynamic enum value via Beat::dynamic()->value()
    bool dynamicOk = false;
    int32_t ottaviaRaw = 0;     // gp::core::Ottavia enum value via Beat::ottavia()
    bool ottaviaOk = false;
    int32_t soundIndex = 0;     // Beat::soundIndex()
    bool soundIndexOk = false;
    bool legatoOrigin = false;
    bool legatoDestination = false;
    bool legatoOk = false;
    bool dead = false;
    bool deadSlapped = false;
    bool deadOk = false;
    // task-56 second-batch beat effects
    int32_t pickStroke = 0; bool pickStrokeOk = false;
    bool pickStroked = false; bool pickStrokedOk = false;
    int32_t golpe = 0; bool golpeOk = false;
    bool hasGolpe = false; bool hasGolpeOk = false;
    int32_t fadding = 0; bool faddingOk = false;
    bool hasFadding = false; bool hasFaddingOk = false;
    int32_t wah = 0; bool wahOk = false;
    bool hasWah = false; bool hasWahOk = false;
    bool slashed = false; bool slashedOk = false;
    bool hasTimer = false; bool hasTimerOk = false;
    int32_t timer = 0; bool timerOk = false;
    bool slapped = false; bool slappedOk = false;
    bool popped = false; bool poppedOk = false;
    int32_t wideVibrato = 0; bool wideVibratoOk = false;
    bool hasWideVibrato = false; bool hasWideVibratoOk = false;
    bool hasCompleteLegato = false; bool hasCompleteLegatoOk = false;
    int32_t arpeggio = 0; bool arpeggioOk = false;
    bool hasArpeggio = false; bool hasArpeggioOk = false;
    int32_t brush = 0; bool brushOk = false;
    bool isBrushed = false; bool isBrushedOk = false;
    int32_t rasgueado = 0; bool rasgueadoOk = false;
    bool hasRasgueado = false; bool hasRasgueadoOk = false;
    // task-63 A2/A4 grace-beat readback
    int32_t graceType = 0; bool graceTypeOk = false;
    bool isGraced = false; bool isGracedOk = false;
    uint32_t graceBeatCount = 0; bool graceBeatCountOk = false;
    // Track B beat readback: tremolo / whammy
    bool tremoloOk = false, hasTremolo = false;
    int32_t tremoloNum = 0, tremoloDen = 1;
    bool whammyOk = false, hasWhammyBar = false, whammyBarExtend = false;
    int32_t whammyBarType = 0;
    float whammyVals[7] = {0, 0, 0, 0, 0, 0, 0};
    // live model pointers (not serialized; used by Step 2 write planning)
    uintptr_t beatPtr = 0;
    uintptr_t voicePtr = 0;
    // ---- Batch 2-B3: chord id (BeatImpl+0x70) + resolved DiagramCollection entry
    bool chordOk = false;
    std::string chordId;          // collection item id (authoritative on the beat)
    bool chordResolved = false;   // id found in Staff::diagramCollection()
    std::string chordName;        // Chord name from the diagram entry
    bool chordShowDiagram = false;
    bool chordShowName = false;
    bool chordShowFingering = false;
    uint32_t chordStringCount = 0;
    uint32_t chordFretCount = 0;  // Diagram spanLimit/fretCount
    uint32_t chordBaseFret = 0;
    std::vector<int32_t> chordFrets; // stored relative frets (-1 = InvalidFret/muted)
    bool chordEmpty = true;
    std::vector<int> chordBarres;  // enabled barre fret indices (1-based, from barsEnabled)
};

// Batch 2-B2: per-track Lyrics snapshot (Track::lyrics() -> embedded Lyrics, 5 fixed lines).
struct TrackLyricsSample {
    bool ok = false;
    bool dispatched = false;
    std::string text[5];
    uint32_t offset[5] = {0, 0, 0, 0, 0};
};

struct TrackMeta {
    uint32_t index = 0;
    std::string name;
    std::string rawName;
    std::string shortName;
    bool colorOk = false; uint8_t colorR = 0, colorG = 0, colorB = 0;
    bool iconOk = false; int iconId = 0;
    bool midiOk = false; int midiPort = 0, midiPrimary = 0, midiSecondary = 0; bool midiForce = false;
    bool volumeOk = false, panOk = false; float volume = 0.0f, pan = 0.0f;
    bool channelStripOk = false; std::vector<float> channelStrip;
    uint32_t staffCount = 0;
    std::vector<uint32_t> staffBarCounts;
    uint64_t beatCount = 0;
    uint64_t noteCount = 0;
    // M2.5 tuning / stringed classification
    bool instrumentTypeOk = false;
    uint32_t instrumentType = 0;
    bool stringed = false;       // InstrumentSet::isStringed(type)
    bool pitched = false;        // InstrumentSet::isPitched(type)
    bool pitchedOk = false;
    bool percussion = false;     // InstrumentSet::isPercussionKit(type)
    bool percussionOk = false;
    bool tuningSupported = false;
    std::vector<StaffTuningMeta> staffTunings; // one per staff (1-based staff = index+1)
    uintptr_t rawPtr = 0; // live Track* (not serialized)
    TrackLyricsSample lyrics; // Batch 2-B2: authoritative track-level lyrics
};

struct BarMeta {
    uint32_t bar = 0; // 1-based global bar
    bool ok = false;
    bool hasTripletFeel = false;
    uint32_t tripletFeelRaw = 0;
    std::string tripletFeel; // canonical string (e.g. "Triplet16th")
    // task-50 MasterBar context
    bool timeOk = false;
    int32_t timeNum = 0, timeDen = 0;
    bool timeTernary = false;
    bool keyOk = false;
    int32_t keyAccidental = 0;
    bool keyMajor = true;
    bool keyTransposeSharps = true;
    bool sectionOk = false;
    bool hasSection = false;
    std::string sectionLetter, sectionText;
    bool flagsOk = false;
    bool hasAnacrusis = false;
    bool hasFreeTime = false;
    bool hasFermata = false;
    bool fermataOk = false; // readback only, deliberately excluded from rev3
    // Batch 2-B1: repeat / alternate endings / directions (per MasterBar)
    bool repeatOk = false;
    bool repeatStart = false;
    bool repeatEnd = false;
    uint32_t repeatCount = 0;
    bool altEndingsOk = false;
    uint32_t alternateEndingMask = 0;
    bool directionsOk = false;
    std::vector<int> directions;
};

struct BarDurationCheck {
    uint32_t track = 0, staff = 0, bar = 0, voice = 0;
    int64_t sumNum = 0, sumDen = 1;
    int64_t theoryNum = 0, theoryDen = 1;
    bool hasAnacrusis = false;
    bool hasFreeTime = false;
    bool mismatch = false;
    std::string reason; // exact | short_of_theory_anacrusis | short | long | free_time_exempt | anacrusis_exempt_long? 
};

struct Snapshot {
    bool ok = false;
    std::string error;
    std::string detail;
    std::string documentId;
    std::string revision;
    uintptr_t viewPtr = 0;
    uintptr_t idoc = 0;
    uintptr_t scorePtr = 0;
    std::string title;
    std::string path;
    uint32_t globalBarCount = 0;
    uint32_t totalStaves = 0;
    uint64_t totalStaffBars = 0;
    uint64_t totalBeats = 0;
    uint64_t totalNotes = 0;
    bool countMismatch = false;
    size_t nullStaff = 0;
    size_t nullBar = 0;
    size_t nullVoice = 0;
    size_t nullBeat = 0;
    size_t nullNote = 0;
    uint32_t filteredEmptyPlaceholderBeats = 0; // normalized side effect (excluded from all views)
    struct PlaceholderKey { uint32_t track, staff, bar, voice, beat; };
    std::vector<PlaceholderKey> filteredPlaceholders; // locations of filtered empty placeholder beats
    std::vector<TrackMeta> tracks;
    std::vector<BeatSample> beats;
    std::vector<BarMeta> barMeta; // 1-based global bar -> barMeta[bar-1]
    std::vector<TempoAutomationSample> tempoAutomations;
    bool tempoOk = false;
    std::string tempoDetail;
    std::vector<BarDurationCheck> barDurationChecks; // present voice checks (track/staff/bar/voice)
};

static void snapshotFail(Snapshot &s, const std::string &err, const std::string &detail)
{
    s.ok = false;
    s.error = err;
    s.detail = detail;
}

static int64_t fracGcd(int64_t a, int64_t b)
{
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b) { int64_t t = a % b; a = b; b = t; }
    return a ? a : 1;
}

static void fracReduce(int64_t &n, int64_t &d)
{
    if (d < 0) { n = -n; d = -d; }
    if (d == 0) { d = 1; return; }
    int64_t g = fracGcd(n, d);
    n /= g;
    d /= g;
}

static bool fracAdd(int64_t &n, int64_t &d, int64_t addN, int64_t addD)
{
    if (addD == 0)
        return false;
    // All inputs are tiny whole-note fractions (denominators <= a few thousand);
    // int64 cross-multiplication cannot overflow for a single bar.
    int64_t nn = n * addD + addN * d;
    int64_t dd = d * addD;
    if (dd == 0)
        return false;
    n = nn;
    d = dd;
    fracReduce(n, d);
    return true;
}

static float safeCallHarmonicFretToFloat(uintptr_t fnAddr, int fretEnum) noexcept
{
    __try {
        return ((float (__cdecl *)(int))fnAddr)(fretEnum);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0.0f;
    }
}

struct SnapshotRescanFilter {
    std::vector<int> tracks;
    int barFrom = 1;
    int barTo = 0;
    bool trackDirty(size_t ti) const
    {
        for (size_t k = 0; k < tracks.size(); ++k)
            if (tracks[k] == (int)ti)
                return true;
        return false;
    }
    bool barDirty(uint32_t bar1) const
    {
        return (int)bar1 >= barFrom && (int)bar1 <= barTo;
    }
};

static bool buildSnapshot(Snapshot &s, const Snapshot *reuseBase = nullptr,
                          const SnapshotRescanFilter *filter = nullptr)
{
    s = Snapshot();
    const bool partial = (reuseBase != nullptr && filter != nullptr && reuseBase->ok);
    uintptr_t gpcoreBase = moduleBase(L"GPCore.dll");
    if (gpcoreBase < 0x10000) {
        snapshotFail(s, "gpcore_missing", "GPCore.dll not loaded");
        return false;
    }

    ChainInfo ci;
    if (!resolveChain(ci)) {
        snapshotFail(s, "no_active_document", ci.error);
        return false;
    }
    // When several document views exist, require the selected one to be the
    // current widget of a QStackedWidget. Single-view documents (the common
    // case) are accepted even if the stack parent is not recognized.
    if (ci.viewCount > 1 && !ci.viewCurrent) {
        snapshotFail(s, "no_active_document", "no_current_document_view");
        return false;
    }

    s.viewPtr = ci.viewPtr;
    s.idoc = ci.idoc;
    s.scorePtr = ci.score;
    s.documentId = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (partial && (s.documentId != reuseBase->documentId || s.scorePtr != reuseBase->scorePtr)) {
        snapshotFail(s, "partial_reuse_mismatch", "documentId/scorePtr changed");
        return false;
    }
    s.title = partial ? reuseBase->title : mainWindowTitle();

    if (partial) {
        s.path = reuseBase->path;
    } else {
        std::string p30, p38;
        readQStringValue(ci.data + 0x30, p30);
        readQStringValue(ci.data + 0x38, p38);
        s.path = !p30.empty() ? p30 : p38;
    }

    uintptr_t amutilsBase = moduleBase(L"AMUtils.dll");

    // ---- M2.5: MasterBars -> per-global-bar TripletFeel (bar-level canonical)
    if (partial) {
        std::vector<uintptr_t> mbs;
        if (!readMasterBarPtrs(gpcoreBase, ci.score, mbs) || mbs.size() != reuseBase->barMeta.size()) {
            snapshotFail(s, "partial_reuse_mismatch", "masterbar count changed");
            return false;
        }
        s.barMeta = reuseBase->barMeta;
        s.globalBarCount = reuseBase->globalBarCount;
        s.tempoOk = reuseBase->tempoOk;
        s.tempoDetail = reuseBase->tempoDetail;
        s.tempoAutomations = reuseBase->tempoAutomations;
    } else {
        std::vector<uintptr_t> mbs;
        uintptr_t mtForDirections = 0;
        readMasterTrackPtr(gpcoreBase, ci.score, mtForDirections);
        if (readMasterBarPtrs(gpcoreBase, ci.score, mbs) && !mbs.empty()) {
            s.barMeta.reserve(mbs.size());
            for (size_t i = 0; i < mbs.size(); ++i) {
                BarMeta bm;
                bm.bar = (uint32_t)(i + 1);
                uintptr_t mb = mbs[i];
                bool has = false;
                uint32_t raw = 0;
                if (safeCallBool(gpcoreBase + RVA_MASTERBAR_HASTRIPLETFEEL, (const void *)mb, has) &&
                    safeCallU32(gpcoreBase + RVA_MASTERBAR_TRIPLETFEEL, (const void *)mb, raw)) {
                    bm.hasTripletFeel = has;
                    bm.tripletFeelRaw = raw;
                    bm.tripletFeel = tripletFeelNameFromRaw(gpcoreBase, raw);
                    bm.ok = true;
                }
                // task-50: time signature (pure const getters)
                uintptr_t tsRef = 0;
                if (safeCallPtr(gpcoreBase + RVA_MASTERBAR_TIMESIG, (const void *)mb, tsRef) &&
                    tsRef >= 0x10000) {
                    int32_t tn = 0, td = 0;
                    bool tern = false;
                    if (safeCallI32(gpcoreBase + RVA_TIMESIG_NUM, (const void *)tsRef, tn) &&
                        safeCallI32(gpcoreBase + RVA_TIMESIG_DEN, (const void *)tsRef, td) && td > 0) {
                        bm.timeOk = true;
                        bm.timeNum = tn;
                        bm.timeDen = td;
                        if (safeCallBool(gpcoreBase + RVA_TIMESIG_TERNARY, (const void *)tsRef, tern))
                            bm.timeTernary = tern;
                    }
                }
                // task-50: concert key signature (pure const getters)
                uintptr_t keyRef = 0;
                if (safeCallPtr(gpcoreBase + RVA_MASTERBAR_CONCERTKEY, (const void *)mb, keyRef) &&
                    keyRef >= 0x10000) {
                    int32_t acc = 0;
                    bool major = true, sharps = true;
                    bool aOk = safeCallI32(gpcoreBase + RVA_KEYSIG_ACCIDENTAL, (const void *)keyRef, acc);
                    bool mOk = safeCallBool(gpcoreBase + RVA_KEYSIG_ISMAJOR, (const void *)keyRef, major);
                    bool tOk = safeCallBool(gpcoreBase + RVA_KEYSIG_TRANSPOSE, (const void *)keyRef, sharps);
                    if (aOk && mOk && tOk) {
                        bm.keyOk = true;
                        bm.keyAccidental = acc;
                        bm.keyMajor = major;
                        bm.keyTransposeSharps = sharps;
                    }
                }
                // task-50: section (authoritative presence flag; never read stale strings when false)
                bool hasSec = false;
                if (safeCallBool(gpcoreBase + RVA_MASTERBAR_HASSECTION, (const void *)mb, hasSec)) {
                    bm.sectionOk = true;
                    bm.hasSection = hasSec;
                    if (hasSec) {
                        uintptr_t secRef = 0;
                        if (safeCallPtr(gpcoreBase + RVA_MASTERBAR_SECTION, (const void *)mb, secRef) &&
                            secRef >= 0x10000) {
                            readMsvcString(secRef + 0x00, bm.sectionLetter);
                            readMsvcString(secRef + 0x20, bm.sectionText);
                        }
                    }
                }
                bm.fermataOk = safeCallBool(gpcoreBase + RVA_MASTERBAR_HASFERMATA,
                                            (const void *)mb, bm.hasFermata);
                // task-50: anacrusis / free-time flags
                {
                    bool ana = false, ft = false;
                    bool aOk = safeCallBool(gpcoreBase + RVA_MASTERBAR_HASANACRUSIS, (const void *)mb, ana);
                    bool fOk = safeCallBool(gpcoreBase + RVA_MASTERBAR_HASFREETIME, (const void *)mb, ft);
                    if (aOk && fOk) {
                        bm.flagsOk = true;
                        bm.hasAnacrusis = ana;
                        bm.hasFreeTime = ft;
                    }
                }
                // Batch 2-B1: repeat / alternate endings / directions readback
                {
                    bool rs = false, re = false;
                    uint32_t rc = 0;
                    bool rOk = safeCallBool(gpcoreBase + RVA_MASTERBAR_HASREPEATSTART, (const void *)mb, rs) &&
                               safeCallBool(gpcoreBase + RVA_MASTERBAR_HASREPEATEND, (const void *)mb, re) &&
                               safeCallU32(gpcoreBase + RVA_MASTERBAR_REPEATCOUNT, (const void *)mb, rc);
                    if (rOk) {
                        bm.repeatOk = true;
                        bm.repeatStart = rs;
                        bm.repeatEnd = re;
                        bm.repeatCount = rc;
                    }
                    int32_t am = 0;
                    if (safeCallI32(gpcoreBase + RVA_MASTERBAR_ALTENDINGMASK, (const void *)mb, am)) {
                        bm.altEndingsOk = true;
                        bm.alternateEndingMask = (uint32_t)am;
                    }
                    if (mtForDirections) {
                        std::set<int> ds;
                        if (safeCallHiddenSecondU32(gpcoreBase + RVA_MASTERTRACK_DIRECTIONSATBAR,
                                                    (const void *)mtForDirections, (void *)&ds, (uint32_t)i)) {
                            bm.directionsOk = true;
                            for (std::set<int>::const_iterator it = ds.begin(); it != ds.end(); ++it)
                                bm.directions.push_back(*it);
                        } else {
                            // Fallback: read the same 19-slot table directly (MasterTrackImpl+0x24..).
                            uintptr_t impl = 0;
                            if (safeCopy(&impl, (const void *)(mtForDirections + 0x20), 8) && impl >= 0x10000) {
                                bool okAll = true;
                                for (int mark = 0; mark < 19; ++mark) {
                                    int32_t slot = 0;
                                    if (!safeCopy(&slot, (const void *)(impl + 0x24 + (uintptr_t)mark * 4), 4)) {
                                        okAll = false;
                                        break;
                                    }
                                    if (slot == (int32_t)i) bm.directions.push_back(mark);
                                }
                                bm.directionsOk = okAll;
                            }
                        }
                    }
                }
                s.barMeta.push_back(bm);
            }
            // MasterBar list is the authoritative global bar count.
            s.globalBarCount = (uint32_t)mbs.size();
        } else {
            // Fail closed: without MasterBars we cannot report TripletFeel.
            snapshotFail(s, "score_read_failed", "masterbars_unreadable");
            return false;
        }
    }

    // ---- task-50: global Tempo automations (no tempoValue/tempoUnit/tempoManager)
    if (!partial) {
        uintptr_t mt = 0;
        if (readMasterTrackPtr(gpcoreBase, ci.score, mt)) {
            std::string tdetail;
            if (readTempoAutomations(gpcoreBase, mt, s.tempoAutomations, tdetail)) {
                s.tempoOk = true;
                s.tempoDetail = tdetail; // includes candidate that worked (read-only debug)
            } else {
                s.tempoOk = false;
                s.tempoDetail = tdetail;
            }
        } else {
            s.tempoOk = false;
            s.tempoDetail = "mastertrack_unreadable";
        }
    }

    uint32_t trackCountCall = 0;
    if (!safeCallU32(gpcoreBase + RVA_SCORE_TRACKCOUNT, (const void *)ci.score, trackCountCall)) {
        snapshotFail(s, "score_read_failed", "trackCount_call_failed");
        return false;
    }
    uintptr_t tracksVecPtr = 0;
    VecRaw tv;
    if (!safeCallPtr(gpcoreBase + RVA_SCORE_TRACKS, (const void *)ci.score, tracksVecPtr) ||
        !readVecRaw(tracksVecPtr, tv)) {
        snapshotFail(s, "score_read_failed", "tracks_vector_unreadable");
        return false;
    }
    size_t nTracks = vecCount16(tv);
    if ((size_t)trackCountCall != nTracks)
        s.countMismatch = true;
    if (partial && nTracks != reuseBase->tracks.size()) {
        snapshotFail(s, "partial_reuse_mismatch", "track count changed");
        return false;
    }

    std::vector<std::string> names;
    if (!partial) {
        std::string nameErr;
        if (!readTracksNames(gpcoreBase, ci.score, names, nameErr)) {
            snapshotFail(s, "score_read_failed", nameErr);
            return false;
        }
        if (names.size() != nTracks)
            s.countMismatch = true;
    }

    // Pre-index reuseBase beats and filtered placeholders for O(1) untouched copy.
    std::vector<std::pair<size_t, size_t>> baseTrackBeats;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::pair<size_t, size_t>> baseBarBeats;
    std::vector<std::vector<Snapshot::PlaceholderKey>> baseTrackPh;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::vector<Snapshot::PlaceholderKey>> baseBarPh;
    if (partial) {
        baseTrackBeats.assign(nTracks, std::make_pair((size_t)0, (size_t)0));
        baseTrackPh.resize(nTracks);
        s.beats.reserve(reuseBase->beats.size() + 64);
        size_t i = 0;
        while (i < reuseBase->beats.size()) {
            uint32_t tk = reuseBase->beats[i].track;
            size_t j = i + 1;
            while (j < reuseBase->beats.size() && reuseBase->beats[j].track == tk)
                ++j;
            if (tk < nTracks)
                baseTrackBeats[tk] = std::make_pair(i, j);
            if (filter->trackDirty(tk)) {
                size_t bi0 = i;
                while (bi0 < j) {
                    uint32_t st = reuseBase->beats[bi0].staff;
                    uint32_t br = reuseBase->beats[bi0].bar;
                    size_t bi1 = bi0 + 1;
                    while (bi1 < j && reuseBase->beats[bi1].staff == st && reuseBase->beats[bi1].bar == br)
                        ++bi1;
                    baseBarBeats[std::make_tuple(tk, st, br)] = std::make_pair(bi0, bi1);
                    bi0 = bi1;
                }
            }
            i = j;
        }
        for (size_t pi = 0; pi < reuseBase->filteredPlaceholders.size(); ++pi) {
            const Snapshot::PlaceholderKey &pk = reuseBase->filteredPlaceholders[pi];
            if (pk.track < nTracks) {
                if (filter->trackDirty(pk.track))
                    baseBarPh[std::make_tuple(pk.track, pk.staff, pk.bar)].push_back(pk);
                else
                    baseTrackPh[pk.track].push_back(pk);
            }
        }
    }

    s.tracks.reserve(nTracks);
    for (size_t ti = 0; ti < nTracks; ++ti) {
        uintptr_t track = 0;
        if (!readSharedPtrRaw(tv.begin, ti, track) || track < 0x10000) {
            snapshotFail(s, "score_read_failed", "track_ptr_invalid");
            return false;
        }
        if (partial && !filter->trackDirty(ti)) {
            if (reuseBase->tracks[ti].rawPtr != track) {
                snapshotFail(s, "partial_reuse_mismatch", "untouched track pointer changed");
                return false;
            }
            TrackMeta tm = reuseBase->tracks[ti];
            s.totalStaves += tm.staffCount;
            for (size_t k = 0; k < tm.staffBarCounts.size(); ++k) {
                s.totalStaffBars += (uint64_t)tm.staffBarCounts[k];
                if (tm.staffBarCounts[k] > s.globalBarCount)
                    s.globalBarCount = tm.staffBarCounts[k];
            }
            s.totalBeats += tm.beatCount;
            s.totalNotes += tm.noteCount;
            auto span = baseTrackBeats[ti];
            for (size_t bi0 = span.first; bi0 < span.second; ++bi0)
                s.beats.push_back(reuseBase->beats[bi0]);
            for (size_t pi = 0; pi < baseTrackPh[ti].size(); ++pi) {
                s.filteredPlaceholders.push_back(baseTrackPh[ti][pi]);
                s.filteredEmptyPlaceholderBeats++;
            }
            s.tracks.push_back(std::move(tm));
            continue;
        }
        TrackMeta tm;
        tm.index = (uint32_t)ti;
        tm.rawPtr = track;
        tm.rawName = partial ? reuseBase->tracks[ti].rawName : ((ti < names.size()) ? names[ti] : std::string());
        tm.name = partial ? reuseBase->tracks[ti].name : stripTrackIndexPrefix(tm.rawName, ti);
        // Batch 2-B2: authoritative track-level lyrics (Track::lyrics() = embedded Lyrics*)
        {
            uintptr_t lp = 0;
            if (safeCallPtr(gpcoreBase + RVA_TRACK_LYRICS, (const void *)track, lp) && lp >= 0x10000) {
                bool ok = true;
                for (int li = 0; ok && li < 5; ++li) {
                    std::string s;
                    if (!readMsvcString(lp + 0x08 + (size_t)li * 0x20, s)) { ok = false; break; }
                    tm.lyrics.text[li] = s;
                }
                for (int li = 0; ok && li < 5; ++li) {
                    uint32_t off = 0;
                    if (!safeCopy(&off, (const void *)(lp + 0xA8 + (size_t)li * 4), 4)) { ok = false; break; }
                    tm.lyrics.offset[li] = off;
                }
                unsigned char db = 0;
                if (ok && safeCopy(&db, (const void *)(lp + 0xBC), 1))
                    tm.lyrics.dispatched = db != 0;
                else
                    ok = false;
                tm.lyrics.ok = ok;
            }
        }
        {
            uintptr_t sp = 0;
            if (safeCallPtr(gpcoreBase + 0x33E950, (const void *)track, sp) && sp >= 0x10000)
                readMsvcString(sp, tm.shortName);
        }
        {
            uintptr_t cp = 0;
            if (safeCallPtr(gpcoreBase + 0x33E610, (const void *)track, cp) && cp >= 0x10000) {
                unsigned char rgb[3] = {0, 0, 0};
                if (safeCopy(rgb, (const void *)cp, 3)) {
                    tm.colorOk = true; tm.colorR = rgb[0]; tm.colorG = rgb[1]; tm.colorB = rgb[2];
                }
            }
            int iv = 0;
            if (safeCallI32(gpcoreBase + 0x33E7A0, (const void *)track, iv)) { tm.iconOk = true; tm.iconId = iv; }
            uintptr_t mp = 0;
            if (safeCallPtr(gpcoreBase + 0x33BCD0, (const void *)track, mp) && mp >= 0x10000) {
                int a = 0, b = 0, c = 0; bool f = false;
                if (safeCallI32(gpcoreBase + 0x39FCD0, (const void *)mp, a) &&
                    safeCallI32(gpcoreBase + 0x39FCE0, (const void *)mp, b) &&
                    safeCallI32(gpcoreBase + 0x39FCF0, (const void *)mp, c) &&
                    safeCallBool(gpcoreBase + 0x39FCC0, (const void *)mp, f)) {
                    tm.midiOk = true; tm.midiPort = a; tm.midiPrimary = b; tm.midiSecondary = c; tm.midiForce = f;
                }
            }
            float fv = 0.0f;
            if (safeCallFloat(gpcoreBase + 0x33E960, (const void *)track, fv)) { tm.volumeOk = true; tm.volume = fv; }
            if (safeCallFloat(gpcoreBase + 0x33E7F0, (const void *)track, fv)) { tm.panOk = true; tm.pan = fv; }
            {
                uintptr_t cs = 0;
                if (safeCallPtr(gpcoreBase + 0x33E4E0, (const void *)track, cs) && cs >= 0x10000) {
                    bool ok = true;
                    for (unsigned ci = 0; ci < 16; ++ci) {
                        float pv = 0.0f;
                        if (!safeCallFloatU32(gpcoreBase + 0x39C9E0, (const void *)cs, ci, pv)) { ok = false; break; }
                        tm.channelStrip.push_back(pv);
                    }
                    tm.channelStripOk = ok;
                }
            }
        }

        // M2.5: instrument type + stringed classification (for stringNumber).
        uint32_t typeRaw = 0;
        VecRaw drumArts;
        bool drumArtsOk = false;
        if (safeCallU32(gpcoreBase + RVA_TRACK_TYPE, (const void *)track, typeRaw)) {
            tm.instrumentType = typeRaw;
            tm.instrumentTypeOk = true;
            bool isStr = false;
            if (safeCallBool(gpcoreBase + RVA_INSTRUMENTSET_ISSTRINGED, (const void *)(uintptr_t)typeRaw, isStr))
                tm.stringed = isStr;
            bool isPit = false;
            if (safeCallBool(gpcoreBase + RVA_INSTRUMENTSET_ISPITCHED, (const void *)(uintptr_t)typeRaw, isPit)) {
                tm.pitched = isPit;
                tm.pitchedOk = true;
            }
            bool isKit = false;
            if (safeCallBool(gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                             (const void *)(uintptr_t)typeRaw, isKit)) {
                tm.percussion = isKit;
                tm.percussionOk = true;
            }
            if (isKit) {
                uintptr_t iset = 0, artVecPtr = 0;
                if (safeCallPtr(gpcoreBase + RVA_TRACK_INSTRUMENTSET, (const void *)track, iset) && iset >= 0x10000 &&
                    safeCallPtr(gpcoreBase + RVA_INSTRUMENTSET_ARTICULATIONS, (const void *)iset, artVecPtr) &&
                    artVecPtr >= 0x10000 && readVecRaw(artVecPtr, drumArts) &&
                    (drumArts.end - drumArts.begin) % 8 == 0)
                    drumArtsOk = true;
            }
        }

        uint32_t staffCountCall = 0;
        if (!safeCallU32(gpcoreBase + RVA_TRACK_STAFFCOUNT, (const void *)track, staffCountCall)) {
            snapshotFail(s, "score_read_failed", "staffCount_call_failed");
            return false;
        }
        uintptr_t stavesVecPtr = 0;
        VecRaw sv;
        if (!safeCallPtr(gpcoreBase + RVA_TRACK_STAVES, (const void *)track, stavesVecPtr) ||
            !readVecRaw(stavesVecPtr, sv)) {
            snapshotFail(s, "score_read_failed", "staves_vector_unreadable");
            return false;
        }
        size_t nStaves = vecCount16(sv);
        tm.staffCount = (uint32_t)nStaves;
        if (nStaves != (size_t)staffCountCall)
            s.countMismatch = true;
        s.totalStaves += (uint32_t)nStaves;

        for (size_t si = 0; si < nStaves; ++si) {
            uintptr_t staff = 0;
            if (!readSharedPtrRaw(sv.begin, si, staff) || staff < 0x10000) {
                s.nullStaff++;
                snapshotFail(s, "score_read_failed", "staff_ptr_invalid");
                return false;
            }
            {
                StaffTuningMeta stm;
                if (readTuningMeta(gpcoreBase, staff, stm)) {
                    tm.staffTunings.push_back(stm);
                    tm.tuningSupported = true;
                } else {
                    tm.staffTunings.push_back(StaffTuningMeta());
                }
            }
            // Batch 2-B3: Staff::diagramCollection() item list (for resolving Beat chord ids)
            VecRaw dcolItems;
            dcolItems.begin = dcolItems.end = dcolItems.cap = 0;
            bool dcolOk = false;
            {
                uintptr_t dcolPtr = 0;
                if (safeCallPtr(gpcoreBase + RVA_STAFF_DIAGRAM_COLLECTION, (const void *)staff, dcolPtr) &&
                    dcolPtr >= 0x10000) {
                    uintptr_t dcolImpl = 0;
                    if (readU64(dcolPtr + 0x10, dcolImpl) && dcolImpl >= 0x10000 &&
                        readVecRaw(dcolImpl, dcolItems) && dcolItems.end >= dcolItems.begin) {
                        dcolOk = true;
                    }
                }
            }
            uint32_t barCountCall = 0;
            if (!safeCallU32(gpcoreBase + RVA_STAFF_BARCOUNT, (const void *)staff, barCountCall)) {
                snapshotFail(s, "score_read_failed", "staff_barCount_call_failed");
                return false;
            }
            uintptr_t barsVecPtr = 0;
            VecRaw bv;
            if (!safeCallPtr(gpcoreBase + RVA_STAFF_BARS, (const void *)staff, barsVecPtr) ||
                !readVecRaw(barsVecPtr, bv)) {
                snapshotFail(s, "score_read_failed", "bars_vector_unreadable");
                return false;
            }
            size_t nBars = vecCount16(bv);
            if (nBars != (size_t)barCountCall)
                s.countMismatch = true;
            if (partial && (si >= reuseBase->tracks[ti].staffBarCounts.size() ||
                            nBars != (size_t)reuseBase->tracks[ti].staffBarCounts[si])) {
                snapshotFail(s, "partial_reuse_mismatch", "staff bar count changed");
                return false;
            }
            tm.staffBarCounts.push_back((uint32_t)nBars);
            if ((uint32_t)nBars > s.globalBarCount)
                s.globalBarCount = (uint32_t)nBars;
            s.totalStaffBars += (uint64_t)nBars;

            for (size_t bi = 0; bi < nBars; ++bi) {
                if (partial && !filter->barDirty((uint32_t)(bi + 1))) {
                    auto bkey = std::make_tuple((uint32_t)ti, (uint32_t)(si + 1), (uint32_t)(bi + 1));
                    auto itb = baseBarBeats.find(bkey);
                    if (itb != baseBarBeats.end()) {
                        for (size_t k = itb->second.first; k < itb->second.second; ++k) {
                            const BeatSample &ob = reuseBase->beats[k];
                            tm.beatCount += 1;
                            s.totalBeats += 1;
                            tm.noteCount += (uint64_t)ob.notes.size();
                            s.totalNotes += (uint64_t)ob.notes.size();
                            s.beats.push_back(ob);
                        }
                    }
                    auto itp = baseBarPh.find(bkey);
                    if (itp != baseBarPh.end()) {
                        for (size_t pk = 0; pk < itp->second.size(); ++pk) {
                            s.filteredPlaceholders.push_back(itp->second[pk]);
                            s.filteredEmptyPlaceholderBeats++;
                        }
                    }
                    continue;
                }
                uintptr_t bar = 0;
                if (!readSharedPtrRaw(bv.begin, bi, bar) || bar < 0x10000) {
                    s.nullBar++;
                    snapshotFail(s, "score_read_failed", "bar_ptr_invalid");
                    return false;
                }
                uint32_t voiceCountCall = 0;
                if (!safeCallU32(gpcoreBase + RVA_BAR_VOICECOUNT, (const void *)bar, voiceCountCall)) {
                    snapshotFail(s, "score_read_failed", "bar_voiceCount_call_failed");
                    return false;
                }
                if (voiceCountCall != 4)
                    s.countMismatch = true;
                uintptr_t voicesPtr = 0;
                if (!safeCallPtr(gpcoreBase + RVA_BAR_VOICES, (const void *)bar, voicesPtr) ||
                    voicesPtr < 0x10000) {
                    snapshotFail(s, "score_read_failed", "bar_voices_call_failed");
                    return false;
                }
                uint64_t voices[8] = {0, 0, 0, 0, 0, 0, 0, 0};
                if (!safeCopy(voices, (const void *)voicesPtr, sizeof(voices))) {
                    snapshotFail(s, "score_read_failed", "bar_voices_unreadable");
                    return false;
                }

                for (int vi = 0; vi < 4; ++vi) {
                    uintptr_t voice = (uintptr_t)voices[vi * 2];
                    if (voice < 0x10000) {
                        s.nullVoice++;
                        continue; // empty voice slot
                    }
                    uintptr_t beatsVecPtr = 0;
                    VecRaw bev;
                    if (!safeCallPtr(gpcoreBase + RVA_VOICE_BEATS, (const void *)voice, beatsVecPtr) ||
                        !readVecRaw(beatsVecPtr, bev)) {
                        snapshotFail(s, "score_read_failed", "voice_beats_unreadable");
                        return false;
                    }
                    size_t nBeats = vecCount16(bev);
                    uint32_t beatCountCall = 0;
                    if (!safeCallU32(gpcoreBase + RVA_VOICE_BEATCOUNT, (const void *)voice, beatCountCall)) {
                        snapshotFail(s, "score_read_failed", "voice_beatCount_call_failed");
                        return false;
                    }
                    if ((size_t)beatCountCall != nBeats)
                        s.countMismatch = true;

                    for (size_t bj = 0; bj < nBeats; ++bj) {
                        uintptr_t beat = 0;
                        if (!readSharedPtrRaw(bev.begin, bj, beat) || beat < 0x10000) {
                            s.nullBeat++;
                            snapshotFail(s, "score_read_failed", "beat_ptr_invalid");
                            return false;
                        }
                        BeatSample bs;
                        bs.track = (uint32_t)ti;
                        bs.staff = (uint32_t)(si + 1);
                        bs.bar = (uint32_t)(bi + 1);
                        bs.voice = (uint32_t)(vi + 1);
                        bs.beatPtr = beat;
                        bs.voicePtr = voice;
                        bs.beat = (uint32_t)bj;
                        // Batch 2-B3: Beat::chord() -> item id, resolve against Staff::diagramCollection()
                        {
                            uintptr_t qref = 0;
                            if (safeCallPtr(gpcoreBase + RVA_BEAT_CHORD, (const void *)beat, qref) && qref >= 0x10000) {
                                std::string cid;
                                if (readQStringValue(qref, cid)) {
                                    bs.chordOk = true;
                                    bs.chordId = cid;
                                    if (!cid.empty() && dcolOk) {
                                        size_t nitems = (size_t)((dcolItems.end - dcolItems.begin) / 16);
                                        for (size_t ci = 0; ci < nitems && !bs.chordResolved; ++ci) {
                                            uintptr_t item = 0;
                                            if (!readSharedPtrRaw(dcolItems.begin, ci, item) || item < 0x10000) continue;
                                            uintptr_t itemImpl = 0;
                                            if (!readU64(item + 0x08, itemImpl) || itemImpl < 0x10000) continue;
                                            uintptr_t entryImpl = 0; // embedded DiagramEntry impl at itemImpl+0x20
                                            if (!readU64(itemImpl + 0x20, entryImpl) || entryImpl < 0x10000) continue;
                                            std::string eid;
                                            if (!readQStringValue(entryImpl + 0xE0, eid) || eid != cid) continue;
                                            bs.chordResolved = true;
                                            readQStringValue(entryImpl + 0x10, bs.chordName); // DiagramEntry impl: Chord at +0, name at Chord+0x10
                                            uintptr_t dg = entryImpl + 0x50; // Diagram at +0x50
                                            uintptr_t dgImpl = 0;
                                            if (readU64(dg + 0x10, dgImpl) && dgImpl >= 0x10000) {
                                                uint32_t fcs = 0, scs = 0, bf = 0;
                                                if (safeCopy(&fcs, (const void *)(dgImpl + 0x00), 4)) bs.chordFretCount = fcs;
                                                if (safeCopy(&scs, (const void *)(dgImpl + 0x04), 4)) bs.chordStringCount = scs;
                                                if (safeCopy(&bf, (const void *)(dgImpl + 0x08), 4)) bs.chordBaseFret = bf;
                                            }
                                            unsigned char bShowName = 0, bShowDiag = 0, bShowFing = 0;
                                            if (safeCopy(&bShowName, (const void *)(dg + 0x4c), 1)) bs.chordShowName = bShowName != 0;
                                            if (safeCopy(&bShowDiag, (const void *)(dg + 0x4d), 1)) bs.chordShowDiagram = bShowDiag != 0;
                                            if (safeCopy(&bShowFing, (const void *)(dg + 0x4e), 1)) bs.chordShowFingering = bShowFing != 0;
                                            VecRaw fv;
                                            fv.begin = fv.end = fv.cap = 0;
                                            if (readVecRaw(dg + 0x18, fv) && fv.end >= fv.begin) {
                                                size_t nf = (size_t)((fv.end - fv.begin) / 4);
                                                for (size_t fi = 0; fi < nf; ++fi) {
                                                    uint32_t fraw = 0;
                                                    if (!safeCopy(&fraw, (const void *)(fv.begin + fi * 4), 4)) break;
                                                    bs.chordFrets.push_back(fraw == 0xFFFFFFFFu ? -1 : (int32_t)fraw);
                                                }
                                            }
                                            bs.chordEmpty = true;
                                            for (size_t fi = 0; fi < bs.chordFrets.size(); ++fi)
                                                if (bs.chordFrets[fi] != -1) { bs.chordEmpty = false; break; }
                                            VecRaw bev;
                                            bev.begin = bev.end = bev.cap = 0;
                                            if (readVecRaw(dg + 0x50, bev) && bev.end >= bev.begin) {
                                                size_t nb = (size_t)((bev.end - bev.begin) / 4);
                                                for (size_t bi2 = 0; bi2 < nb; ++bi2) {
                                                    uint32_t en = 0;
                                                    if (!safeCopy(&en, (const void *)(bev.begin + bi2 * 4), 4)) break;
                                                    if (en != 0) bs.chordBarres.push_back((int)bi2 + 1);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        bs.placeholderOk = safeCallBool(gpcoreBase + RVA_BEAT_ISPLACEHOLDER,
                                                        (const void *)beat, bs.placeholder);
                        bs.restOk = safeCallBool(gpcoreBase + RVA_BEAT_ISREST,
                                                 (const void *)beat, bs.rest);
                        bs.hasFreeTextOk = safeCallBool(gpcoreBase + RVA_BEAT_HASFREETEXT,
                                                        (const void *)beat, bs.hasFreeText);
                        if (!bs.placeholderOk || !bs.restOk || !bs.hasFreeTextOk) {
                            snapshotFail(s, "score_read_failed", "beat_flag_call_failed");
                            return false;
                        }
                        if (bs.hasFreeText) {
                            uintptr_t sp = 0;
                            if (!safeCallPtr(gpcoreBase + RVA_BEAT_FREETEXT,
                                             (const void *)beat, sp) || sp < 0x10000) {
                                snapshotFail(s, "score_read_failed", "freeText_call_failed");
                                return false;
                            }
                            if (!readMsvcString(sp, bs.freeText)) {
                                snapshotFail(s, "score_read_failed", "freeText_read_failed");
                                return false;
                            }
                        }
                        bs.freeTextOk = true;
                        // Step 2 prework: hidden beat fields (additive, not in revision)
                        {
                            uintptr_t dynPtr = 0;
                            if (safeCallPtr(gpcoreBase + RVA_BEAT_DYNAMIC, (const void *)beat, dynPtr) &&
                                dynPtr >= 0x10000) {
                                int32_t dv = 0;
                                if (safeCallI32(gpcoreBase + RVA_NOTE_DYNAMIC_VALUE, (const void *)dynPtr, dv)) {
                                    bs.dynamicRaw = dv;
                                    bs.dynamicOk = true;
                                }
                            }
                            int32_t ot = 0;
                            if (safeCallI32(gpcoreBase + RVA_BEAT_OTTAVIA, (const void *)beat, ot)) {
                                bs.ottaviaRaw = ot;
                                bs.ottaviaOk = true;
                            }
                            int32_t si = 0;
                            if (safeCallI32(gpcoreBase + RVA_BEAT_SOUNDINDEX, (const void *)beat, si)) {
                                bs.soundIndex = si;
                                bs.soundIndexOk = true;
                            }
                            bool lo = false, ld = false;
                            bool loOk = safeCallBool(gpcoreBase + RVA_BEAT_LEGATO_ORIGIN, (const void *)beat, lo);
                            bool ldOk = safeCallBool(gpcoreBase + RVA_BEAT_LEGATO_DEST, (const void *)beat, ld);
                            if (loOk && ldOk) {
                                bs.legatoOrigin = lo;
                                bs.legatoDestination = ld;
                                bs.legatoOk = true;
                            }
                            bool dead = false, deadSlap = false;
                            bool deadAOk = safeCallBool(gpcoreBase + RVA_BEAT_ISDEAD, (const void *)beat, dead);
                            bool deadBOk = safeCallBool(gpcoreBase + RVA_BEAT_ISDEADSLAPPED, (const void *)beat, deadSlap);
                            if (deadAOk && deadBOk) {
                                bs.dead = dead;
                                bs.deadSlapped = deadSlap;
                                bs.deadOk = true;
                            }
                            // task-56 second-batch beat effects
                            {
                                int32_t v = 0;
                                bs.pickStrokeOk = safeCallI32(gpcoreBase + RVA_BEAT_PICKSTROKE, (const void *)beat, v);
                                if (bs.pickStrokeOk) bs.pickStroke = v;
                                bool b = false;
                                bs.pickStrokedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISPICKSTROKED, (const void *)beat, b);
                                if (bs.pickStrokedOk) bs.pickStroked = b;
                                bs.golpeOk = safeCallI32(gpcoreBase + RVA_BEAT_GOLPE, (const void *)beat, v);
                                if (bs.golpeOk) bs.golpe = v;
                                bs.hasGolpeOk = safeCallBool(gpcoreBase + RVA_BEAT_HASGOLPE, (const void *)beat, b);
                                if (bs.hasGolpeOk) bs.hasGolpe = b;
                                bs.faddingOk = safeCallI32(gpcoreBase + RVA_BEAT_FADDING, (const void *)beat, v);
                                if (bs.faddingOk) bs.fadding = v;
                                bs.hasFaddingOk = safeCallBool(gpcoreBase + RVA_BEAT_HASFADDING, (const void *)beat, b);
                                if (bs.hasFaddingOk) bs.hasFadding = b;
                                bs.wahOk = safeCallI32(gpcoreBase + RVA_BEAT_WAH, (const void *)beat, v);
                                if (bs.wahOk) bs.wah = v;
                                bs.hasWahOk = safeCallBool(gpcoreBase + RVA_BEAT_HASWAH, (const void *)beat, b);
                                if (bs.hasWahOk) bs.hasWah = b;
                                bs.slashedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISSLASHED, (const void *)beat, b);
                                if (bs.slashedOk) bs.slashed = b;
                                bs.hasTimerOk = safeCallBool(gpcoreBase + RVA_BEAT_HASTIMER, (const void *)beat, b);
                                if (bs.hasTimerOk) bs.hasTimer = b;
                                bs.timerOk = safeCallI32(gpcoreBase + RVA_BEAT_TIMER, (const void *)beat, v);
                                if (bs.timerOk) bs.timer = v;
                                bs.slappedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISSLAPPED, (const void *)beat, b);
                                if (bs.slappedOk) bs.slapped = b;
                                bs.poppedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISPOPPED, (const void *)beat, b);
                                if (bs.poppedOk) bs.popped = b;
                                bs.wideVibratoOk = safeCallI32(gpcoreBase + RVA_BEAT_WIDEVIBRATO, (const void *)beat, v);
                                if (bs.wideVibratoOk) bs.wideVibrato = v;
                                bs.hasWideVibratoOk = safeCallBool(gpcoreBase + RVA_BEAT_HASWIDEVIBRATO, (const void *)beat, b);
                                if (bs.hasWideVibratoOk) bs.hasWideVibrato = b;
                                bs.hasCompleteLegatoOk = safeCallBool(gpcoreBase + RVA_BEAT_HASCOMPLETELEGATO, (const void *)beat, b);
                                if (bs.hasCompleteLegatoOk) bs.hasCompleteLegato = b;
                                bs.arpeggioOk = safeCallI32(gpcoreBase + RVA_BEAT_ARPEGGIO, (const void *)beat, v);
                                if (bs.arpeggioOk) bs.arpeggio = v;
                                bs.hasArpeggioOk = safeCallBool(gpcoreBase + RVA_BEAT_HASARPEGGIO, (const void *)beat, b);
                                if (bs.hasArpeggioOk) bs.hasArpeggio = b;
                                bs.brushOk = safeCallI32(gpcoreBase + RVA_BEAT_BRUSH, (const void *)beat, v);
                                if (bs.brushOk) bs.brush = v;
                                bs.isBrushedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISBRUSHED, (const void *)beat, b);
                                if (bs.isBrushedOk) bs.isBrushed = b;
                                bs.rasgueadoOk = safeCallI32(gpcoreBase + RVA_BEAT_RASGUEADO, (const void *)beat, v);
                                if (bs.rasgueadoOk) bs.rasgueado = v;
                                bs.hasRasgueadoOk = safeCallBool(gpcoreBase + RVA_BEAT_HASRASGUEADO, (const void *)beat, b);
                                if (bs.hasRasgueadoOk) bs.hasRasgueado = b;
                                // task-63 A2: grace readback
                                bs.graceTypeOk = safeCallI32(gpcoreBase + RVA_BEAT_GRACETYPE, (const void *)beat, v);
                                if (bs.graceTypeOk) bs.graceType = v;
                                bs.isGracedOk = safeCallBool(gpcoreBase + RVA_BEAT_ISGRACED, (const void *)beat, b);
                                if (bs.isGracedOk) bs.isGraced = b;
                                uint32_t gc = 0;
                                bs.graceBeatCountOk = safeCallU32(gpcoreBase + RVA_BEAT_GRACEBEATCOUNT, (const void *)beat, gc);
                                if (bs.graceBeatCountOk) bs.graceBeatCount = gc;
                                // Track B: tremolo & whammy readback
                                bool ht = false;
                                bs.tremoloOk = safeCallBool(gpcoreBase + RVA_BEAT_HASTREMOLO, (const void *)beat, ht);
                                if (bs.tremoloOk) {
                                    bs.hasTremolo = ht;
                                    if (ht) {
                                        uintptr_t tp = 0;
                                        int32_t tn = 0, td = 1;
                                        if (safeCallPtr(gpcoreBase + RVA_BEAT_TREMOLO, (const void *)beat, tp) &&
                                            tp >= 0x10000 && readRationalPair(amutilsBase, tp, tn, td)) {
                                            bs.tremoloNum = tn; bs.tremoloDen = td;
                                        }
                                    }
                                }
                                bool hw = false;
                                bs.whammyOk = safeCallBool(gpcoreBase + RVA_BEAT_HASWHAMMY, (const void *)beat, hw);
                                if (bs.whammyOk) {
                                    bs.hasWhammyBar = hw;
                                    if (hw) {
                                        int32_t wt = 0;
                                        bool we = false;
                                        if (safeCallI32(gpcoreBase + RVA_BEAT_WHAMMY_TYPE, (const void *)beat, wt))
                                            bs.whammyBarType = wt;
                                        if (safeCallBool(gpcoreBase + RVA_BEAT_WHAMMY_EXTEND, (const void *)beat, we))
                                            bs.whammyBarExtend = we;
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_ORIGIN_VAL, (const void *)beat, bs.whammyVals[0]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_MID_VAL, (const void *)beat, bs.whammyVals[1]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_DEST_VAL, (const void *)beat, bs.whammyVals[2]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_ORIGIN_OFF, (const void *)beat, bs.whammyVals[3]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_MID_OFF1, (const void *)beat, bs.whammyVals[4]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_MID_OFF2, (const void *)beat, bs.whammyVals[5]);
                                        safeCallFloat(gpcoreBase + RVA_BEAT_WHAMMY_DEST_OFF, (const void *)beat, bs.whammyVals[6]);
                                    }
                                }
                            }
                        }
                        // M2.5: rhythm / duration / dots / tuplet
                        {
                            uintptr_t rvPtr = 0;
                            if (!safeCallPtr(gpcoreBase + RVA_BEAT_RHYTHM, (const void *)beat, rvPtr) ||
                                rvPtr < 0x10000) {
                                snapshotFail(s, "score_read_failed", "beat_rhythm_call_failed");
                                return false;
                            }
                            uint32_t rvValue = 0, rvDots = 0;
                            bool hasTup = false;
                            uintptr_t pairPtr = 0, lenPtr = 0;
                            int32_t num = 0, den = 0;
                            if (!safeCallU32(gpcoreBase + RVA_RV_GETNOTEValue, (const void *)rvPtr, rvValue) ||
                                !safeCallU32(gpcoreBase + RVA_RV_GETAUGDOT, (const void *)rvPtr, rvDots) ||
                                !safeCallBool(gpcoreBase + RVA_RV_HASPRIMTUPLET, (const void *)rvPtr, hasTup) ||
                                !safeCallPtr(gpcoreBase + RVA_RV_GETPRIMTUPLET, (const void *)rvPtr, pairPtr) ||
                                !safeCallPtr(gpcoreBase + RVA_RV_GETLENGTH, (const void *)rvPtr, lenPtr) ||
                                !readRationalPair(amutilsBase, lenPtr, num, den)) {
                                snapshotFail(s, "score_read_failed", "beat_rhythm_field_call_failed");
                                return false;
                            }
                            uint8_t tupNum = 0, tupDen = 0;
                            {
                                // Direct byte read at RhythmValue +0x08/+0x09 (Primary) so readback
                                // never depends solely on getter flags.
                                unsigned char p2[2] = {0, 0};
                                if (safeCopy(p2, (const void *)(rvPtr + 0x08), 2)) {
                                    if (p2[0] > 0 && p2[1] > 0 && !(p2[0] == 1 && p2[1] == 1)) {
                                        hasTup = true;
                                        tupNum = p2[0];
                                        tupDen = p2[1];
                                    } else if (hasTup && pairPtr >= 0x10000) {
                                        unsigned char b2[2] = {0, 0};
                                        if (safeCopy(b2, (const void *)pairPtr, 2)) {
                                            tupNum = b2[0];
                                            tupDen = b2[1];
                                        }
                                    }
                                }
                            }
                            {
                                // Use the secondary ratio pair directly: hasSecondaryTuplet()
                                // can return false in this build while getLength() already
                                // applies the 5:4 secondary (observed on the fixture).
                                unsigned char s2[2] = {0, 0};
                                // getSecondaryTupletRatio() is `return this + 0x0a`; read the
                                // pair directly (same layout as the getter, no call ABI risk).
                                if (safeCopy(s2, (const void *)(rvPtr + 0x0a), 2) &&
                                    s2[0] > 0 && s2[1] > 0 && !(s2[0] == 1 && s2[1] == 1)) {
                                    bs.hasSecondaryTuplet = true;
                                    bs.secondaryNum = s2[0]; bs.secondaryDen = s2[1];
                                }
                            }
                            bs.rhythmValue = rvValue;
                            bs.dots = rvDots;
                            bs.hasTuplet = hasTup;
                            bs.tupletNum = tupNum;
                            bs.tupletDen = tupDen;
                            // RhythmValue::getLength() is expressed in quarter-note units
                            // (1/1 = quarter; verified against GPIF bars 19-26). Convert
                            // to a whole-note fraction: num / (den*4), reduced.
                            {
                                int64_t dn = (int64_t)num, dd = (int64_t)den * 4;
                                int64_t aa = dn < 0 ? -dn : dn, bb = dd;
                                while (bb) { int64_t tt = aa % bb; aa = bb; bb = tt; }
                                if (aa > 0) { dn /= aa; dd /= aa; }
                                if (dd <= 0 || dd > INT32_MAX || dn < 0 || dn > INT32_MAX) {
                                    snapshotFail(s, "score_read_failed", "beat_rhythm_duration_unexpected");
                                    return false;
                                }
                                bs.durationNum = (int32_t)dn;
                                bs.durationDen = (int32_t)dd;
                            }
                            bs.rhythmName = rhythmNameFromDuration(bs.durationNum, bs.durationDen, rvDots, hasTup,
                                                                   tupNum, tupDen, bs.hasSecondaryTuplet,
                                                                   bs.secondaryNum, bs.secondaryDen);
                            bs.rhythmOk = true;
                        }
                        bs.notesOk = safeCallU32(gpcoreBase + RVA_BEAT_NOTECOUNT,
                                                 (const void *)beat, bs.noteCount);
                        if (!bs.notesOk) {
                            snapshotFail(s, "score_read_failed", "beat_noteCount_call_failed");
                            return false;
                        }
                        uintptr_t notesVecPtr = 0;
                        VecRaw nv;
                        if (!safeCallPtr(gpcoreBase + RVA_BEAT_NOTES, (const void *)beat, notesVecPtr) ||
                            !readVecRaw(notesVecPtr, nv)) {
                            snapshotFail(s, "score_read_failed", "beat_notes_unreadable");
                            return false;
                        }
                        size_t nn = vecCount16(nv);
                        if ((uint32_t)nn != bs.noteCount)
                            s.countMismatch = true;
                        bs.notes.reserve(nn);
                        for (size_t ni = 0; ni < nn; ++ni) {
                            uintptr_t note = 0;
                            if (!readSharedPtrRaw(nv.begin, ni, note) || note < 0x10000) {
                                s.nullNote++;
                                snapshotFail(s, "score_read_failed", "note_ptr_invalid");
                                return false;
                            }
                            NoteSample ns;
                            ns.midiOk = safeCallI32(gpcoreBase + RVA_NOTE_MIDI, (const void *)note, ns.midi);
                            ns.stringOk = safeCallU32(gpcoreBase + RVA_NOTE_STRING, (const void *)note, ns.stringNo);
                            ns.fretOk = safeCallI32(gpcoreBase + RVA_NOTE_FRET, (const void *)note, ns.fret);
                            bool tieO = false, tieD = false;
                            bool tieOOk = safeCallBool(gpcoreBase + RVA_NOTE_ISTIEORIGIN, (const void *)note, tieO);
                            bool tieDOk = safeCallBool(gpcoreBase + RVA_NOTE_ISTIEDEST, (const void *)note, tieD);
                            if (!ns.midiOk || !ns.stringOk || !ns.fretOk || !tieOOk || !tieDOk) {
                                snapshotFail(s, "score_read_failed", "note_field_call_failed");
                                return false;
                            }
                            ns.tieOrigin = tieO;
                            ns.tieDestination = tieD;
                            ns.tieOk = true;
                            // Step 2 prework: hidden numeric fields (additive, not in revision)
                            int32_t mv = 0, relv = 0;
                            ns.midiVelocityOk = safeCallI32(gpcoreBase + RVA_NOTE_MIDIVELOCITY,
                                                            (const void *)note, mv);
                            if (ns.midiVelocityOk) ns.midiVelocity = mv;
                            ns.relativeVelocityOk = safeCallI32(gpcoreBase + RVA_NOTE_RELVELOCITY,
                                                                (const void *)note, relv);
                            if (ns.relativeVelocityOk) ns.relativeVelocity = relv;
                            int32_t acc = 0;
                            ns.accidentalOk = safeCallI32(gpcoreBase + RVA_NOTE_ACCIDENTAL,
                                                          (const void *)note, acc);
                            if (ns.accidentalOk) ns.accidental = acc;
                            int32_t ia = 0;
                            ns.instrumentArticulationOk = safeCallI32(gpcoreBase + RVA_NOTE_INSTRARTIC,
                                                                      (const void *)note, ia);
                            if (ns.instrumentArticulationOk) ns.instrumentArticulation = ia;
                            if (ns.instrumentArticulationOk && drumArtsOk && ns.instrumentArticulation >= 0 &&
                                (size_t)ns.instrumentArticulation < (size_t)((drumArts.end - drumArts.begin) / 8)) {
                                uintptr_t ap = (uintptr_t)(drumArts.begin + (uint64_t)ns.instrumentArticulation * 8);
                                uintptr_t ep = 0;
                                if (safeCallPtr(gpcoreBase + RVA_ART_ELEMENT, (const void *)ap, ep) && ep >= 0x10000) {
                                    uint32_t ei = 0;
                                    if (safeCallU32(gpcoreBase + RVA_ELEMENT_INDEX, (const void *)ep, ei)) {
                                        ns.elementIndex = (int32_t)ei;
                                        ns.elementIndexOk = true;
                                    }
                                }
                            }
                            bool pm = false, nd = false;
                            bool pmOk = safeCallBool(gpcoreBase + RVA_NOTE_ISPALMMUTED, (const void *)note, pm);
                            bool ndOk = safeCallBool(gpcoreBase + RVA_NOTE_ISDEAD, (const void *)note, nd);
                            if (pmOk) { ns.palmMuted = pm; ns.palmMutedOk = true; }
                            if (ndOk) { ns.dead = nd; ns.deadOk = true; }
                            // task-53: bend/slide/hopo readback (all getters are const; failures => ok=false)
                            {
                                bool bd = false;
                                ns.bendedOk = safeCallBool(gpcoreBase + RVA_NOTE_ISBENDED, (const void *)note, bd);
                                if (ns.bendedOk) ns.bended = bd;
                                int32_t bt = 0;
                                ns.bendTypeOk = safeCallI32(gpcoreBase + RVA_NOTE_BENDTYPE, (const void *)note, bt);
                                if (ns.bendTypeOk) ns.bendType = bt;
                                float f1 = 0, f2 = 0, f3 = 0, f4 = 0, f5 = 50, f6 = 50, f7 = 100;
                                bool fOk = safeCallFloat(gpcoreBase + RVA_NOTE_BEND_ORIGIN_VALUE, (const void *)note, f1) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_MIDDLE_VALUE, (const void *)note, f2) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_DEST_VALUE, (const void *)note, f3) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_ORIGIN_OFFSET, (const void *)note, f4) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_MIDDLE_OFFSET1, (const void *)note, f5) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_MIDDLE_OFFSET2, (const void *)note, f6) &&
                                           safeCallFloat(gpcoreBase + RVA_NOTE_BEND_DEST_OFFSET, (const void *)note, f7);
                                if (fOk) {
                                    ns.bendValuesOk = true;
                                    ns.bendOriginValue = f1; ns.bendMiddleValue = f2; ns.bendDestValue = f3;
                                    ns.bendOriginOffset = f4; ns.bendMiddleOffset1 = f5;
                                    ns.bendMiddleOffset2 = f6; ns.bendDestOffset = f7;
                                }
                                bool bv = false;
                                ns.bendValidOk = safeCallBool(gpcoreBase + RVA_NOTE_ISBENDVALID, (const void *)note, bv);
                                if (ns.bendValidOk) ns.bendValid = bv;
                            }
                            {
                                uint32_t sf = 0;
                                ns.slideFlagsOk = safeCallU32(gpcoreBase + RVA_NOTE_SLIDEFLAGS, (const void *)note, sf);
                                if (ns.slideFlagsOk) ns.slideFlags = sf;
                                bool a=false,b=false,c=false,d=false,e=false,f=false;
                                bool dOk = safeCallBool(gpcoreBase + RVA_NOTE_HAS_SHIFTSLIDE, (const void *)note, a) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HAS_LEGATOSLIDE, (const void *)note, b) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HAS_OUT_DOWN, (const void *)note, c) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HAS_OUT_UP, (const void *)note, d) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HAS_IN_BELOW, (const void *)note, e) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HAS_IN_ABOVE, (const void *)note, f);
                                if (dOk) {
                                    ns.slideFlagsDerivedOk = true;
                                    ns.hasShiftSlide = a; ns.hasLegatoSlide = b;
                                    ns.hasOutDownwardsSlide = c; ns.hasOutUpwardsSlide = d;
                                    ns.hasInFromBelowSlide = e; ns.hasInFromAboveSlide = f;
                                }
                                bool sd1=false, sd2=false, sl=false, sv=false;
                                bool sOk = safeCallBool(gpcoreBase + RVA_NOTE_IS_SHIFT_DEST, (const void *)note, sd1) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_IS_LEGATO_DEST, (const void *)note, sd2) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_ISSLIDED, (const void *)note, sl) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_ISSLIDEVALID, (const void *)note, sv);
                                if (sOk) {
                                    ns.shiftSlideDestination = sd1; ns.legatoSlideDestination = sd2;
                                    ns.slided = sl; ns.slideValid = sv;
                                }
                            }
                            {
                                bool ho=false, hd=false;
                                bool hOk = safeCallBool(gpcoreBase + RVA_NOTE_ISHOPO_ORIGIN, (const void *)note, ho) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_ISHOPO_DEST, (const void *)note, hd);
                                if (hOk) { ns.hopoOrigin = ho; ns.hopoDestination = hd; ns.hopoOk = true; }
                                bool hc=false, hi=false;
                                bool hdOk = safeCallBool(gpcoreBase + RVA_NOTE_HAS_COMPLETE_HOPO, (const void *)note, hc) &&
                                            safeCallBool(gpcoreBase + RVA_NOTE_HAS_INCOMPLETE_HOPO, (const void *)note, hi);
                                if (hdOk) { ns.hasCompleteHopo = hc; ns.hasIncompleteHopo = hi; ns.hopoDerivedOk = true; }
                            }
                            // task-56 second-batch note effects
                            {
                                bool b = false;
                                ns.letRingOk = safeCallBool(gpcoreBase + RVA_NOTE_HASLETRING, (const void *)note, b);
                                if (ns.letRingOk) ns.letRing = b;
                                ns.tappedOk = safeCallBool(gpcoreBase + RVA_NOTE_ISTAPPED, (const void *)note, b);
                                if (ns.tappedOk) ns.tapped = b;
                                ns.leftHandTappedOk = safeCallBool(gpcoreBase + RVA_NOTE_ISLEFTHANDTAPPED, (const void *)note, b);
                                if (ns.leftHandTappedOk) ns.leftHandTapped = b;
                                int32_t v = 0;
                                ns.ornamentOk = safeCallI32(gpcoreBase + RVA_NOTE_ORNAMENT, (const void *)note, v);
                                if (ns.ornamentOk) ns.ornament = v;
                                bool hon = false, ov = false;
                                bool oOk = safeCallBool(gpcoreBase + RVA_NOTE_HASORNAMENT, (const void *)note, hon) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_ISORNAMENTVALID, (const void *)note, ov);
                                if (oOk) { ns.hasOrnament = hon; ns.ornamentValid = ov; ns.ornamentDerivedOk = true; }
                                ns.vibratoOk = safeCallI32(gpcoreBase + RVA_NOTE_VIBRATO, (const void *)note, v);
                                if (ns.vibratoOk) ns.vibrato = v;
                                bool hv = false, vv = false;
                                bool vOk = safeCallBool(gpcoreBase + RVA_NOTE_HASVIBRATO, (const void *)note, hv) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_ISVIBRATOVALID, (const void *)note, vv);
                                if (vOk) { ns.hasVibrato = hv; ns.vibratoValid = vv; ns.vibratoDerivedOk = true; }
                                // Track B: harmonic & trill readback
                                bool ih = false;
                                ns.harmonicOk = safeCallBool(gpcoreBase + RVA_NOTE_ISHARMONIC, (const void *)note, ih);
                                if (ns.harmonicOk) {
                                    ns.isHarmonic = ih;
                                    if (ih) {
                                        int32_t hty = 0, hf = 0;
                                        if (safeCallI32(gpcoreBase + RVA_NOTE_HARMONIC_TYPE, (const void *)note, hty))
                                            ns.harmonicType = hty;
                                        if (safeCallI32(gpcoreBase + RVA_NOTE_HARMONIC_FRET, (const void *)note, hf)) {
                                            ns.harmonicFret = safeCallHarmonicFretToFloat(gpcoreBase + RVA_HARMONIC_FRET_TO_FLOAT, hf);
                                        }
                                    }
                                }
                                bool it = false;
                                ns.trillOk = safeCallBool(gpcoreBase + RVA_NOTE_ISTRILLED, (const void *)note, it);
                                if (ns.trillOk) {
                                    ns.isTrilled = it;
                                    if (it) {
                                        bool tv = false; int32_t tf = -1; uint32_t tm = 0;
                                        if (safeCallBool(gpcoreBase + RVA_NOTE_ISTRILLVALID, (const void *)note, tv))
                                            ns.isTrillValid = tv;
                                        if (safeCallI32(gpcoreBase + RVA_NOTE_TRILLFRET, (const void *)note, tf))
                                            ns.trillFret = tf;
                                        if (safeCallU32(gpcoreBase + RVA_NOTE_TRILLMIDI, (const void *)note, tm))
                                            ns.trillMidi = tm;
                                    }
                                }
                                bool pd = false, pu = false;
                                bool pOk = safeCallBool(gpcoreBase + RVA_NOTE_HASOUTDOWN_PICKSCRAPE, (const void *)note, pd) &&
                                           safeCallBool(gpcoreBase + RVA_NOTE_HASOUTUP_PICKSCRAPE, (const void *)note, pu);
                                if (pOk) { ns.pickScrapeDown = pd; ns.pickScrapeUp = pu; ns.pickScrapeOk = true; }
                            }
                            // Batch 2-B1 note accent / anti-accent readback
                            {
                                uint32_t af = 0; int32_t aa = 0;
                                ns.accentFlagsOk = safeCallU32(gpcoreBase + RVA_NOTE_ACCENTFLAGS, (const void *)note, af);
                                if (ns.accentFlagsOk) ns.accentFlags = af;
                                ns.antiAccentOk = safeCallI32(gpcoreBase + RVA_NOTE_ANTIACCENT, (const void *)note, aa);
                                if (ns.antiAccentOk) ns.antiAccent = aa;
                            }
                            bs.notes.push_back(ns);
                        }
                        // M2.5 semantic normalization: strictly empty loading placeholder
                        // beats are excluded from read_bars/revision/diff. A beat that
                        // carries FreeText is never filtered.
                        if (bs.placeholder && bs.rest && bs.notes.empty() &&
                            !bs.hasFreeText && bs.freeText.empty()) {
                            s.filteredEmptyPlaceholderBeats++;
                            Snapshot::PlaceholderKey pk;
                            pk.track = (uint32_t)ti;
                            pk.staff = (uint32_t)(si + 1);
                            pk.bar = (uint32_t)(bi + 1);
                            pk.voice = (uint32_t)(vi + 1);
                            pk.beat = (uint32_t)bj;
                            s.filteredPlaceholders.push_back(pk);
                            continue;
                        }
                        tm.beatCount += 1;
                        s.totalBeats += 1;
                        tm.noteCount += (uint64_t)nn;
                        s.totalNotes += (uint64_t)nn;
                        s.beats.push_back(std::move(bs));
                    }
                }
            }
        }
        s.tracks.push_back(std::move(tm));
    }

    if (s.countMismatch) {
        // Fail-closed: any call-result vs container-length disagreement makes
        // the semantic revision untrustworthy.
        snapshotFail(s, "count_mismatch", "model counts disagree with calls");
        return false;
    }

    // ---- task-50: bar_duration_mismatch (whole-note rational sums per present voice)
    {
        typedef std::tuple<uint32_t, uint32_t, uint32_t, uint32_t> Key; // track,staff,bar,voice
        std::map<Key, std::pair<int64_t, int64_t>> sums;
        for (size_t i = 0; i < s.beats.size(); ++i) {
            const BeatSample &b = s.beats[i];
            if (b.voice < 1 || b.voice > 4)
                continue;
            // task-63 A2: grace beats do not contribute to the bar's theoretical duration
            // (Voice::beatOffsetIgnoringGraceBeats); skip them so 32nd grace beats do not
            // produce a 17/16 false bar_duration_mismatch.
            if (b.isGracedOk && b.isGraced)
                continue;
            Key k(b.track, b.staff, b.bar, b.voice);
            auto it = sums.find(k);
            if (it == sums.end()) {
                int64_t n = 0, d = 1;
                fracAdd(n, d, b.durationNum, b.durationDen);
                sums[k] = std::make_pair(n, d);
            } else {
                fracAdd(it->second.first, it->second.second, b.durationNum, b.durationDen);
            }
        }
        for (auto &kv : sums) {
            BarDurationCheck c;
            c.track = std::get<0>(kv.first);
            c.staff = std::get<1>(kv.first);
            c.bar = std::get<2>(kv.first);
            c.voice = std::get<3>(kv.first);
            c.sumNum = kv.second.first;
            c.sumDen = kv.second.second;
            if (c.bar >= 1 && (size_t)c.bar <= s.barMeta.size()) {
                const BarMeta &bm = s.barMeta[(size_t)c.bar - 1];
                if (bm.timeOk) {
                    c.theoryNum = bm.timeNum;
                    c.theoryDen = bm.timeDen;
                    c.hasAnacrusis = bm.hasAnacrusis;
                    c.hasFreeTime = bm.hasFreeTime;
                    int64_t lhs = c.sumNum * c.theoryDen;
                    int64_t rhs = c.theoryNum * c.sumDen;
                    if (c.hasFreeTime) {
                        c.mismatch = false;
                        c.reason = "free_time_exempt";
                    } else if (c.hasAnacrusis) {
                        c.mismatch = (lhs > rhs);
                        c.reason = c.mismatch ? "anacrusis_longer_than_theory" : "anacrusis_short_allowed";
                    } else if (lhs == rhs) {
                        c.mismatch = false;
                        c.reason = "exact";
                    } else {
                        c.mismatch = true;
                        c.reason = (lhs < rhs) ? "duration_sum_short_of_theory" : "duration_sum_longer_than_theory";
                    }
                } else {
                    c.mismatch = false;
                    c.reason = "time_signature_unavailable";
                }
            } else {
                c.mismatch = false;
                c.reason = "bar_meta_unavailable";
            }
            s.barDurationChecks.push_back(c);
        }
    }

    s.ok = true;
    s.error.clear();
    s.detail.clear();
    return true;
}

// -------------------------------------------------------------- revision hash

struct FnvHasher {
    uint64_t h = 1469598103934665603ULL;
    void byte(uint8_t b)
    {
        h ^= (uint64_t)b;
        h *= 1099511628211ULL;
    }
    void u32(uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
            byte((uint8_t)((v >> (8 * i)) & 0xFF));
    }
    void i32(int32_t v) { u32((uint32_t)v); }
    void boolean(bool v) { byte(v ? 1 : 0); }
    void str(const std::string &s)
    {
        u32((uint32_t)s.size());
        for (size_t i = 0; i < s.size(); ++i)
            byte((uint8_t)s[i]);
    }
};

// Unified semantic normalization (M3a/rev3). Called once after buildSnapshot, before
// revision/diff/read rendering, so read_bars, revision and before_after_diff all see
// the same normalized values:
//  - placeholder beats: filtered in buildSnapshot (not in s.beats/filteredPlaceholders);
//  - drum/unpitched notes: accidental -3 (automatic sentinel) -> 0, matching GPIF reload;
//  - optional fields keep their ok flags; revision hashes ok+value deterministically.
static void normalizeSnapshot(Snapshot &s)
{
    for (size_t i = 0; i < s.beats.size(); ++i) {
        BeatSample &b = s.beats[i];
        const TrackMeta *tm = (b.track < s.tracks.size()) ? &s.tracks[(size_t)b.track] : nullptr;
        bool unpitched = tm && tm->instrumentTypeOk && tm->pitchedOk && !tm->pitched;
        if (!unpitched && tm && tm->percussionOk && tm->percussion)
            unpitched = true;
        if (!unpitched)
            continue;
        for (size_t k = 0; k < b.notes.size(); ++k) {
            NoteSample &n = b.notes[k];
            if (n.accidentalOk && n.accidental == -3)
                n.accidental = 0;
        }
    }
}

static std::string computeRevision(const Snapshot &s)
{
    FnvHasher h;
    h.str("gp8m1-rev3"); // M3a: hidden fields (dynamic/velocity/accidental/legato/...)
    h.u32(s.globalBarCount);
    // Per-global-bar TripletFeel (bar-level canonical string).
    for (size_t i = 0; i < s.barMeta.size(); ++i)
        h.str(s.barMeta[i].tripletFeel);
    // Batch 2-B1 per-bar repeat / alternate endings / directions (rev3 extended)
    for (size_t i = 0; i < s.barMeta.size(); ++i) {
        const BarMeta &bm = s.barMeta[i];
        h.boolean(bm.repeatStart);
        h.boolean(bm.repeatEnd);
        h.u32(bm.repeatCount);
        h.u32(bm.alternateEndingMask);
        h.u32((uint32_t)bm.directions.size());
        for (size_t k = 0; k < bm.directions.size(); ++k)
            h.i32(bm.directions[k]);
    }
    // task-50: per-global-bar time/key/section/flags (rev3 extended; hidden fields still included)
    for (size_t i = 0; i < s.barMeta.size(); ++i) {
        const BarMeta &bm = s.barMeta[i];
        h.boolean(bm.timeOk);
        if (bm.timeOk) { h.i32(bm.timeNum); h.i32(bm.timeDen); h.boolean(bm.timeTernary); }
        h.boolean(bm.keyOk);
        if (bm.keyOk) { h.i32(bm.keyAccidental); h.boolean(bm.keyMajor); h.boolean(bm.keyTransposeSharps); }
        h.boolean(bm.sectionOk);
        h.boolean(bm.hasSection);
        if (bm.sectionOk && bm.hasSection) { h.str(bm.sectionLetter); h.str(bm.sectionText); }
        h.boolean(bm.flagsOk);
        if (bm.flagsOk) { h.boolean(bm.hasAnacrusis); h.boolean(bm.hasFreeTime); }
    }
    {
        auto fbits = [](float f) -> uint32_t { uint32_t u = 0; memcpy(&u, &f, 4); return u; };
        h.boolean(s.tempoOk);
        h.u32((uint32_t)s.tempoAutomations.size());
        for (size_t i = 0; i < s.tempoAutomations.size(); ++i) {
            const TempoAutomationSample &t = s.tempoAutomations[i];
            h.u32(t.barIndex);
            h.u32(fbits(t.position));
            h.u32(fbits(t.value));
            h.i32(t.unit);
            h.boolean(t.quarterOk);
            if (t.quarterOk) h.u32(fbits(t.quarterTempo));
            h.boolean(t.linear);
            h.boolean(t.visible);
        }
    }
    h.u32((uint32_t)s.tracks.size());
    for (size_t i = 0; i < s.tracks.size(); ++i) {
        const TrackMeta &t = s.tracks[i];
        h.u32(t.index);
        h.str(t.name);
        h.u32(t.staffCount);
        h.u32((uint32_t)t.staffBarCounts.size());
        for (size_t k = 0; k < t.staffBarCounts.size(); ++k)
            h.u32(t.staffBarCounts[k]);
        // Batch 2-B2: track-level lyrics are part of the semantic revision
        h.boolean(t.lyrics.ok);
        if (t.lyrics.ok) {
            h.boolean(t.lyrics.dispatched);
            for (int li = 0; li < 5; ++li) {
                h.str(t.lyrics.text[li]);
                h.u32(t.lyrics.offset[li]);
            }
        }
    }
    h.u32((uint32_t)s.beats.size());
    for (size_t i = 0; i < s.beats.size(); ++i) {
        const BeatSample &b = s.beats[i];
        h.u32(b.track);
        h.u32(b.staff);
        h.u32(b.bar);
        h.u32(b.voice);
        h.u32(b.beat);
        h.boolean(b.placeholder);
        h.boolean(b.rest);
        h.boolean(b.hasFreeText);
        h.str(b.freeText);
        // M2.5 rhythm / duration / dots / tuplet
        h.str(b.rhythmName);
        h.u32(b.dots);
        h.boolean(b.hasTuplet);
        h.byte(b.tupletNum);
        h.byte(b.tupletDen);
        h.boolean(b.hasSecondaryTuplet);
        h.byte(b.secondaryNum);
        h.byte(b.secondaryDen);
        h.i32(b.durationNum);
        h.i32(b.durationDen);
        // rev3 hidden beat fields (normalized; ok flag + value is deterministic)
        h.boolean(b.dynamicOk); if (b.dynamicOk) h.i32(b.dynamicRaw);
        h.boolean(b.ottaviaOk); if (b.ottaviaOk) h.i32(b.ottaviaRaw);
        h.boolean(b.soundIndexOk); if (b.soundIndexOk) h.i32(b.soundIndex);
        h.boolean(b.legatoOk);
        if (b.legatoOk) { h.boolean(b.legatoOrigin); h.boolean(b.legatoDestination); }
        h.boolean(b.deadOk);
        if (b.deadOk) { h.boolean(b.dead); h.boolean(b.deadSlapped); }
        // task-56 second-batch beat effects
        h.boolean(b.pickStrokeOk); if (b.pickStrokeOk) h.i32(b.pickStroke);
        h.boolean(b.pickStrokedOk); if (b.pickStrokedOk) h.boolean(b.pickStroked);
        h.boolean(b.golpeOk); if (b.golpeOk) h.i32(b.golpe);
        h.boolean(b.hasGolpeOk); if (b.hasGolpeOk) h.boolean(b.hasGolpe);
        h.boolean(b.faddingOk); if (b.faddingOk) h.i32(b.fadding);
        h.boolean(b.hasFaddingOk); if (b.hasFaddingOk) h.boolean(b.hasFadding);
        h.boolean(b.wahOk); if (b.wahOk) h.i32(b.wah);
        h.boolean(b.hasWahOk); if (b.hasWahOk) h.boolean(b.hasWah);
        h.boolean(b.slashedOk); if (b.slashedOk) h.boolean(b.slashed);
        h.boolean(b.hasTimerOk); if (b.hasTimerOk) h.boolean(b.hasTimer);
        h.boolean(b.timerOk); if (b.timerOk) h.i32(b.timer);
        h.boolean(b.slappedOk); if (b.slappedOk) h.boolean(b.slapped);
        h.boolean(b.poppedOk); if (b.poppedOk) h.boolean(b.popped);
        h.boolean(b.wideVibratoOk); if (b.wideVibratoOk) h.i32(b.wideVibrato);
        h.boolean(b.hasWideVibratoOk); if (b.hasWideVibratoOk) h.boolean(b.hasWideVibrato);
        h.boolean(b.hasCompleteLegatoOk); if (b.hasCompleteLegatoOk) h.boolean(b.hasCompleteLegato);
        h.boolean(b.arpeggioOk); if (b.arpeggioOk) h.i32(b.arpeggio);
        h.boolean(b.hasArpeggioOk); if (b.hasArpeggioOk) h.boolean(b.hasArpeggio);
        h.boolean(b.brushOk); if (b.brushOk) h.i32(b.brush);
        h.boolean(b.isBrushedOk); if (b.isBrushedOk) h.boolean(b.isBrushed);
        h.boolean(b.rasgueadoOk); if (b.rasgueadoOk) h.i32(b.rasgueado);
        h.boolean(b.hasRasgueadoOk); if (b.hasRasgueadoOk) h.boolean(b.hasRasgueado);
        // Track B beat effects in rev3
        if (b.tremoloOk && b.hasTremolo) {
            h.boolean(true); h.i32(b.tremoloNum); h.i32(b.tremoloDen);
        }
        if (b.whammyOk && b.hasWhammyBar) {
            h.boolean(true); h.i32(b.whammyBarType); h.boolean(b.whammyBarExtend);
            for (int wi = 0; wi < 7; ++wi) {
                uint32_t bits = 0; memcpy(&bits, &b.whammyVals[wi], 4); h.u32(bits);
            }
        }
        // task-63 A2/A4: grace fields are part of the semantic revision when the beat is
        // graced (keeps pre-grace baseline revisions stable; grace changes rev).
        if (b.isGracedOk && b.isGraced) {
            h.boolean(b.graceTypeOk); if (b.graceTypeOk) h.i32(b.graceType);
            h.boolean(b.graceBeatCountOk); if (b.graceBeatCountOk) h.u32(b.graceBeatCount);
        }
        // Batch 2-B3: chord id + resolved chord/diagram fields in rev3
        h.boolean(b.chordOk);
        if (b.chordOk) {
            h.str(b.chordId);
            h.boolean(b.chordResolved);
            if (b.chordResolved) {
                h.str(b.chordName);
                h.boolean(b.chordShowDiagram);
                h.boolean(b.chordShowName);
                h.boolean(b.chordShowFingering);
                h.u32(b.chordStringCount);
                h.u32(b.chordFretCount);
                h.u32(b.chordBaseFret);
                h.u32((uint32_t)b.chordFrets.size());
                for (size_t k = 0; k < b.chordFrets.size(); ++k) h.i32(b.chordFrets[k]);
                h.u32((uint32_t)b.chordBarres.size());
                for (size_t k = 0; k < b.chordBarres.size(); ++k) h.u32((uint32_t)b.chordBarres[k]);
                h.boolean(b.chordEmpty);
            }
        }
        h.u32((uint32_t)b.notes.size());
        for (size_t k = 0; k < b.notes.size(); ++k) {
            const NoteSample &n = b.notes[k];
            h.i32(n.midi);
            h.u32(n.stringNo);
            h.i32(n.fret);
            h.boolean(n.tieOrigin);
            h.boolean(n.tieDestination);
            // rev3 hidden note fields
            h.boolean(n.midiVelocityOk); if (n.midiVelocityOk) h.i32(n.midiVelocity);
            h.boolean(n.relativeVelocityOk); if (n.relativeVelocityOk) h.i32(n.relativeVelocity);
            h.boolean(n.accidentalOk); if (n.accidentalOk) h.i32(n.accidental);
            h.boolean(n.instrumentArticulationOk); if (n.instrumentArticulationOk) h.i32(n.instrumentArticulation);
            h.boolean(n.elementIndexOk); if (n.elementIndexOk) h.i32(n.elementIndex);
            h.boolean(n.palmMutedOk); if (n.palmMutedOk) h.boolean(n.palmMuted);
            h.boolean(n.deadOk); if (n.deadOk) h.boolean(n.dead);
            // task-53 technique fields (rev3 extended)
            h.boolean(n.bendedOk); if (n.bendedOk) h.boolean(n.bended);
            h.boolean(n.bendTypeOk); if (n.bendTypeOk) h.i32(n.bendType);
            h.boolean(n.bendValuesOk);
            if (n.bendValuesOk) {
                auto fb = [](float f) { uint32_t u = 0; memcpy(&u, &f, 4); return u; };
                h.u32(fb(n.bendOriginValue)); h.u32(fb(n.bendMiddleValue)); h.u32(fb(n.bendDestValue));
                h.u32(fb(n.bendOriginOffset)); h.u32(fb(n.bendMiddleOffset1));
                h.u32(fb(n.bendMiddleOffset2)); h.u32(fb(n.bendDestOffset));
            }
            h.boolean(n.bendValidOk); if (n.bendValidOk) h.boolean(n.bendValid);
            h.boolean(n.slideFlagsOk); if (n.slideFlagsOk) h.u32(n.slideFlags);
            h.boolean(n.slideFlagsDerivedOk);
            if (n.slideFlagsDerivedOk) {
                h.boolean(n.hasShiftSlide); h.boolean(n.hasLegatoSlide);
                h.boolean(n.hasOutDownwardsSlide); h.boolean(n.hasOutUpwardsSlide);
                h.boolean(n.hasInFromBelowSlide); h.boolean(n.hasInFromAboveSlide);
                h.boolean(n.shiftSlideDestination); h.boolean(n.legatoSlideDestination);
                h.boolean(n.slided); h.boolean(n.slideValid);
            }
            h.boolean(n.hopoOk); if (n.hopoOk) { h.boolean(n.hopoOrigin); h.boolean(n.hopoDestination); }
            h.boolean(n.hopoDerivedOk); if (n.hopoDerivedOk) { h.boolean(n.hasCompleteHopo); h.boolean(n.hasIncompleteHopo); }
            // task-56 second-batch note effects
            h.boolean(n.letRingOk); if (n.letRingOk) h.boolean(n.letRing);
            h.boolean(n.tappedOk); if (n.tappedOk) h.boolean(n.tapped);
            h.boolean(n.leftHandTappedOk); if (n.leftHandTappedOk) h.boolean(n.leftHandTapped);
            h.boolean(n.ornamentOk); if (n.ornamentOk) h.i32(n.ornament);
            h.boolean(n.ornamentDerivedOk);
            if (n.ornamentDerivedOk) { h.boolean(n.hasOrnament); h.boolean(n.ornamentValid); }
            h.boolean(n.vibratoOk); if (n.vibratoOk) h.i32(n.vibrato);
            h.boolean(n.vibratoDerivedOk);
            if (n.vibratoDerivedOk) { h.boolean(n.hasVibrato); h.boolean(n.vibratoValid); }
            h.boolean(n.pickScrapeOk);
            if (n.pickScrapeOk) { h.boolean(n.pickScrapeDown); h.boolean(n.pickScrapeUp); }
            // Batch 2-B1 note accent / anti-accent (rev3 extended)
            h.boolean(n.accentFlagsOk); if (n.accentFlagsOk) h.u32(n.accentFlags);
            h.boolean(n.antiAccentOk); if (n.antiAccentOk) h.i32(n.antiAccent);
            // Track B note effects in rev3 (only when active to preserve baseline hashes)
            if (n.harmonicOk && n.isHarmonic) {
                uint32_t hb = 0; memcpy(&hb, &n.harmonicFret, 4);
                h.boolean(true); h.i32(n.harmonicType); h.u32(hb);
            }
            if (n.trillOk && n.isTrilled) {
                h.boolean(true); h.boolean(n.isTrillValid); h.i32(n.trillFret); h.u32(n.trillMidi);
            }
        }
    }
    char buf[40];
    sprintf_s(buf, sizeof(buf), "rev3-%016llx", (unsigned long long)h.h);
    return std::string(buf);
}

// ------------------------------------------------------------- snapshot cache

static std::mutex g_cacheMutex;
static std::deque<std::shared_ptr<Snapshot>> g_snapCache;

static void invalidateDocCache(const std::string &docId)
{
    std::lock_guard<std::mutex> lk(g_cacheMutex);
    g_snapCache.erase(
        std::remove_if(g_snapCache.begin(), g_snapCache.end(),
                       [&docId](const std::shared_ptr<Snapshot> &s) {
                           return s && s->documentId == docId;
                       }),
        g_snapCache.end());
}

static void cacheSnapshot(const std::shared_ptr<Snapshot> &snap)
{
    if (!snap || !snap->ok)
        return;
    std::lock_guard<std::mutex> lk(g_cacheMutex);
    for (auto it = g_snapCache.begin(); it != g_snapCache.end(); ++it) {
        if ((*it)->documentId == snap->documentId && (*it)->revision == snap->revision) {
            *it = snap;
            std::shared_ptr<Snapshot> s = *it;
            g_snapCache.erase(it);
            g_snapCache.push_front(s);
            return;
        }
    }
    g_snapCache.push_front(snap);
    while (g_snapCache.size() > kMaxCachedSnapshots)
        g_snapCache.pop_back();
}

static std::shared_ptr<Snapshot> findCachedSnapshot(const std::string &docId,
                                                    const std::string &revision)
{
    std::lock_guard<std::mutex> lk(g_cacheMutex);
    for (auto &s : g_snapCache) {
        if (s && s->documentId == docId && s->revision == revision)
            return s;
    }
    return nullptr;
}

static std::shared_ptr<Snapshot> makeSnapshotEx(bool cache)
{
    std::shared_ptr<Snapshot> snap = std::make_shared<Snapshot>();
    bool ok = buildSnapshot(*snap);
    if (ok) {
        normalizeSnapshot(*snap);
        snap->revision = computeRevision(*snap);
        if (cache)
            cacheSnapshot(snap);
    }
    return snap;
}

static std::shared_ptr<Snapshot> makePartialSnapshot(const Snapshot &base,
                                                     const SnapshotRescanFilter &filter,
                                                     bool cache,
                                                     bool *usedPartial = nullptr)
{
    std::shared_ptr<Snapshot> snap = std::make_shared<Snapshot>();
    bool ok = buildSnapshot(*snap, &base, &filter);
    if (ok) {
        normalizeSnapshot(*snap);
        snap->revision = computeRevision(*snap);
        if (cache)
            cacheSnapshot(snap);
        if (usedPartial)
            *usedPartial = true;
        return snap;
    }
    if (usedPartial)
        *usedPartial = false;
    return makeSnapshotEx(cache);
}

static std::shared_ptr<Snapshot> makeSnapshot()
{
    return makeSnapshotEx(true);
}

// -------------------------------------------------------------------- diff

struct Change {
    std::string type;
    std::string field;
    int track = -1;
    int staff = -1;
    int bar = -1;
    int voice = -1;
    int beat = -1;
    int note = -1;
    bool documentScope = false;
    std::string oldVal = "null"; // JSON text
    std::string newVal = "null"; // JSON text
};

struct ChangeSink {
    std::vector<Change> items;
    uint64_t total = 0;
    bool truncated = false;

    void add(const Change &c)
    {
        total++;
        if (items.size() < kMaxChangeEntries)
            items.push_back(c);
        else
            truncated = true;
    }
};

static std::string jsonBool(bool b) { return b ? "true" : "false"; }

// Batch 2-B2 lyrics snapshot -> JSON (shared by score_summary and get_changes diffs).
static std::string trackLyricsJson(const TrackLyricsSample &ly)
{
    std::string o = "{\"ok\":";
    o += ly.ok ? "true" : "false";
    if (ly.ok) {
        o += ",\"dispatched\":"; o += ly.dispatched ? "true" : "false";
        o += ",\"lines\":[";
        for (int li = 0; li < 5; ++li) {
            if (li) o += ",";
            o += "{\"line\":" + std::to_string(li) + ",\"text\":";
            appendJsonString(o, ly.text[li]);
            o += ",\"offset\":" + std::to_string((unsigned long)ly.offset[li]);
            o += ",\"offsetBar\":" + std::to_string((unsigned long)ly.offset[li] + 1) + "}";
        }
        o += "]";
    } else {
        o += ",\"dispatched\":null,\"lines\":[]";
    }
    o += "}";
    return o;
}
static std::string jsonInt(int64_t v) { return std::to_string((long long)v); }
static std::string jsonOptInt(bool ok, int64_t v) { return ok ? std::to_string((long long)v) : std::string("null"); }
static std::string jsonStrOrNull(bool present, const std::string &s)
{
    if (!present)
        return "null";
    std::string o = "\"";
    o += jsonEscape(s);
    o += "\"";
    return o;
}

static const char *bendTypeName(int32_t t)
{
    switch (t) {
    case 0: return "NoBend";
    case 1: return "Bend";
    case 2: return "PreBend";
    case 3: return "HoldBend";
    case 4: return "Release";
    case 5: return "BendNRelease";
    case 6: return "PreBendNBend";
    case 7: return "PreBendNRelease";
    default: return "Unknown";
    }
}

// task-53 technique readback fields (additive; comma-prefixed)
static std::string noteTechniqueJson(const NoteSample &n)
{
    std::string o = ",\"bended\":";
    o += n.bendedOk ? (n.bended ? "true" : "false") : "null";
    o += ",\"bendType\":" + jsonOptInt(n.bendTypeOk, n.bendType);
    o += ",\"bendTypeName\":";
    if (n.bendTypeOk) appendJsonString(o, bendTypeName(n.bendType)); else o += "null";
    auto fnum = [](bool ok, float v) -> std::string {
        return ok ? std::to_string(v) : std::string("null");
    };
    o += ",\"bendOriginValue\":" + fnum(n.bendValuesOk, n.bendOriginValue);
    o += ",\"bendMiddleValue\":" + fnum(n.bendValuesOk, n.bendMiddleValue);
    o += ",\"bendDestinationValue\":" + fnum(n.bendValuesOk, n.bendDestValue);
    o += ",\"bendOriginOffset\":" + fnum(n.bendValuesOk, n.bendOriginOffset);
    o += ",\"bendMiddleOffset1\":" + fnum(n.bendValuesOk, n.bendMiddleOffset1);
    o += ",\"bendMiddleOffset2\":" + fnum(n.bendValuesOk, n.bendMiddleOffset2);
    o += ",\"bendDestinationOffset\":" + fnum(n.bendValuesOk, n.bendDestOffset);
    o += ",\"bendValid\":";
    o += n.bendValidOk ? (n.bendValid ? "true" : "false") : "null";
    o += ",\"slideFlags\":" + (n.slideFlagsOk ? std::to_string((unsigned long)n.slideFlags) : std::string("null"));
    o += ",\"shiftSlide\":";
    o += n.slideFlagsDerivedOk ? (n.hasShiftSlide ? "true" : "false") : "null";
    o += ",\"legatoSlide\":";
    o += n.slideFlagsDerivedOk ? (n.hasLegatoSlide ? "true" : "false") : "null";
    o += ",\"slideOutDownwards\":";
    o += n.slideFlagsDerivedOk ? (n.hasOutDownwardsSlide ? "true" : "false") : "null";
    o += ",\"slideOutUpwards\":";
    o += n.slideFlagsDerivedOk ? (n.hasOutUpwardsSlide ? "true" : "false") : "null";
    o += ",\"slideInFromBelow\":";
    o += n.slideFlagsDerivedOk ? (n.hasInFromBelowSlide ? "true" : "false") : "null";
    o += ",\"slideInFromAbove\":";
    o += n.slideFlagsDerivedOk ? (n.hasInFromAboveSlide ? "true" : "false") : "null";
    o += ",\"shiftSlideDestination\":";
    o += n.slideFlagsDerivedOk ? (n.shiftSlideDestination ? "true" : "false") : "null";
    o += ",\"legatoSlideDestination\":";
    o += n.slideFlagsDerivedOk ? (n.legatoSlideDestination ? "true" : "false") : "null";
    o += ",\"slided\":";
    o += n.slideFlagsDerivedOk ? (n.slided ? "true" : "false") : "null";
    o += ",\"slideValid\":";
    o += n.slideFlagsDerivedOk ? (n.slideValid ? "true" : "false") : "null";
    o += ",\"hopoOrigin\":";
    o += n.hopoOk ? (n.hopoOrigin ? "true" : "false") : "null";
    o += ",\"hopoDestination\":";
    o += n.hopoOk ? (n.hopoDestination ? "true" : "false") : "null";
    o += ",\"hasCompleteHopo\":";
    o += n.hopoDerivedOk ? (n.hasCompleteHopo ? "true" : "false") : "null";
    o += ",\"hasIncompleteHopo\":";
    o += n.hopoDerivedOk ? (n.hasIncompleteHopo ? "true" : "false") : "null";
    auto optBool = [](bool ok, bool v) -> std::string { return ok ? (v ? "true" : "false") : "null"; };
    o += ",\"letRing\":" + optBool(n.letRingOk, n.letRing);
    o += ",\"tapped\":" + optBool(n.tappedOk, n.tapped);
    o += ",\"leftHandTapped\":" + optBool(n.leftHandTappedOk, n.leftHandTapped);
    o += ",\"ornament\":" + jsonOptInt(n.ornamentOk, n.ornament);
    o += ",\"hasOrnament\":" + optBool(n.ornamentDerivedOk, n.hasOrnament);
    o += ",\"ornamentValid\":" + optBool(n.ornamentDerivedOk, n.ornamentValid);
    o += ",\"vibrato\":" + jsonOptInt(n.vibratoOk, n.vibrato);
    o += ",\"hasVibrato\":" + optBool(n.vibratoDerivedOk, n.hasVibrato);
    o += ",\"vibratoValid\":" + optBool(n.vibratoDerivedOk, n.vibratoValid);
    o += ",\"pickScrapeDown\":" + optBool(n.pickScrapeOk, n.pickScrapeDown);
    o += ",\"pickScrapeUp\":" + optBool(n.pickScrapeOk, n.pickScrapeUp);
    o += ",\"isHarmonic\":" + optBool(n.harmonicOk, n.isHarmonic);
    o += ",\"harmonicType\":" + (n.harmonicOk && n.isHarmonic ? std::to_string((long)n.harmonicType) : std::string("null"));
    o += ",\"harmonicFret\":" + (n.harmonicOk && n.isHarmonic ? std::to_string(n.harmonicFret) : std::string("null"));
    o += ",\"isTrilled\":" + optBool(n.trillOk, n.isTrilled);
    o += ",\"isTrillValid\":" + optBool(n.trillOk && n.isTrilled, n.isTrillValid);
    o += ",\"trillFret\":" + (n.trillOk && n.isTrilled ? std::to_string((long)n.trillFret) : std::string("null"));
    o += ",\"trillMidi\":" + (n.trillOk && n.isTrilled ? std::to_string((unsigned long)n.trillMidi) : std::string("null"));
    return o;
}

static std::string noteValueJson(const NoteSample &n)
{
    std::string o = "{\"midi\":";
    o += jsonInt(n.midi);
    o += ",\"string\":";
    o += jsonInt((int64_t)n.stringNo);
    o += ",\"stringIndex\":";
    o += jsonInt((int64_t)n.stringNo);
    o += ",\"fret\":";
    o += jsonInt(n.fret);
    o += ",\"tieOrigin\":";
    o += jsonBool(n.tieOrigin);
    o += ",\"tieDestination\":";
    o += jsonBool(n.tieDestination);
    o += ",\"velocity\":" + jsonOptInt(n.midiVelocityOk, n.midiVelocity);
    o += ",\"relativeVelocity\":" + jsonOptInt(n.relativeVelocityOk, n.relativeVelocity);
    o += ",\"accidental\":" + jsonOptInt(n.accidentalOk, n.accidental);
    o += ",\"instrumentArticulation\":" + jsonOptInt(n.instrumentArticulationOk, n.instrumentArticulation);
    o += ",\"elementIndex\":" + jsonOptInt(n.elementIndexOk, n.elementIndex);
    o += ",\"palmMuted\":";
    o += n.palmMutedOk ? (n.palmMuted ? "true" : "false") : "null";
    o += ",\"dead\":";
    o += n.deadOk ? (n.dead ? "true" : "false") : "null";
    o += ",\"accentFlags\":" + jsonOptInt(n.accentFlagsOk, n.accentFlags);
    o += ",\"antiAccent\":" + jsonOptInt(n.antiAccentOk, n.antiAccent);
    o += noteTechniqueJson(n);
    o += "}";
    return o;
}

static std::string tupletJson(const BeatSample &b)
{
    if (!b.hasTuplet)
        return "null";
    return "{\"num\":" + std::to_string((int)b.tupletNum) + ",\"den\":" +
           std::to_string((int)b.tupletDen) + "}";
}

static std::string secondaryTupletJson(const BeatSample &b)
{
    if (!b.hasSecondaryTuplet || (b.secondaryNum == 1 && b.secondaryDen == 1))
        return "null";
    return "{\"num\":" + std::to_string((int)b.secondaryNum) + ",\"den\":" +
           std::to_string((int)b.secondaryDen) + "}";
}

static std::string durationJson(const BeatSample &b)
{
    return "\"" + std::to_string((long)b.durationNum) + "/" +
           std::to_string((long)b.durationDen) + "\"";
}

static std::string beatEffectsJson(const BeatSample &b)
{
    auto ob = [](bool ok, bool v) -> std::string { return ok ? (v ? "true" : "false") : "null"; };
    std::string o;
    o += ",\"pickStroke\":" + jsonOptInt(b.pickStrokeOk, b.pickStroke);
    o += ",\"pickStroked\":" + ob(b.pickStrokedOk, b.pickStroked);
    o += ",\"golpe\":" + jsonOptInt(b.golpeOk, b.golpe);
    o += ",\"hasGolpe\":" + ob(b.hasGolpeOk, b.hasGolpe);
    o += ",\"fadding\":" + jsonOptInt(b.faddingOk, b.fadding);
    o += ",\"hasFadding\":" + ob(b.hasFaddingOk, b.hasFadding);
    o += ",\"wah\":" + jsonOptInt(b.wahOk, b.wah);
    o += ",\"hasWah\":" + ob(b.hasWahOk, b.hasWah);
    o += ",\"slashed\":" + ob(b.slashedOk, b.slashed);
    o += ",\"hasTimer\":" + ob(b.hasTimerOk, b.hasTimer);
    o += ",\"timer\":" + jsonOptInt(b.timerOk, b.timer);
    o += ",\"slapped\":" + ob(b.slappedOk, b.slapped);
    o += ",\"popped\":" + ob(b.poppedOk, b.popped);
    o += ",\"wideVibrato\":" + jsonOptInt(b.wideVibratoOk, b.wideVibrato);
    o += ",\"hasWideVibrato\":" + ob(b.hasWideVibratoOk, b.hasWideVibrato);
    o += ",\"hasCompleteLegato\":" + ob(b.hasCompleteLegatoOk, b.hasCompleteLegato);
    o += ",\"arpeggio\":" + jsonOptInt(b.arpeggioOk, b.arpeggio);
    o += ",\"hasArpeggio\":" + ob(b.hasArpeggioOk, b.hasArpeggio);
    o += ",\"brush\":" + jsonOptInt(b.brushOk, b.brush);
    o += ",\"isBrushed\":" + ob(b.isBrushedOk, b.isBrushed);
    o += ",\"rasgueado\":" + jsonOptInt(b.rasgueadoOk, b.rasgueado);
    o += ",\"hasRasgueado\":" + ob(b.hasRasgueadoOk, b.hasRasgueado);
    o += ",\"graceType\":" + jsonOptInt(b.graceTypeOk, b.graceType);
    o += ",\"isGraced\":" + ob(b.isGracedOk, b.isGraced);
    o += ",\"graceBeatCount\":" + jsonOptInt(b.graceBeatCountOk, (int64_t)b.graceBeatCount);
    o += ",\"hasTremolo\":" + ob(b.tremoloOk, b.hasTremolo);
    o += ",\"tremoloNum\":" + (b.tremoloOk && b.hasTremolo ? std::to_string((long)b.tremoloNum) : std::string("null"));
    o += ",\"tremoloDen\":" + (b.tremoloOk && b.hasTremolo ? std::to_string((long)b.tremoloDen) : std::string("null"));
    o += ",\"hasWhammyBar\":" + ob(b.whammyOk, b.hasWhammyBar);
    o += ",\"whammyBarType\":" + (b.whammyOk && b.hasWhammyBar ? std::to_string((long)b.whammyBarType) : std::string("null"));
    o += ",\"whammyBarExtend\":" + (b.whammyOk && b.hasWhammyBar ? std::string(b.whammyBarExtend ? "true" : "false") : std::string("null"));
    if (b.whammyOk && b.hasWhammyBar) {
        o += ",\"whammyValues\":[";
        for (int wi = 0; wi < 7; ++wi) {
            if (wi) o += ",";
            o += std::to_string(b.whammyVals[wi]);
        }
        o += "]";
    } else {
        o += ",\"whammyValues\":null";
    }
    return o;
}

// Batch 2-B3: readable chord object resolved from Beat::chord() item id.
static std::string chordJson(const BeatSample &b)
{
    if (!b.chordOk || b.chordId.empty())
        return "null";
    std::string o = "{\"id\":";
    appendJsonString(o, b.chordId);
    o += ",\"resolved\":"; o += b.chordResolved ? "true" : "false";
    if (!b.chordResolved)
        return o + "}";
    o += ",\"name\":";
    appendJsonString(o, b.chordName);
    o += ",\"showDiagram\":"; o += b.chordShowDiagram ? "true" : "false";
    o += ",\"showName\":"; o += b.chordShowName ? "true" : "false";
    o += ",\"showFingering\":"; o += b.chordShowFingering ? "true" : "false";
    o += ",\"stringCount\":" + std::to_string((unsigned long)b.chordStringCount);
    o += ",\"fretCount\":" + std::to_string((unsigned long)b.chordFretCount);
    o += ",\"baseFret\":" + std::to_string((unsigned long)b.chordBaseFret);
    o += ",\"empty\":"; o += b.chordEmpty ? "true" : "false";
    o += ",\"frets\":[";
    for (size_t i = 0; i < b.chordFrets.size(); ++i) {
        if (i) o += ",";
        o += std::to_string((long)b.chordFrets[i]);
    }
    o += "]}";
    return o;
}

static std::string beatValueJson(const BeatSample &b)
{
    std::string o = "{\"placeholder\":";
    o += jsonBool(b.placeholder);
    o += ",\"rest\":";
    o += jsonBool(b.rest);
    o += ",\"freeText\":";
    o += jsonStrOrNull(b.hasFreeText, b.freeText);
    o += ",\"chordId\":";
    if (b.chordOk && !b.chordId.empty()) appendJsonString(o, b.chordId); else o += "null";
    o += ",\"chord\":";
    o += chordJson(b);
    o += ",\"rhythm\":";
    o += "\"" + jsonEscape(b.rhythmName) + "\"";
    o += ",\"rhythmRaw\":" + std::to_string((unsigned long)b.rhythmValue);
    o += ",\"dots\":" + std::to_string((unsigned long)b.dots);
    o += ",\"tuplet\":" + tupletJson(b);
    o += ",\"secondaryTuplet\":" + secondaryTupletJson(b);
    o += ",\"duration\":" + durationJson(b);
    o += ",\"dynamicRaw\":" + jsonOptInt(b.dynamicOk, b.dynamicRaw);
    o += ",\"ottaviaRaw\":" + jsonOptInt(b.ottaviaOk, b.ottaviaRaw);
    o += ",\"soundIndex\":" + jsonOptInt(b.soundIndexOk, b.soundIndex);
    o += ",\"legatoOrigin\":";
    o += b.legatoOk ? (b.legatoOrigin ? "true" : "false") : "null";
    o += ",\"legatoDestination\":";
    o += b.legatoOk ? (b.legatoDestination ? "true" : "false") : "null";
    o += ",\"dead\":";
    o += b.deadOk ? (b.dead ? "true" : "false") : "null";
    o += ",\"deadSlapped\":";
    o += b.deadOk ? (b.deadSlapped ? "true" : "false") : "null";
    o += beatEffectsJson(b);
    o += ",\"notes\":[";
    for (size_t i = 0; i < b.notes.size(); ++i) {
        if (i)
            o += ",";
        o += noteValueJson(b.notes[i]);
    }
    o += "]}";
    return o;
}

static int compareBeatKey(const BeatSample &a, const BeatSample &b)
{
    if (a.track != b.track)
        return a.track < b.track ? -1 : 1;
    if (a.staff != b.staff)
        return a.staff < b.staff ? -1 : 1;
    if (a.bar != b.bar)
        return a.bar < b.bar ? -1 : 1;
    if (a.voice != b.voice)
        return a.voice < b.voice ? -1 : 1;
    if (a.beat != b.beat)
        return a.beat < b.beat ? -1 : 1;
    return 0;
}

static void diffBeat(const BeatSample &o, const BeatSample &n, ChangeSink &sink)
{
    if (o.placeholder != n.placeholder) {
        Change c;
        c.type = "beat_field_changed";
        c.field = "placeholder";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat;
        c.oldVal = jsonBool(o.placeholder);
        c.newVal = jsonBool(n.placeholder);
        sink.add(c);
    }
    if (o.rest != n.rest) {
        Change c;
        c.type = "beat_field_changed";
        c.field = "rest";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat;
        c.oldVal = jsonBool(o.rest);
        c.newVal = jsonBool(n.rest);
        sink.add(c);
    }
    if (o.hasFreeText != n.hasFreeText || o.freeText != n.freeText) {
        Change c;
        c.type = "beat_field_changed";
        c.field = "freeText";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat;
        c.oldVal = jsonStrOrNull(o.hasFreeText, o.freeText);
        c.newVal = jsonStrOrNull(n.hasFreeText, n.freeText);
        sink.add(c);
    }
    // Batch 2-B3: chord id / resolved chord+diagram object
    {
        std::string oc = chordJson(o), nc = chordJson(n);
        if (oc != nc) {
            Change c;
            c.type = "beat_field_changed";
            c.field = "chord";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat;
            c.oldVal = oc;
            c.newVal = nc;
            sink.add(c);
        }
    }
    // M2.5 rhythm / duration / dots / tuplet fields
    if (o.rhythmName != n.rhythmName) {
        Change c;
        c.type = "beat_field_changed";
        c.field = "rhythm";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat;
        c.oldVal = "\"" + jsonEscape(o.rhythmName) + "\"";
        c.newVal = "\"" + jsonEscape(n.rhythmName) + "\"";
        sink.add(c);
    }
    if (o.dots != n.dots) {
        Change c;
        c.type = "beat_field_changed";
        c.field = "dots";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat;
        c.oldVal = std::to_string((unsigned long)o.dots);
        c.newVal = std::to_string((unsigned long)n.dots);
        sink.add(c);
    }
    {
        std::string ot = tupletJson(o), nt = tupletJson(n);
        if (ot != nt) {
            Change c;
            c.type = "beat_field_changed";
            c.field = "tuplet";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat;
            c.oldVal = ot;
            c.newVal = nt;
            sink.add(c);
        }
    }
    {
        std::string ot = o.hasSecondaryTuplet ? ("{\"num\":" + std::to_string((int)o.secondaryNum) + ",\"den\":" + std::to_string((int)o.secondaryDen) + "}") : "null";
        std::string nt = n.hasSecondaryTuplet ? ("{\"num\":" + std::to_string((int)n.secondaryNum) + ",\"den\":" + std::to_string((int)n.secondaryDen) + "}") : "null";
        if (ot != nt) {
            Change c; c.type = "beat_field_changed"; c.field = "secondaryTuplet";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.oldVal = ot; c.newVal = nt;
            sink.add(c);
        }
    }
    {
        std::string od = durationJson(o), nd = durationJson(n);
        if (od != nd) {
            Change c;
            c.type = "beat_field_changed";
            c.field = "duration";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat;
            c.oldVal = od;
            c.newVal = nd;
            sink.add(c);
        }
    }
    // rev3 hidden beat fields (normalized snapshot values)
    {
        auto beatInt = [&](const char *field, bool okA, int32_t a, bool okB, int32_t b) {
            if (okA == okB && (!okA || a == b))
                return;
            Change c;
            c.type = "beat_field_changed";
            c.field = field;
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat;
            c.oldVal = jsonOptInt(okA, a);
            c.newVal = jsonOptInt(okB, b);
            sink.add(c);
        };
        auto beatBool = [&](const char *field, bool okA, bool a, bool okB, bool b) {
            if (okA == okB && (!okA || a == b))
                return;
            Change c;
            c.type = "beat_field_changed";
            c.field = field;
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat;
            c.oldVal = okA ? jsonBool(a) : std::string("null");
            c.newVal = okB ? jsonBool(b) : std::string("null");
            sink.add(c);
        };
        beatInt("dynamicRaw", o.dynamicOk, o.dynamicRaw, n.dynamicOk, n.dynamicRaw);
        beatInt("ottaviaRaw", o.ottaviaOk, o.ottaviaRaw, n.ottaviaOk, n.ottaviaRaw);
        beatInt("soundIndex", o.soundIndexOk, o.soundIndex, n.soundIndexOk, n.soundIndex);
        beatBool("legatoOrigin", o.legatoOk, o.legatoOrigin, n.legatoOk, n.legatoOrigin);
        beatBool("legatoDestination", o.legatoOk, o.legatoDestination, n.legatoOk, n.legatoDestination);
        beatBool("dead", o.deadOk, o.dead, n.deadOk, n.dead);
        beatBool("deadSlapped", o.deadOk, o.deadSlapped, n.deadOk, n.deadSlapped);
    }
    size_t common = std::min(o.notes.size(), n.notes.size());
    for (size_t i = 0; i < common; ++i) {
        const NoteSample &a = o.notes[i];
        const NoteSample &b = n.notes[i];
        if (a.midi != b.midi) {
            Change c;
            c.type = "note_field_changed";
            c.field = "midi";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonInt(a.midi);
            c.newVal = jsonInt(b.midi);
            sink.add(c);
        }
        if (a.stringNo != b.stringNo) {
            Change c;
            c.type = "note_field_changed";
            c.field = "string";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonInt((int64_t)a.stringNo);
            c.newVal = jsonInt((int64_t)b.stringNo);
            sink.add(c);
        }
        if (a.fret != b.fret) {
            Change c;
            c.type = "note_field_changed";
            c.field = "fret";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonInt(a.fret);
            c.newVal = jsonInt(b.fret);
            sink.add(c);
        }
        // M2.5 tie flags
        if (a.tieOrigin != b.tieOrigin) {
            Change c;
            c.type = "note_field_changed";
            c.field = "tieOrigin";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonBool(a.tieOrigin);
            c.newVal = jsonBool(b.tieOrigin);
            sink.add(c);
        }
        if (a.tieDestination != b.tieDestination) {
            Change c;
            c.type = "note_field_changed";
            c.field = "tieDestination";
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonBool(a.tieDestination);
            c.newVal = jsonBool(b.tieDestination);
            sink.add(c);
        }
        auto noteInt = [&](const char *field, bool okA, int32_t av, bool okB, int32_t bv) {
            if (okA == okB && (!okA || av == bv))
                return;
            Change c;
            c.type = "note_field_changed";
            c.field = field;
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = jsonOptInt(okA, av);
            c.newVal = jsonOptInt(okB, bv);
            sink.add(c);
        };
        auto noteBool = [&](const char *field, bool okA, bool av, bool okB, bool bv) {
            if (okA == okB && (!okA || av == bv))
                return;
            Change c;
            c.type = "note_field_changed";
            c.field = field;
            c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
            c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
            c.oldVal = okA ? jsonBool(av) : std::string("null");
            c.newVal = okB ? jsonBool(bv) : std::string("null");
            sink.add(c);
        };
        noteInt("velocity", a.midiVelocityOk, a.midiVelocity, b.midiVelocityOk, b.midiVelocity);
        noteInt("relativeVelocity", a.relativeVelocityOk, a.relativeVelocity, b.relativeVelocityOk, b.relativeVelocity);
        noteInt("accidental", a.accidentalOk, a.accidental, b.accidentalOk, b.accidental);
        noteInt("instrumentArticulation", a.instrumentArticulationOk, a.instrumentArticulation,
                b.instrumentArticulationOk, b.instrumentArticulation);
        noteInt("elementIndex", a.elementIndexOk, a.elementIndex, b.elementIndexOk, b.elementIndex);
        noteBool("palmMuted", a.palmMutedOk, a.palmMuted, b.palmMutedOk, b.palmMuted);
        noteBool("dead", a.deadOk, a.dead, b.deadOk, b.dead);
        noteBool("bended", a.bendedOk, a.bended, b.bendedOk, b.bended);
        noteInt("bendType", a.bendTypeOk, a.bendType, b.bendTypeOk, b.bendType);
        noteInt("slideFlags", a.slideFlagsOk, (int32_t)a.slideFlags, b.slideFlagsOk, (int32_t)b.slideFlags);
        noteBool("hopoOrigin", a.hopoOk, a.hopoOrigin, b.hopoOk, b.hopoOrigin);
        noteBool("hopoDestination", a.hopoOk, a.hopoDestination, b.hopoOk, b.hopoDestination);
        // Batch 2-B1 note accent fields that are part of rev3 but were missing from diff detail.
        noteInt("accentFlags", a.accentFlagsOk, (int32_t)a.accentFlags, b.accentFlagsOk, (int32_t)b.accentFlags);
        noteInt("antiAccent", a.antiAccentOk, a.antiAccent, b.antiAccentOk, b.antiAccent);
    }
    for (size_t i = common; i < o.notes.size(); ++i) {
        Change c;
        c.type = "note_removed";
        c.track = (int)o.track; c.staff = (int)o.staff; c.bar = (int)o.bar;
        c.voice = (int)o.voice; c.beat = (int)o.beat; c.note = (int)i;
        c.oldVal = noteValueJson(o.notes[i]);
        c.newVal = "null";
        sink.add(c);
    }
    for (size_t i = common; i < n.notes.size(); ++i) {
        Change c;
        c.type = "note_added";
        c.track = (int)n.track; c.staff = (int)n.staff; c.bar = (int)n.bar;
        c.voice = (int)n.voice; c.beat = (int)n.beat; c.note = (int)i;
        c.oldVal = "null";
        c.newVal = noteValueJson(n.notes[i]);
        sink.add(c);
    }
}

// Forward declarations for JSON helpers defined with the summary/read builders.
static std::string timeSignatureJson(const BarMeta &bm);
static std::string keySignatureJson(const BarMeta &bm);
static std::string sectionJson(const BarMeta &bm);
static std::string tempoAutomationJson(const TempoAutomationSample &t);

static void diffSnapshots(const Snapshot &o, const Snapshot &n, ChangeSink &sink)
{
    if (o.globalBarCount != n.globalBarCount) {
        Change c;
        c.type = "bar_count_changed";
        c.field = "globalBarCount";
        c.documentScope = true;
        c.oldVal = jsonInt(o.globalBarCount);
        c.newVal = jsonInt(n.globalBarCount);
        sink.add(c);
    }
    // M2.5 bar-level TripletFeel
    {
        size_t maxBars = std::max(o.barMeta.size(), n.barMeta.size());
        for (size_t i = 0; i < maxBars; ++i) {
            if (i >= o.barMeta.size() || i >= n.barMeta.size())
                continue;
            if (o.barMeta[i].tripletFeel != n.barMeta[i].tripletFeel) {
                Change c;
                c.type = "bar_field_changed";
                c.field = "tripletFeel";
                c.bar = (int)(i + 1);
                c.oldVal = "\"" + jsonEscape(o.barMeta[i].tripletFeel) + "\"";
                c.newVal = "\"" + jsonEscape(n.barMeta[i].tripletFeel) + "\"";
                sink.add(c);
            }
            // task-50 bar context fields
            {
                const BarMeta &a = o.barMeta[i];
                const BarMeta &b = n.barMeta[i];
                auto addBar = [&](const char *field, const std::string &ov, const std::string &nv) {
                    if (ov == nv)
                        return;
                    Change c;
                    c.type = "bar_field_changed";
                    c.field = field;
                    c.bar = (int)(i + 1);
                    c.oldVal = ov;
                    c.newVal = nv;
                    sink.add(c);
                };
                addBar("timeSignature", timeSignatureJson(a), timeSignatureJson(b));
                addBar("keySignature", keySignatureJson(a), keySignatureJson(b));
                addBar("section", sectionJson(a), sectionJson(b));
                addBar("hasAnacrusis", jsonBool(a.hasAnacrusis), jsonBool(b.hasAnacrusis));
                addBar("hasFreeTime", jsonBool(a.hasFreeTime), jsonBool(b.hasFreeTime));
                // Batch 2-B1 fields that are part of rev3 but were missing from diff detail.
                addBar("repeatStart", jsonBool(a.repeatStart), jsonBool(b.repeatStart));
                addBar("repeatEnd", jsonBool(a.repeatEnd), jsonBool(b.repeatEnd));
                addBar("repeatCount", jsonInt((int64_t)a.repeatCount), jsonInt((int64_t)b.repeatCount));
                addBar("alternateEndingMask", jsonInt((int64_t)a.alternateEndingMask),
                       jsonInt((int64_t)b.alternateEndingMask));
                {
                    std::string od = "[", nd = "[";
                    for (size_t k = 0; k < a.directions.size(); ++k) {
                        if (k) od += ",";
                        od += jsonInt((int64_t)a.directions[k]);
                    }
                    for (size_t k = 0; k < b.directions.size(); ++k) {
                        if (k) nd += ",";
                        nd += jsonInt((int64_t)b.directions[k]);
                    }
                    addBar("directions", od + "]", nd + "]");
                }
            }
        }
    }
    // task-50: tempo automations (document-level)
    {
        std::string ta = "[", tb = "[";
        for (size_t i = 0; i < o.tempoAutomations.size(); ++i) {
            if (i) ta += ",";
            ta += tempoAutomationJson(o.tempoAutomations[i]);
        }
        for (size_t i = 0; i < n.tempoAutomations.size(); ++i) {
            if (i) tb += ",";
            tb += tempoAutomationJson(n.tempoAutomations[i]);
        }
        ta += "]";
        tb += "]";
        if (ta != tb) {
            Change c;
            c.type = "document_field_changed";
            c.field = "tempoAutomations";
            c.documentScope = true;
            c.oldVal = ta;
            c.newVal = tb;
            sink.add(c);
        }
    }
    size_t maxTracks = std::max(o.tracks.size(), n.tracks.size());
    for (size_t i = 0; i < maxTracks; ++i) {
        if (i >= n.tracks.size()) {
            Change c;
            c.type = "track_removed";
            c.track = (int)i;
            c.oldVal = "{\"name\":\"" + jsonEscape(o.tracks[i].name) + "\",\"staffCount\":" +
                       jsonInt(o.tracks[i].staffCount) + "}";
            c.newVal = "null";
            sink.add(c);
            continue;
        }
        if (i >= o.tracks.size()) {
            Change c;
            c.type = "track_added";
            c.track = (int)i;
            c.oldVal = "null";
            c.newVal = "{\"name\":\"" + jsonEscape(n.tracks[i].name) + "\",\"staffCount\":" +
                       jsonInt(n.tracks[i].staffCount) + "}";
            sink.add(c);
            continue;
        }
        const TrackMeta &a = o.tracks[i];
        const TrackMeta &b = n.tracks[i];
        if (a.name != b.name) {
            Change c;
            c.type = "track_field_changed";
            c.field = "name";
            c.track = (int)i;
            c.oldVal = jsonStrOrNull(true, a.name);
            c.newVal = jsonStrOrNull(true, b.name);
            sink.add(c);
        }
        if (a.staffCount != b.staffCount) {
            Change c;
            c.type = "track_field_changed";
            c.field = "staffCount";
            c.track = (int)i;
            c.oldVal = jsonInt(a.staffCount);
            c.newVal = jsonInt(b.staffCount);
            sink.add(c);
        }
        if (a.staffBarCounts != b.staffBarCounts) {
            Change c;
            c.type = "track_field_changed";
            c.field = "staffBarCounts";
            c.track = (int)i;
            std::string ov = "[", nv = "[";
            for (size_t k = 0; k < a.staffBarCounts.size(); ++k) {
                if (k) ov += ",";
                ov += jsonInt(a.staffBarCounts[k]);
            }
            for (size_t k = 0; k < b.staffBarCounts.size(); ++k) {
                if (k) nv += ",";
                nv += jsonInt(b.staffBarCounts[k]);
            }
            c.oldVal = ov + "]";
            c.newVal = nv + "]";
            sink.add(c);
        }
        // Batch 2-B2: track-level lyrics (text lines / offsets / dispatched) in rev3 diff detail.
        {
            std::string ol = trackLyricsJson(a.lyrics), nl = trackLyricsJson(b.lyrics);
            if (ol != nl) {
                Change c;
                c.type = "track_field_changed";
                c.field = "lyrics";
                c.track = (int)i;
                c.oldVal = ol;
                c.newVal = nl;
                sink.add(c);
            }
        }
    }

    size_t i = 0, j = 0;
    while (i < o.beats.size() || j < n.beats.size()) {
        if (i >= o.beats.size()) {
            Change c;
            c.type = "beat_added";
            const BeatSample &b = n.beats[j];
            c.track = (int)b.track; c.staff = (int)b.staff; c.bar = (int)b.bar;
            c.voice = (int)b.voice; c.beat = (int)b.beat;
            c.oldVal = "null";
            c.newVal = beatValueJson(b);
            sink.add(c);
            ++j;
            continue;
        }
        if (j >= n.beats.size()) {
            Change c;
            c.type = "beat_removed";
            const BeatSample &b = o.beats[i];
            c.track = (int)b.track; c.staff = (int)b.staff; c.bar = (int)b.bar;
            c.voice = (int)b.voice; c.beat = (int)b.beat;
            c.oldVal = beatValueJson(b);
            c.newVal = "null";
            sink.add(c);
            ++i;
            continue;
        }
        int cmp = compareBeatKey(o.beats[i], n.beats[j]);
        if (cmp == 0) {
            diffBeat(o.beats[i], n.beats[j], sink);
            ++i; ++j;
        } else if (cmp < 0) {
            Change c;
            c.type = "beat_removed";
            const BeatSample &b = o.beats[i];
            c.track = (int)b.track; c.staff = (int)b.staff; c.bar = (int)b.bar;
            c.voice = (int)b.voice; c.beat = (int)b.beat;
            c.oldVal = beatValueJson(b);
            c.newVal = "null";
            sink.add(c);
            ++i;
        } else {
            Change c;
            c.type = "beat_added";
            const BeatSample &b = n.beats[j];
            c.track = (int)b.track; c.staff = (int)b.staff; c.bar = (int)b.bar;
            c.voice = (int)b.voice; c.beat = (int)b.beat;
            c.oldVal = "null";
            c.newVal = beatValueJson(b);
            sink.add(c);
            ++j;
        }
    }
}

static std::string changeToJson(const Change &c)
{
    std::string o = "{\"type\":";
    appendJsonString(o, c.type);
    if (!c.field.empty()) {
        o += ",\"field\":";
        appendJsonString(o, c.field);
    }
    o += ",\"old\":";
    o += c.oldVal;
    o += ",\"new\":";
    o += c.newVal;
    o += ",\"location\":{";
    bool first = true;
    if (c.track >= 0) {
        o += "\"track\":" + jsonInt(c.track);
        first = false;
    }
    if (c.staff >= 0) {
        if (!first) o += ",";
        o += "\"staff\":" + jsonInt(c.staff);
        first = false;
    }
    if (c.bar >= 0) {
        if (!first) o += ",";
        o += "\"bar\":" + jsonInt(c.bar);
        first = false;
    }
    if (c.voice >= 0) {
        if (!first) o += ",";
        o += "\"voice\":" + jsonInt(c.voice);
        first = false;
    }
    if (c.beat >= 0) {
        if (!first) o += ",";
        o += "\"beat\":" + jsonInt(c.beat);
        first = false;
    }
    if (c.note >= 0) {
        if (!first) o += ",";
        o += "\"note\":" + jsonInt(c.note);
        first = false;
    }
    if (c.documentScope)
        o += "\"scope\":\"document\"";
    o += "}}";
    return o;
}

// ------------------------------------------------------------- JSON builders

static const char *kUnsupportedFieldsJson =
    "[\"articulations\",\"articulationNames\",\"elementNames\","
    "\"dirty\",\"dynamicName\",\"velocityCurves\","
    "\"tempoPositionUnits\",\"lastUserSelection\"]";

static std::string tuningToJson(const StaffTuningMeta &t, int staffNo)
{
    std::string o = "{\"staff\":" + std::to_string(staffNo);
    o += ",\"name\":";
    appendJsonString(o, t.name);
    o += ",\"stringCount\":" + std::to_string((unsigned long)t.stringCount);
    o += ",\"midiNumbers\":[";
    for (size_t i = 0; i < t.midiNumbers.size(); ++i) {
        if (i)
            o += ",";
        o += std::to_string((long)t.midiNumbers[i]);
    }
    o += "],\"ok\":";
    o += t.ok ? "true" : "false";
    o += "}";
    return o;
}

static std::string errorJson(const char *cmd, const std::string &error,
                             const std::string &detail = std::string())
{
    std::string o = "{\"ok\":false,\"cmd\":";
    appendJsonString(o, cmd ? cmd : "");
    o += ",\"error\":";
    appendJsonString(o, error);
    if (!detail.empty()) {
        o += ",\"detail\":";
        appendJsonString(o, detail);
    }
    o += "}";
    return o;
}

static std::string timeSignatureJson(const BarMeta &bm)
{
    if (!bm.timeOk)
        return "null";
    std::string o = "{\"numerator\":" + std::to_string((long)bm.timeNum);
    o += ",\"denominator\":" + std::to_string((long)bm.timeDen);
    o += ",\"text\":\"" + std::to_string((long)bm.timeNum) + "/" + std::to_string((long)bm.timeDen) + "\"";
    o += ",\"isTernary\":";
    o += bm.timeTernary ? "true" : "false";
    // quarterCount = 4*num/den (reduced)
    int64_t qn = 4LL * bm.timeNum, qd = bm.timeDen;
    if (qd > 0) {
        int64_t g = fracGcd(qn, qd);
        qn /= g;
        qd /= g;
    } else {
        qd = 1;
    }
    o += ",\"quarterCountNum\":" + std::to_string((long long)qn);
    o += ",\"quarterCountDen\":" + std::to_string((long long)qd);
    o += ",\"quarterCount\":\"" + std::to_string((long long)qn) + "/" + std::to_string((long long)qd) + "\"";
    o += "}";
    return o;
}

static std::string keySignatureJson(const BarMeta &bm)
{
    if (!bm.keyOk)
        return "null";
    std::string o = "{\"accidentalCount\":" + std::to_string((long)bm.keyAccidental);
    o += ",\"isMajor\":";
    o += bm.keyMajor ? "true" : "false";
    o += ",\"mode\":\"";
    o += bm.keyMajor ? "Major" : "Minor";
    o += "\",\"transposeAsSharps\":";
    o += bm.keyTransposeSharps ? "true" : "false";
    o += ",\"transposeAs\":\"";
    o += bm.keyTransposeSharps ? "Sharps" : "Flats";
    o += "\",\"text\":\"";
    o += bm.keyMajor ? "M" : "m";
    int n = bm.keyAccidental < 0 ? -bm.keyAccidental : bm.keyAccidental;
    for (int i = 0; i < n && i < 32; ++i)
        o += (bm.keyAccidental >= 0) ? '#' : 'b';
    o += "\"}";
    return o;
}

static std::string sectionJson(const BarMeta &bm)
{
    std::string o = "{\"present\":";
    o += bm.hasSection ? "true" : "false";
    if (bm.hasSection) {
        o += ",\"letter\":";
        appendJsonString(o, bm.sectionLetter);
        o += ",\"text\":";
        appendJsonString(o, bm.sectionText);
    } else {
        o += ",\"letter\":null,\"text\":null";
    }
    o += "}";
    return o;
}

static std::string tempoAutomationJson(const TempoAutomationSample &t)
{
    std::string o = "{\"barIndex\":" + std::to_string((unsigned long)t.barIndex);
    o += ",\"bar\":" + std::to_string((unsigned long)t.bar);
    o += ",\"position\":" + std::to_string(t.position);
    o += ",\"value\":" + std::to_string(t.value);
    o += ",\"unit\":" + std::to_string((long)t.unit);
    o += ",\"unitName\":";
    appendJsonString(o, t.unitName);
    o += ",\"quarterTempo\":";
    if (t.quarterOk) o += std::to_string(t.quarterTempo); else o += "null";
    o += ",\"linear\":"; o += t.linear ? "true" : "false";
    o += ",\"visible\":"; o += t.visible ? "true" : "false";
    o += "}";
    return o;
}

static std::string tempoAtBarJson(const Snapshot &s, int bar1)
{
    if (!s.tempoOk || s.tempoAutomations.empty())
        return "null";
    const TempoAutomationSample *eff = nullptr;
    for (size_t i = 0; i < s.tempoAutomations.size(); ++i) {
        const TempoAutomationSample &t = s.tempoAutomations[i];
        if (t.barIndex < (uint32_t)(bar1 - 1))
            eff = &t;
        else if (t.barIndex == (uint32_t)(bar1 - 1) && t.position <= 1e-6f)
            eff = &t;
        else
            break;
    }
    if (!eff)
        return "null";
    return tempoAutomationJson(*eff);
}

static std::string tempoChangesInBarJson(const Snapshot &s, int bar1)
{
    std::string o = "[";
    bool first = true;
    for (size_t i = 0; i < s.tempoAutomations.size(); ++i) {
        const TempoAutomationSample &t = s.tempoAutomations[i];
        if (t.barIndex != (uint32_t)(bar1 - 1))
            continue;
        if (!first) o += ",";
        first = false;
        o += tempoAutomationJson(t);
    }
    o += "]";
    return o;
}

static std::string barMetaJson(const Snapshot &s, int bar1)
{
    if (bar1 < 1 || (size_t)bar1 > s.barMeta.size())
        return "null";
    const BarMeta &bm = s.barMeta[(size_t)bar1 - 1];
    std::string o = "{\"bar\":" + std::to_string(bar1);
    o += ",\"tripletFeel\":";
    appendJsonString(o, bm.tripletFeel);
    o += ",\"repeatStart\":";
    o += bm.repeatStart ? "true" : "false";
    o += ",\"repeatEnd\":";
    o += bm.repeatEnd ? "true" : "false";
    o += ",\"repeatCount\":" + std::to_string((unsigned long)bm.repeatCount);
    o += ",\"alternateEndingMask\":" + std::to_string((long)bm.alternateEndingMask);
    o += ",\"alternateEndings\":[";
    {
        bool firstAlt = true;
        for (int e = 1; e <= 8; ++e) {
            if (bm.alternateEndingMask & (1u << (e - 1))) {
                if (!firstAlt) o += ",";
                firstAlt = false;
                o += std::to_string(e);
            }
        }
    }
    o += "],\"directions\":[";
    for (size_t di = 0; di < bm.directions.size(); ++di) {
        if (di) o += ",";
        o += std::to_string(bm.directions[di]);
    }
    o += "],\"directionsOk\":";
    o += bm.directionsOk ? "true" : "false";
    o += ",\"repeatOk\":";
    o += bm.repeatOk ? "true" : "false";
    o += ",\"timeSignature\":" + timeSignatureJson(bm);
    o += ",\"keySignature\":" + keySignatureJson(bm);
    o += ",\"section\":" + sectionJson(bm);
    o += ",\"tempo\":" + tempoAtBarJson(s, bar1);
    o += ",\"tempoChangesInBar\":" + tempoChangesInBarJson(s, bar1);
    o += ",\"hasAnacrusis\":";
    o += bm.hasAnacrusis ? "true" : "false";
    o += ",\"hasFermata\":" + jsonBool(bm.hasFermata) + ",\"fermataOk\":" + jsonBool(bm.fermataOk);
    o += ",\"hasFreeTime\":";
    o += bm.hasFreeTime ? "true" : "false";
    o += ",\"flagsOk\":";
    o += bm.flagsOk ? "true" : "false";
    o += "}";
    return o;
}

static std::string barDurationCheckJson(const BarDurationCheck &c)
{
    std::string o = "{\"voice\":" + std::to_string((unsigned long)c.voice);
    o += ",\"track\":" + std::to_string((unsigned long)c.track);
    o += ",\"staff\":" + std::to_string((unsigned long)c.staff);
    o += ",\"bar\":" + std::to_string((unsigned long)c.bar);
    o += ",\"durationSum\":\"" + std::to_string((long long)c.sumNum) + "/" + std::to_string((long long)c.sumDen) + "\"";
    o += ",\"durationSumNum\":" + std::to_string((long long)c.sumNum);
    o += ",\"durationSumDen\":" + std::to_string((long long)c.sumDen);
    o += ",\"theoryDuration\":\"" + std::to_string((long long)c.theoryNum) + "/" + std::to_string((long long)c.theoryDen) + "\"";
    o += ",\"theoryDurationNum\":" + std::to_string((long long)c.theoryNum);
    o += ",\"theoryDurationDen\":" + std::to_string((long long)c.theoryDen);
    o += ",\"hasAnacrusis\":";
    o += c.hasAnacrusis ? "true" : "false";
    o += ",\"hasFreeTime\":";
    o += c.hasFreeTime ? "true" : "false";
    o += ",\"mismatch\":";
    o += c.mismatch ? "true" : "false";
    o += ",\"reason\":";
    appendJsonString(o, c.reason);
    o += "}";
    return o;
}

// Bar-row duration aggregate. Each entry is a present voice check for this
// track/staff/bar (same bar-level theory/flags; per-voice sums).
static std::string barDurationRowJson(const Snapshot &s, int track, int staff, int bar1)
{
    std::string voices = "[";
    bool first = true;
    bool anyMismatch = false;
    bool anyExempt = false;
    for (size_t i = 0; i < s.barDurationChecks.size(); ++i) {
        const BarDurationCheck &c = s.barDurationChecks[i];
        if ((int)c.track != track || (int)c.staff != staff || (int)c.bar != bar1)
            continue;
        if (!first) voices += ",";
        first = false;
        if (!c.mismatch && (c.hasFreeTime || c.hasAnacrusis)) anyExempt = true;
        if (c.mismatch) anyMismatch = true;
        voices += barDurationCheckJson(c);
    }
    voices += "]";
    return std::string("{\"mismatch\":") + (anyMismatch ? "true" : "false") +
           ",\"exempt\":" + (anyExempt ? "true" : "false") + ",\"voices\":" + voices + "}";
}

static const char *kBarDurationConventions =
    "\"barDurationMismatch\":\"per-voice whole-note sum vs MasterBar timeSignature; free-time exempt; "
    "anacrusis allows shorter but rejects longer; warning only (no write rejection)\"";

static std::string summaryJson(const Snapshot &s, const char *cmdName)
{
    if (!s.ok) {
        std::string o = "{\"ok\":false,\"cmd\":";
        appendJsonString(o, cmdName);
        o += ",\"error\":";
        appendJsonString(o, s.error);
        if (!s.detail.empty()) {
            o += ",\"detail\":";
            appendJsonString(o, s.detail);
        }
        o += "}";
        return o;
    }
    std::string o = "{\"ok\":true,\"cmd\":";
    appendJsonString(o, cmdName);
    o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"pid\":";
    o += std::to_string((unsigned long)GetCurrentProcessId());
    o += ",\"documentId\":";
    appendJsonString(o, s.documentId);
    o += ",\"revision\":";
    appendJsonString(o, s.revision);
    o += ",\"revisionAlgorithm\":\"fnv1a64-semantic-v3\"";
    o += ",\"title\":";
    appendJsonString(o, s.title);
    o += ",\"path\":";
    appendJsonString(o, s.path);
    o += ",\"globalBarCount\":";
    o += std::to_string((unsigned long)s.globalBarCount);
    o += ",\"staves\":";
    o += std::to_string((unsigned long)s.totalStaves);
    o += ",\"counts\":{\"tracks\":";
    o += std::to_string((unsigned long long)s.tracks.size());
    o += ",\"staffBars\":";
    o += std::to_string((unsigned long long)s.totalStaffBars);
    o += ",\"beats\":";
    o += std::to_string((unsigned long long)s.totalBeats);
    o += ",\"notes\":";
    o += std::to_string((unsigned long long)s.totalNotes);
    o += "}";
    o += ",\"normalized_side_effects\":{\"filtered_empty_placeholder_beats\":";
    o += std::to_string((unsigned long)s.filteredEmptyPlaceholderBeats);
    o += ",\"rule\":\"placeholder==true && rest==true && notes empty && freeText empty; excluded from read_bars/revision/diff\"}";
    // task-50 global read context
    o += ",\"tempoOk\":";
    o += s.tempoOk ? "true" : "false";
    o += ",\"tempoDetail\":";
    appendJsonString(o, s.tempoDetail);
    o += ",\"tempoAutomations\":[";
    for (size_t i = 0; i < s.tempoAutomations.size(); ++i) {
        if (i) o += ",";
        o += tempoAutomationJson(s.tempoAutomations[i]);
    }
    o += "],\"masterBars\":[";
    for (uint32_t b = 1; b <= s.globalBarCount; ++b) {
        if (b > 1) o += ",";
        o += barMetaJson(s, (int)b);
    }
    o += "],\"sections\":[";
    {
        bool first = true;
        for (size_t i = 0; i < s.barMeta.size(); ++i) {
            if (!s.barMeta[i].sectionOk || !s.barMeta[i].hasSection)
                continue;
            if (!first) o += ",";
            first = false;
            o += "{\"bar\":" + std::to_string((unsigned long)(i + 1));
            o += ",\"letter\":";
            appendJsonString(o, s.barMeta[i].sectionLetter);
            o += ",\"text\":";
            appendJsonString(o, s.barMeta[i].sectionText);
            o += "}";
        }
    }
    o += "],\"barDurationMismatch\":{\"count\":";
    {
        uint64_t cnt = 0;
        std::string issues;
        bool first = true;
        for (size_t i = 0; i < s.barDurationChecks.size(); ++i) {
            const BarDurationCheck &c = s.barDurationChecks[i];
            if (!c.mismatch)
                continue;
            ++cnt;
            if (!first) issues += ",";
            first = false;
            issues += barDurationCheckJson(c);
        }
        o += std::to_string((unsigned long long)cnt);
        o += ",\"issues\":[" + issues + "]}";
    }
    o += ",\"tracks\":[";
    for (size_t i = 0; i < s.tracks.size(); ++i) {
        const TrackMeta &t = s.tracks[i];
        if (i)
            o += ",";
        o += "{\"index\":";
        o += std::to_string((unsigned long)t.index);
        o += ",\"name\":";
        appendJsonString(o, t.name);
        o += ",\"rawName\":";
        appendJsonString(o, t.rawName);
        o += ",\"shortName\":";
        appendJsonString(o, t.shortName);
        o += ",\"color\":{\"ok\":"; o += t.colorOk ? "true" : "false";
        o += ",\"r\":" + std::to_string((int)t.colorR) + ",\"g\":" + std::to_string((int)t.colorG) + ",\"b\":" + std::to_string((int)t.colorB) + "}";
        o += ",\"icon\":{\"ok\":"; o += t.iconOk ? "true" : "false"; o += ",\"id\":" + std::to_string(t.iconId) + "}";
        o += ",\"midi\":{\"ok\":"; o += t.midiOk ? "true" : "false";
        o += ",\"port\":" + std::to_string(t.midiPort) + ",\"primary\":" + std::to_string(t.midiPrimary) +
             ",\"secondary\":" + std::to_string(t.midiSecondary) + ",\"forceOneChannelPerString\":" + (t.midiForce ? "true" : "false") + "}";
        o += ",\"volume\":" + std::to_string(t.volume) + ",\"pan\":" + std::to_string(t.pan);
        o += ",\"channelStripOk\":"; o += t.channelStripOk ? "true" : "false";
        o += ",\"channelStrip\":[";
        for (size_t ci = 0; ci < t.channelStrip.size(); ++ci) {
            if (ci) o += ",";
            o += std::to_string(t.channelStrip[ci]);
        }
        o += "]";
        o += ",\"staffCount\":";
        o += std::to_string((unsigned long)t.staffCount);
        o += ",\"staffBarCounts\":[";
        for (size_t k = 0; k < t.staffBarCounts.size(); ++k) {
            if (k)
                o += ",";
            o += std::to_string((unsigned long)t.staffBarCounts[k]);
        }
        o += "],\"beatCount\":";
        o += std::to_string((unsigned long long)t.beatCount);
        o += ",\"noteCount\":";
        o += std::to_string((unsigned long long)t.noteCount);
        o += ",\"instrumentType\":";
        if (t.instrumentTypeOk)
            o += std::to_string((unsigned long)t.instrumentType);
        else
            o += "null";
        o += ",\"stringed\":";
        o += t.stringed ? "true" : "false";
        o += ",\"tuningSupported\":";
        o += t.tuningSupported ? "true" : "false";
        o += ",\"stringCount\":";
        o += (t.staffTunings.empty() ? std::string("null")
                                     : std::to_string((unsigned long)t.staffTunings[0].stringCount));
        o += ",\"tunings\":[";
        for (size_t k = 0; k < t.staffTunings.size(); ++k) {
            if (k)
                o += ",";
            o += tuningToJson(t.staffTunings[k], (int)(k + 1));
        }
        o += "],\"tuning\":";
        if (t.staffTunings.empty())
            o += "null";
        else
            o += tuningToJson(t.staffTunings[0], 1);
        // Batch 2-B2: track-level lyrics (authoritative line text + 0-based offset + dispatched)
        o += ",\"lyrics\":";
        o += trackLyricsJson(t.lyrics);
        o += "}";
    }
    o += "],\"unsupportedFields\":";
    o += kUnsupportedFieldsJson;
    o += ",\"conventions\":{\"bar\":\"1-based global bar (MasterBar index + 1)\","
         "\"staff\":\"1-based staff slot within the track\","
         "\"voice\":\"1-based voice slot (1..4)\",\"beat\":\"0-based index within the voice\","
         "\"string\":\"legacy alias of stringIndex (GPIF 0-based index)\","
         "\"stringIndex\":\"GPIF 0-based string index\","
         "\"stringNumber\":\"1-based player string number = stringCount - stringIndex, only for stringed tracks (guitar/bass etc.); null on piano/vocal/drums\","
         "\"rhythm\":\"canonical note-value name (whole..128th or unknown)\","
         "\"duration\":\"full-note fraction numerator/denominator\","
         "\"tripletFeel\":\"bar-level TripletFeel string from MasterBar (e.g. Triplet16th)\","
         "\"dynamicRaw\":\"am::music::Dynamic enum value (numeric only; name mapping not verified)\","
         "\"ottaviaRaw\":\"gp::core::Ottavia enum value (numeric only)\","
         "\"velocity\":\"Note::midiVelocity() raw int (absolute; range/units not verified)\","
         "\"relativeVelocity\":\"Note::relativeVelocity() raw int\","
         "\"soundIndex\":\"Beat::soundIndex() int (active sound index; 0 if none/unresolved)\","
         "\"legatoOrigin\":\"Beat::isLegatoOrigin() bool\","
         "\"legatoDestination\":\"Beat::isLegatoDestination() bool\","
         "\"dead\":\"Beat::isDead() bool\",\"deadSlapped\":\"Beat::isDeadSlapped() bool\","
         "\"accidental\":\"Note::accidental() enum int (numeric only)\","
         "\"instrumentArticulation\":\"Note::instrumentArticulation() index (drums etc.)\","
         "\"elementIndex\":\"InstrumentSetElement::index() derived from instrumentArticulation on drum tracks (null otherwise)\","
         "\"palmMuted\":\"Note::isPalmMuted() bool\",\"dead\":\"Note::isDead() bool\","
         "\"tempo\":\"effective Tempo automation at bar start (value/unit 0..5/quarterTempo); no tempoValue/tempoManager calls\","
         "\"tempoChangesInBar\":\"Tempo automations with barIndex==bar-1\","
         "\"timeSignature\":\"MasterBar::timeSignature n/d + quarterCount=4n/d\","
         "\"keySignature\":\"concertKeySignature (accidentalCount/isMajor/transposeAsSharps)\","
         "\"section\":\"hasSection is authoritative; letter/text read only when present\","
         "\"hasAnacrusis\":\"MasterBar::hasAnacrusis flag\",\"hasFreeTime\":\"MasterBar::hasFreeTime flag\","
         "\"barDurationMismatch\":\"per-voice whole-note duration sum vs timeSignature; free-time exempt; anacrusis may be shorter, not longer; warning only\"}";
    o += "}";
    return o;
}

struct ReadBarsParams {
    bool allTracks = true;
    std::vector<int> tracks;
    int barFrom = 0;
    int barTo = 0;
    std::string documentId;
};

struct BarRange {
    size_t begin = 0;
    size_t end = 0;
};

// 1-based player string number for stringed tracks (guitar/bass etc.):
// stringNumber = stringCount - stringIndex. Returns false (=> caller emits
// null) for non-stringed tracks (piano/vocal/drums) or invalid indexes.
static bool noteStringNumber(const TrackMeta &tm, uint32_t staff1, uint32_t stringNo, int &out)
{
    if (!tm.stringed || staff1 < 1 || (size_t)staff1 > tm.staffTunings.size())
        return false;
    const StaffTuningMeta &st = tm.staffTunings[(size_t)staff1 - 1];
    if (!st.ok || st.stringCount == 0 || stringNo >= st.stringCount)
        return false;
    out = (int)st.stringCount - (int)stringNo;
    return true;
}

static std::string readBarsJson(const ReadBarsParams &p)
{
    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap->ok) {
        std::string o = "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":";
        appendJsonString(o, snap->error);
        if (!snap->detail.empty()) {
            o += ",\"detail\":";
            appendJsonString(o, snap->detail);
        }
        o += "}";
        return o;
    }
    if (!p.documentId.empty() && p.documentId != snap->documentId) {
        std::string o = "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, p.documentId);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, snap->documentId);
        o += "}";
        return o;
    }
    size_t nTracks = snap->tracks.size();
    std::vector<int> reqTracks;
    if (p.allTracks) {
        for (size_t i = 0; i < nTracks; ++i)
            reqTracks.push_back((int)i);
    } else {
        for (size_t i = 0; i < p.tracks.size(); ++i) {
            int t = p.tracks[i];
            if (t < 0 || (size_t)t >= nTracks) {
                std::string o = "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"track_index_out_of_range\",\"track\":" +
                                std::to_string(t) + ",\"trackCount\":" +
                                std::to_string((unsigned long long)nTracks) + "}";
                return o;
            }
            reqTracks.push_back(t);
        }
    }
    if (p.barFrom < 1 || p.barTo < p.barFrom) {
        return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"invalid_bar_range\"}";
    }
    if ((uint32_t)p.barTo > snap->globalBarCount) {
        std::string o = "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"bar_range_out_of_bounds\",\"barFrom\":" +
                        std::to_string(p.barFrom) + ",\"barTo\":" + std::to_string(p.barTo) +
                        ",\"globalBarCount\":" + std::to_string((unsigned long)snap->globalBarCount) + "}";
        return o;
    }

    // Index beat ranges by (track, staff, bar). The snapshot beats vector is
    // ordered by track, staff, bar, voice, beat.
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, BarRange> ranges;
    {
        size_t i = 0;
        while (i < snap->beats.size()) {
            const BeatSample &b = snap->beats[i];
            size_t j = i + 1;
            while (j < snap->beats.size() && snap->beats[j].track == b.track &&
                   snap->beats[j].staff == b.staff && snap->beats[j].bar == b.bar)
                ++j;
            BarRange r;
            r.begin = i;
            r.end = j;
            ranges[std::make_tuple(b.track, b.staff, b.bar)] = r;
            i = j;
        }
    }

    std::string o = "{\"ok\":true,\"cmd\":\"read_bars\",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"pid\":";
    o += std::to_string((unsigned long)GetCurrentProcessId());
    o += ",\"documentId\":";
    appendJsonString(o, snap->documentId);
    o += ",\"revision\":";
    appendJsonString(o, snap->revision);
    o += ",\"trackIds\":[";
    for (size_t i = 0; i < reqTracks.size(); ++i) {
        if (i)
            o += ",";
        o += std::to_string(reqTracks[i]);
    }
    o += "],\"barFrom\":";
    o += std::to_string(p.barFrom);
    o += ",\"barTo\":";
    o += std::to_string(p.barTo);
    o += ",\"globalBarCount\":";
    o += std::to_string((unsigned long)snap->globalBarCount);
    o += ",\"stringIndexBase\":0";
    o += ",\"normalized_side_effects\":{\"filtered_empty_placeholder_beats\":";
    o += std::to_string((unsigned long)snap->filteredEmptyPlaceholderBeats);
    o += ",\"rule\":\"placeholder==true && rest==true && notes empty && freeText empty; excluded from read_bars/revision/diff\"}";
    o += ",\"tempoOk\":";
    o += snap->tempoOk ? "true" : "false";
    o += ",\"tempoDetail\":";
    appendJsonString(o, snap->tempoDetail);
    o += ",\"tempoAutomations\":[";
    for (size_t i = 0; i < snap->tempoAutomations.size(); ++i) {
        if (i) o += ",";
        o += tempoAutomationJson(snap->tempoAutomations[i]);
    }
    o += "],\"sections\":[";
    {
        bool first = true;
        for (size_t i = 0; i < snap->barMeta.size(); ++i) {
            if (!snap->barMeta[i].sectionOk || !snap->barMeta[i].hasSection)
                continue;
            if (!first) o += ",";
            first = false;
            o += "{\"bar\":" + std::to_string((unsigned long)(i + 1));
            o += ",\"letter\":";
            appendJsonString(o, snap->barMeta[i].sectionLetter);
            o += ",\"text\":";
            appendJsonString(o, snap->barMeta[i].sectionText);
            o += "}";
        }
    }
    o += "],\"bars\":[";
    bool firstBar = true;
    for (size_t ri = 0; ri < reqTracks.size(); ++ri) {
        int ti = reqTracks[ri];
        const TrackMeta &tm = snap->tracks[(size_t)ti];
        for (size_t si = 0; si < tm.staffBarCounts.size(); ++si) {
            uint32_t staffNo = (uint32_t)(si + 1);
            uint32_t staffBars = tm.staffBarCounts[si];
            for (int barNo = p.barFrom; barNo <= p.barTo; ++barNo) {
                if (!firstBar)
                    o += ",";
                firstBar = false;
                bool exists = (uint32_t)barNo <= staffBars;
                o += "{\"track\":" + std::to_string(ti);
                o += ",\"staff\":" + std::to_string((unsigned long)staffNo);
                o += ",\"bar\":" + std::to_string(barNo);
                o += ",\"exists\":";
                o += exists ? "true" : "false";
                // M2.5 bar-level TripletFeel
                if (barNo >= 1 && (size_t)barNo <= snap->barMeta.size()) {
                    const BarMeta &bm = snap->barMeta[(size_t)barNo - 1];
                    o += ",\"tripletFeel\":";
                    appendJsonString(o, bm.tripletFeel);
                    o += ",\"tripletFeelRaw\":" + std::to_string((unsigned long)bm.tripletFeelRaw);
                    o += ",\"tripletFeelPresent\":";
                    o += bm.hasTripletFeel ? "true" : "false";
                    o += ",\"repeatStart\":"; o += bm.repeatStart ? "true" : "false";
                    o += ",\"repeatEnd\":"; o += bm.repeatEnd ? "true" : "false";
                    o += ",\"repeatCount\":" + std::to_string((unsigned long)bm.repeatCount);
                    o += ",\"alternateEndingMask\":" + std::to_string((long)bm.alternateEndingMask);
                    o += ",\"alternateEndings\":[";
                    {
                        bool firstAlt = true;
                        for (int e = 1; e <= 8; ++e) {
                            if (bm.alternateEndingMask & (1u << (e - 1))) {
                                if (!firstAlt) o += ",";
                                firstAlt = false;
                                o += std::to_string(e);
                            }
                        }
                    }
                    o += "],\"directions\":[";
                    for (size_t di = 0; di < bm.directions.size(); ++di) {
                        if (di) o += ",";
                        o += std::to_string(bm.directions[di]);
                    }
                    o += "]";
                    o += ",\"tempo\":" + tempoAtBarJson(*snap, barNo);
                    o += ",\"tempoChangesInBar\":" + tempoChangesInBarJson(*snap, barNo);
                    o += ",\"timeSignature\":" + timeSignatureJson(bm);
                    o += ",\"keySignature\":" + keySignatureJson(bm);
                    o += ",\"section\":" + sectionJson(bm);
                    o += ",\"hasAnacrusis\":";
                    o += bm.hasAnacrusis ? "true" : "false";
                    o += ",\"hasFermata\":" + jsonBool(bm.hasFermata) + ",\"fermataOk\":" + jsonBool(bm.fermataOk);
                    o += ",\"hasFreeTime\":";
                    o += bm.hasFreeTime ? "true" : "false";
                    o += ",\"flagsOk\":";
                    o += bm.flagsOk ? "true" : "false";
                } else {
                    o += ",\"tripletFeel\":null,\"tripletFeelRaw\":null,\"tripletFeelPresent\":false"
                         ",\"tempo\":null,\"tempoChangesInBar\":[],\"timeSignature\":null,\"keySignature\":null,"
                         "\"section\":{\"present\":false,\"letter\":null,\"text\":null},"
                         "\"hasAnacrusis\":false,\"hasFermata\":false,\"fermataOk\":false,\"hasFreeTime\":false,\"flagsOk\":false";
                }
                o += ",\"barDurationMismatch\":" + barDurationRowJson(*snap, ti, (int)staffNo, barNo);
                // Collect beats for this bar from the range.
                BarRange br;
                bool hasRange = false;
                if (exists) {
                    auto it = ranges.find(std::make_tuple((uint32_t)ti, staffNo, (uint32_t)barNo));
                    if (it != ranges.end()) {
                        br = it->second;
                        hasRange = true;
                    }
                }
                bool empty = true;
                if (hasRange) {
                    for (size_t k = br.begin; k < br.end; ++k) {
                        if (snap->beats[k].voice >= 1 && snap->beats[k].voice <= 4) {
                            empty = false;
                            break;
                        }
                    }
                }
                o += ",\"empty\":";
                o += empty ? "true" : "false";
                o += ",\"voices\":[";
                for (int v = 1; v <= 4; ++v) {
                    if (v > 1)
                        o += ",";
                    o += "{\"voice\":" + std::to_string(v) + ",\"present\":";
                    bool present = false;
                    if (hasRange) {
                        for (size_t k = br.begin; k < br.end; ++k) {
                            if ((int)snap->beats[k].voice == v) {
                                present = true;
                                break;
                            }
                        }
                    }
                    o += present ? "true" : "false";
                    o += ",\"beats\":[";
                    bool firstBeat = true;
                    if (hasRange) {
                        for (size_t k = br.begin; k < br.end; ++k) {
                            const BeatSample &b = snap->beats[k];
                            if ((int)b.voice != v)
                                continue;
                            if (!firstBeat)
                                o += ",";
                            firstBeat = false;
                            o += "{\"beat\":" + std::to_string((unsigned long)b.beat);
                            o += ",\"placeholder\":";
                            o += b.placeholder ? "true" : "false";
                            o += ",\"rest\":";
                            o += b.rest ? "true" : "false";
                            o += ",\"freeText\":";
                            if (b.hasFreeText)
                                appendJsonString(o, b.freeText);
                            else
                                o += "null";
                            o += ",\"chordId\":";
                            if (b.chordOk && !b.chordId.empty()) appendJsonString(o, b.chordId); else o += "null";
                            o += ",\"chord\":";
                            o += chordJson(b);
                            o += ",\"rhythm\":";
                            appendJsonString(o, b.rhythmName);
                            o += ",\"rhythmRaw\":" + std::to_string((unsigned long)b.rhythmValue);
                            o += ",\"dots\":" + std::to_string((unsigned long)b.dots);
                            o += ",\"tuplet\":" + tupletJson(b);
                            o += ",\"secondaryTuplet\":" + secondaryTupletJson(b);
                            o += ",\"duration\":" + durationJson(b);
                            o += ",\"dynamicRaw\":" + jsonOptInt(b.dynamicOk, b.dynamicRaw);
                            o += ",\"ottaviaRaw\":" + jsonOptInt(b.ottaviaOk, b.ottaviaRaw);
                            o += ",\"soundIndex\":" + jsonOptInt(b.soundIndexOk, b.soundIndex);
                            o += ",\"legatoOrigin\":";
                            o += b.legatoOk ? (b.legatoOrigin ? "true" : "false") : "null";
                            o += ",\"legatoDestination\":";
                            o += b.legatoOk ? (b.legatoDestination ? "true" : "false") : "null";
                            o += ",\"dead\":";
                            o += b.deadOk ? (b.dead ? "true" : "false") : "null";
                            o += ",\"deadSlapped\":";
                            o += b.deadOk ? (b.deadSlapped ? "true" : "false") : "null";
                            o += beatEffectsJson(b);
                            o += ",\"notes\":[";
                            for (size_t ni = 0; ni < b.notes.size(); ++ni) {
                                if (ni)
                                    o += ",";
                                const NoteSample &n = b.notes[ni];
                                o += "{\"index\":" + std::to_string((unsigned long long)ni);
                                o += ",\"midi\":" + std::to_string((long)n.midi);
                                o += ",\"string\":" + std::to_string((unsigned long)n.stringNo);
                                o += ",\"stringIndex\":" + std::to_string((unsigned long)n.stringNo);
                                o += ",\"stringNumber\":";
                                int sn = 0;
                                if (noteStringNumber(tm, staffNo, n.stringNo, sn))
                                    o += std::to_string(sn);
                                else
                                    o += "null";
                                o += ",\"fret\":" + std::to_string((long)n.fret);
                                o += ",\"tieOrigin\":";
                                o += n.tieOrigin ? "true" : "false";
                                o += ",\"tieDestination\":";
                                o += n.tieDestination ? "true" : "false";
                                o += ",\"velocity\":" + jsonOptInt(n.midiVelocityOk, n.midiVelocity);
                                o += ",\"relativeVelocity\":" + jsonOptInt(n.relativeVelocityOk, n.relativeVelocity);
                                o += ",\"accidental\":" + jsonOptInt(n.accidentalOk, n.accidental);
                                o += ",\"instrumentArticulation\":" + jsonOptInt(n.instrumentArticulationOk, n.instrumentArticulation);
                                o += ",\"elementIndex\":" + jsonOptInt(n.elementIndexOk, n.elementIndex);
                                o += ",\"palmMuted\":";
                                o += n.palmMutedOk ? (n.palmMuted ? "true" : "false") : "null";
                                o += ",\"dead\":";
                                o += n.deadOk ? (n.dead ? "true" : "false") : "null";
                                o += ",\"accentFlags\":" + jsonOptInt(n.accentFlagsOk, n.accentFlags);
                                o += ",\"antiAccent\":" + jsonOptInt(n.antiAccentOk, n.antiAccent);
                                o += noteTechniqueJson(n);
                                o += "}";
                            }
                            o += "]}";
                        }
                    }
                    o += "]}";
                }
                o += "]}";
            }
        }
    }
    o += "],\"unsupportedFields\":";
    o += kUnsupportedFieldsJson;
    o += ",\"conventions\":{\"bar\":\"1-based global bar\",\"staff\":\"1-based\","
         "\"voice\":\"1-based (1..4)\",\"beat\":\"0-based within voice\","
         "\"note\":\"0-based within beat\","
         "\"string\":\"legacy alias of stringIndex (GPIF 0-based)\","
         "\"stringIndex\":\"GPIF 0-based string index\","
         "\"stringNumber\":\"1-based player string number = stringCount - stringIndex; only for stringed tracks, null on piano/vocal/drums\","
         "\"rhythm\":\"canonical note-value name derived from duration/dots/tuplet (whole..128th or unknown)\","
         "\"duration\":\"full-note fraction 'num/den' (e.g. quarter=1/4, dotted eighth=3/16, 16th triplet=1/24)\","
         "\"tripletFeel\":\"bar-level MasterBar TripletFeel string (canonical)\","
         "\"dynamicRaw\":\"am::music::Dynamic enum value via Beat::dynamic()->value() (numeric only; name mapping not verified)\","
         "\"ottaviaRaw\":\"gp::core::Ottavia enum value via Beat::ottavia() (numeric only)\","
         "\"velocity\":\"Note::midiVelocity() raw int (absolute; range/units not verified)\","
         "\"relativeVelocity\":\"Note::relativeVelocity() raw int\","
         "\"soundIndex\":\"Beat::soundIndex() int (active sound index; 0 if none/unresolved)\","
         "\"legatoOrigin\":\"Beat::isLegatoOrigin() bool\","
         "\"legatoDestination\":\"Beat::isLegatoDestination() bool\","
         "\"dead\":\"Beat::isDead() bool\",\"deadSlapped\":\"Beat::isDeadSlapped() bool\","
         "\"accidental\":\"Note::accidental() enum int (numeric only)\","
         "\"instrumentArticulation\":\"Note::instrumentArticulation() index (drums etc.)\","
         "\"elementIndex\":\"InstrumentSetElement::index() derived from instrumentArticulation on drum tracks (null otherwise)\","
         "\"palmMuted\":\"Note::isPalmMuted() bool\",\"dead\":\"Note::isDead() bool\","
         "\"tempo\":\"effective Tempo automation at bar start (value/unit/quarterTempo; no tempoValue call)\","
         "\"tempoChangesInBar\":\"Tempo automations with barIndex==bar-1\","
         "\"timeSignature\":\"MasterBar::timeSignature n/d + quarterCount=4n/d\","
         "\"keySignature\":\"concertKeySignature (accidentalCount/isMajor/transposeAsSharps)\","
         "\"section\":\"hasSection is authoritative; present=true may have empty letter/text\","
         "\"barDurationMismatch\":\"per-voice whole-note duration sum vs timeSignature; free-time exempt; anacrusis may be shorter, not longer; warning only\"}";
    o += "}";
    return o;
}

// Pure snapshot-diff -> get_changes JSON payload (no live GP8 calls; unit-testable).
static std::string changesJsonForSnapshots(const Snapshot &oldSnap, const Snapshot &snap,
                                           const std::string &sinceRev)
{
    ChangeSink sink;
    diffSnapshots(oldSnap, snap, sink);
    if (sink.total == 0) {
        std::string o = "{\"ok\":false,\"cmd\":\"get_changes\",\"error\":\"revision_diff_inconsistent\",\"sinceRevision\":";
        appendJsonString(o, sinceRev);
        o += ",\"currentRevision\":";
        appendJsonString(o, snap.revision);
        o += "}";
        return o;
    }
    std::string o = "{\"ok\":true,\"cmd\":\"get_changes\",\"documentId\":";
    appendJsonString(o, snap.documentId);
    o += ",\"sinceRevision\":";
    appendJsonString(o, sinceRev);
    o += ",\"currentRevision\":";
    appendJsonString(o, snap.revision);
    o += ",\"revisionAlgorithm\":\"fnv1a64-semantic-v3\",\"unchanged\":false,\"changeCount\":";
    o += std::to_string((unsigned long long)sink.items.size());
    o += ",\"totalChanges\":";
    o += std::to_string((unsigned long long)sink.total);
    o += ",\"truncated\":";
    o += sink.truncated ? "true" : "false";
    o += ",\"changes\":[";
    for (size_t i = 0; i < sink.items.size(); ++i) {
        if (i)
            o += ",";
        o += changeToJson(sink.items[i]);
    }
    o += "],\"unsupportedFields\":";
    o += kUnsupportedFieldsJson;
    o += "}";
    return o;
}

static std::string getChangesJson(const std::string &reqDocId, const std::string &sinceRev)
{
    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap->ok) {
        std::string o = "{\"ok\":false,\"cmd\":\"get_changes\",\"error\":\"revision_compute_failed\",\"detail\":";
        appendJsonString(o, snap->detail.empty() ? snap->error : snap->detail);
        o += ",\"rootError\":";
        appendJsonString(o, snap->error);
        o += "}";
        return o;
    }
    if (reqDocId != snap->documentId) {
        std::string o = "{\"ok\":false,\"cmd\":\"get_changes\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, reqDocId);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, snap->documentId);
        o += "}";
        return o;
    }
    if (sinceRev == snap->revision) {
        std::string o = "{\"ok\":true,\"cmd\":\"get_changes\",\"documentId\":";
        appendJsonString(o, snap->documentId);
        o += ",\"sinceRevision\":";
        appendJsonString(o, sinceRev);
        o += ",\"currentRevision\":";
        appendJsonString(o, snap->revision);
        o += ",\"revisionAlgorithm\":\"fnv1a64-semantic-v3\",\"unchanged\":true,"
             "\"changeCount\":0,\"totalChanges\":0,\"truncated\":false,\"changes\":[]}";
        return o;
    }
    std::shared_ptr<Snapshot> old = findCachedSnapshot(snap->documentId, sinceRev);
    if (!old) {
        std::string o = "{\"ok\":false,\"cmd\":\"get_changes\",\"error\":\"revision_not_recorded\",\"documentId\":";
        appendJsonString(o, snap->documentId);
        o += ",\"sinceRevision\":";
        appendJsonString(o, sinceRev);
        o += ",\"currentRevision\":";
        appendJsonString(o, snap->revision);
        o += ",\"hint\":\"call gp8_get_score_summary / gp8_read_bars before the edit so the old revision snapshot is recorded\","
             "\"recordedRevisions\":[";
        {
            std::lock_guard<std::mutex> lk(g_cacheMutex);
            bool first = true;
            for (auto &c : g_snapCache) {
                if (c && c->documentId == snap->documentId) {
                    if (!first)
                        o += ",";
                    first = false;
                    appendJsonString(o, c->revision);
                }
            }
        }
        o += "]}";
        return o;
    }
    return changesJsonForSnapshots(*old, *snap, sinceRev);
}


// task-60: per-bar semantic hashes for the out-of-scope check. This is O(staffBars + beats),
// independent of the 3000-entry diff response cap, and does not treat in-scope changes as
// suspicious just because the full diff is truncated.
static uint64_t semMixBytes(uint64_t h, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}
static uint64_t semMixU64(uint64_t h, uint64_t v) { return semMixBytes(h, &v, sizeof(v)); }
static uint64_t semMixI32(uint64_t h, int32_t v) { return semMixU64(h, (uint64_t)(uint32_t)v); }
static uint64_t semMixStr(uint64_t h, const std::string &s)
{
    uint64_t n = (uint64_t)s.size();
    h = semMixU64(h, n);
    return semMixBytes(h, s.data(), s.size());
}

static std::string stripDynamicRawField(std::string s)
{
    size_t p = s.find(",\"dynamicRaw\":");
    if (p == std::string::npos) return s;
    size_t q = s.find(',', p + 1);
    if (q == std::string::npos) q = s.find('}', p + 1);
    if (q == std::string::npos) return s;
    s.erase(p, q - p);
    return s;
}

static uint64_t buildBarSemanticHashes(const Snapshot &s,
                                       std::map<std::tuple<int, int, int, int>, uint64_t> &out,
                                       bool stripDynamic = false)
{
    const uint64_t kOffset = 1469598103934665603ULL;
    for (size_t i = 0; i < s.beats.size(); ++i) {
        const BeatSample &b = s.beats[i];
        std::tuple<int, int, int, int> key((int)b.track, (int)b.staff, (int)b.bar, (int)b.voice);
        auto it = out.find(key);
        if (it == out.end())
            it = out.emplace(key, kOffset).first;
        std::string payload = beatValueJson(b);
        if (stripDynamic) payload = stripDynamicRawField(payload);
        payload += beatEffectsJson(b);
        it->second = semMixStr(it->second, payload);
    }
    // Document/global semantic fields that content edits must never change.
    uint64_t g = kOffset;
    g = semMixU64(g, (uint64_t)s.globalBarCount);
    g = semMixU64(g, (uint64_t)s.totalStaves);
    g = semMixU64(g, (uint64_t)s.barMeta.size());
    for (size_t i = 0; i < s.barMeta.size(); ++i) {
        const BarMeta &bm = s.barMeta[i];
        g = semMixU64(g, (uint64_t)bm.bar);
        g = semMixU64(g, (uint64_t)bm.ok);
        g = semMixU64(g, (uint64_t)bm.timeOk);
        g = semMixI32(g, bm.timeNum);
        g = semMixI32(g, bm.timeDen);
        g = semMixU64(g, (uint64_t)bm.timeTernary);
        g = semMixU64(g, (uint64_t)bm.keyOk);
        g = semMixI32(g, bm.keyAccidental);
        g = semMixU64(g, (uint64_t)bm.keyMajor);
        g = semMixU64(g, (uint64_t)bm.keyTransposeSharps);
        g = semMixU64(g, (uint64_t)bm.sectionOk);
        g = semMixU64(g, (uint64_t)bm.hasSection);
        g = semMixStr(g, bm.sectionLetter);
        g = semMixStr(g, bm.sectionText);
        g = semMixU64(g, (uint64_t)bm.flagsOk);
        g = semMixU64(g, (uint64_t)bm.hasAnacrusis);
        g = semMixU64(g, (uint64_t)bm.hasFreeTime);
    }
    // Batch 2-B1: bar-level mutable fields keyed by bar under a synthetic track=-1 key,
    // so the out-of-scope check scopes them by bar range only (tripletFeel / repeat /
    // alternateEndings / directions are MasterBar-level, not per track/staff/voice).
    for (size_t i = 0; i < s.barMeta.size(); ++i) {
        const BarMeta &bm = s.barMeta[i];
        uint64_t bh = kOffset;
        bh = semMixU64(bh, (uint64_t)bm.hasTripletFeel);
        bh = semMixU64(bh, (uint64_t)bm.tripletFeelRaw);
        bh = semMixStr(bh, bm.tripletFeel);
        bh = semMixU64(bh, (uint64_t)bm.repeatStart);
        bh = semMixU64(bh, (uint64_t)bm.repeatEnd);
        bh = semMixU64(bh, (uint64_t)bm.repeatCount);
        bh = semMixU64(bh, (uint64_t)bm.alternateEndingMask);
        bh = semMixU64(bh, (uint64_t)bm.directions.size());
        for (size_t k = 0; k < bm.directions.size(); ++k)
            bh = semMixI32(bh, bm.directions[k]);
        // Batch 2-B2: Tempo automation points of this bar are bar-scoped (bar range only).
        // (removed from the document-global hash so set_tempo_automation is allowed to change them)
        uint64_t tc = 0;
        for (size_t ti = 0; ti < s.tempoAutomations.size(); ++ti) {
            const TempoAutomationSample &t = s.tempoAutomations[ti];
            if (t.barIndex != (uint32_t)(bm.bar - 1)) continue;
            ++tc;
            uint32_t pb = 0, vb = 0; memcpy(&pb, &t.position, 4); memcpy(&vb, &t.value, 4);
            bh = semMixU64(bh, (uint64_t)pb);
            bh = semMixU64(bh, (uint64_t)vb);
            bh = semMixI32(bh, t.unit);
            bh = semMixU64(bh, (uint64_t)t.linear);
            bh = semMixU64(bh, (uint64_t)t.visible);
        }
        bh = semMixU64(bh, tc);
        out[std::make_tuple(-1, 0, (int)bm.bar, 0)] = bh;
    }
    // Batch 2-B2: track-level lyrics are keyed at (track, staff=0, bar=1, voice=0), so a
    // lyrics change is in scope iff target_scope includes the track and bar 1.
    for (size_t ti = 0; ti < s.tracks.size(); ++ti) {
        const TrackLyricsSample &ly = s.tracks[ti].lyrics;
        uint64_t lh = kOffset;
        lh = semMixU64(lh, (uint64_t)ly.ok);
        if (ly.ok) {
            lh = semMixU64(lh, (uint64_t)ly.dispatched);
            for (int li = 0; li < 5; ++li) {
                lh = semMixStr(lh, ly.text[li]);
                lh = semMixU64(lh, (uint64_t)ly.offset[li]);
            }
        }
        out[std::make_tuple((int)ti, 0, 1, 0)] = lh;
    }
    g = semMixU64(g, (uint64_t)s.tracks.size());
    for (size_t i = 0; i < s.tracks.size(); ++i) {
        const TrackMeta &t = s.tracks[i];
        g = semMixU64(g, (uint64_t)t.index);
        g = semMixStr(g, t.name);
        g = semMixU64(g, (uint64_t)t.staffCount);
        g = semMixU64(g, (uint64_t)t.instrumentType);
        g = semMixU64(g, (uint64_t)t.stringed);
        g = semMixU64(g, (uint64_t)t.pitched);
        g = semMixU64(g, (uint64_t)t.percussion);
        g = semMixU64(g, (uint64_t)t.staffBarCounts.size());
        for (size_t k = 0; k < t.staffBarCounts.size(); ++k)
            g = semMixU64(g, (uint64_t)t.staffBarCounts[k]);
    }
    return g;
}
