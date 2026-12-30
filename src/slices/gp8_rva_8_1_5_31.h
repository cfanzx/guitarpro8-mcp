#ifndef GP8_RVA_8_1_5_31_H
#define GP8_RVA_8_1_5_31_H
// Extracted verbatim from Gp8HandM25.cpp (GP8 8.1.5.31 RVA offsets + version metadata).
// ------------------------------------------------------------ version/limits

static const char *kDllVersion = "m25-0.19.3";
static const size_t kMaxRequestFrame = 4u * 1024u * 1024u;   // 4 MiB
static const size_t kMaxResponseFrame = 16u * 1024u * 1024u; // 16 MiB
static const DWORD kPipeReadIdleTimeoutMs = 10000;
static const DWORD kPipeWriteTimeoutMs = 10000;
static const int kGuiReadTimeoutMs = 30000;
static const int kGuiDiagTimeoutMs = 8000;
static const size_t kMaxCachedSnapshots = 16;
static const size_t kMaxChangeEntries = 3000;

static wchar_t g_logPath[1024] = L"";
static std::mutex g_logMutex;
static std::atomic<bool> g_dllReady{false};
static std::atomic<bool> g_guiReady{false};
static std::atomic<bool> g_pipeStarted{false};

// ------------------------------------------------ GPCore/gp8.exe RVAs (8.1.5.31)
// Guitar Pro 8.1.5.31. GPCore.dll image base in the Ghidra project 0x180000000;
// GuitarPro.exe image base 0x140000000. Resolved at runtime with
// moduleBase() + RVA (ASLR). Same RVAs as hand\score-access (verified 12-17).
static const uint32_t RVA_SCORE_ID             = 0x384110; // int Score::id() const
static const uint32_t RVA_SCORE_CURSOR         = 0x383E40; // ScoreCursor& Score::cursor()
static const uint32_t RVA_SCORE_TRACK_AT       = 0x386510; // std::shared_ptr<Track> Score::track(uint) const (hidden sret in RDX, idx in R8D)
static const uint32_t RVA_SCORE_CREATE_TRACK   = 0x1DEFF0; // void Score::createTrack(uint, shared_ptr<Track> const&, uint, bool, bool, bool, uint)
static const uint32_t RVA_TRACK_SOUNDS         = 0x33D610; // const vector<shared_ptr<Sound>>& Track::sounds() const
static const uint32_t RVA_SCORE_TRACKCOUNT     = 0x386550; // uint Score::trackCount() const
static const uint32_t RVA_SCORE_TRACKS         = 0x386560; // const vector<shared_ptr<Track>>&
static const uint32_t RVA_SCORE_TRACKSNAME     = 0x386570; // vector<string> Score::tracksName()
static const uint32_t RVA_CURSOR_PARENTSCORE_C = 0x38BCE0; // const Score& ScoreCursor::parentScore() const
static const uint32_t RVA_TRACK_STAVES         = 0x33D7A0; // const vector<shared_ptr<Staff>>&
static const uint32_t RVA_TRACK_STAFFCOUNT     = 0x33D780; // uint Track::staffCount()
static const uint32_t RVA_STAFF_BARS           = 0x32CD70; // const vector<shared_ptr<Bar>>&
static const uint32_t RVA_STAFF_BARCOUNT       = 0x32CD50; // uint Staff::barCount()
static const uint32_t RVA_BAR_VOICES           = 0x2C6330; // const array<shared_ptr<Voice>,4>&
static const uint32_t RVA_BAR_VOICECOUNT       = 0x2C6270; // uint Bar::voiceCount()
static const uint32_t RVA_VOICE_BEATS          = 0x341080; // const vector<shared_ptr<Beat>>&
static const uint32_t RVA_VOICE_BEATCOUNT      = 0x3408E0; // uint Voice::beatCount()
static const uint32_t RVA_BEAT_NOTES           = 0x2CFA30; // const vector<shared_ptr<Note>>&
static const uint32_t RVA_BEAT_NOTECOUNT       = 0x2CF7E0; // uint Beat::noteCount()
static const uint32_t RVA_NOTE_MIDI            = 0x3082D0; // int Note::midi()
static const uint32_t RVA_NOTE_STRING          = 0x30F0E0; // uint Note::string()
static const uint32_t RVA_NOTE_FRET            = 0x305D80; // int Note::fret()
static const uint32_t RVA_BEAT_FREETEXT        = 0x2CBC00; // const std::string& Beat::freeText()
static const uint32_t RVA_BEAT_HASFREETEXT     = 0x2CC870; // bool Beat::hasFreeText()
static const uint32_t RVA_BEAT_ISPLACEHOLDER   = 0x2CD330; // bool Beat::isPlaceholder()
static const uint32_t RVA_BEAT_ISREST          = 0x2CD430; // bool Beat::isRest()
static const uint32_t RVA_EXE_ACTIVE_CURSOR    = 0x3342A0; // ScoreCursor* active cursor getter

// Single-window document operations (GuitarPro.exe 8.1.5.31, HO-20261229-003).
static const uint32_t RVA_AMUTILS_SVC_KERNEL       = 0x11D10; // Kernel* am::utils::AMServiceLocator::kernel() (AMUtils.dll)
static const uint32_t RVA_EXE_RESOLVE_APP_SERVICE  = 0x00DD30; // resolveService(Kernel**, shared_ptr<AppService>* out)
static const uint32_t RVA_EXE_DOCMGR_BINDING       = 0x330510; // getDocumentsManagerBinding(AppService*)
static const uint32_t RVA_EXE_DOCMGR_CLOSE_ONE     = 0x399D20; // closeOneDocument(binding, &doc, state, applyToAll)
static const uint32_t RVA_EXE_MW_ACTIVATE_NEXT     = 0x3AD410; // MainWindow::activateNextDocumentView()
static const uint32_t RVA_EXE_MW_ACTIVATE_PREV     = 0x3AD470; // MainWindow::activatePreviousDocumentView()
static const uint32_t RVA_EXE_TABCTL_COUNT         = 0x5EB2F0; // getTabCount(tabsCtrl)
static const uint32_t RVA_EXE_TABCTL_CURRENT       = 0x5EB300; // getCurrentIndex(tabsCtrl)
static const uint32_t RVA_EXE_TABCTL_SET_INDEX_SYNC = 0x5EBCD0; // setCurrentIndexSynced(tabsCtrl, index)

// ---- M2 write path (GPCore 8.1.5.31; see ghidra-gpcore-api.md and
// hand\m2\ghidra-targets\decomp-fret.c). All calls happen on the Qt GUI thread.
static const uint32_t RVA_INDEX_CTOR           = 0x315EF0; // ScoreModelIndex(ScoreModel*,int,int,int,uint,uint)
static const uint32_t RVA_INDEX_DTOR           = 0x316000; // ~ScoreModelIndex()
static const uint32_t RVA_RANGE_CTOR           = 0x31E240; // ScoreModelRange(ScoreModelIndex const&,uint,SortingPolicy)
static const uint32_t RVA_RANGE_CTOR2          = 0x31E1B0; // ScoreModelRange(base,extent,uint modes,SortingPolicy)
static const uint32_t RVA_RANGE_DTOR           = 0x31E3A0; // ~ScoreModelRange()
static const uint32_t RVA_RHYTHM_CTOR          = 0x35F2A0; // RhythmValue::RhythmValue()
static const uint32_t RVA_RHYTHM_DTOR          = 0x35F450; // ~RhythmValue()
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE      = 0x1B97D0; // Score::setStringedNote(range,bool,int,int,Accidental,RhythmValue const&)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_FRET = 0x1B9880; // Score::setStringedNoteFret(index,uint,int,Accidental)
static const uint32_t RVA_SCORE_CREATE_BEAT    = 0x1293E0; // Score::createBeat(range,RhythmValue const&)
static const uint32_t RVA_SCORE_CREATE_BARS    = 0x1139F0; // Score::createBars(uint,uint)
static const uint32_t RVA_SCORE_COMMANDSTACK   = 0x9B060;  // CommandStack& Score::commandStack()  (== this+0x58)
static const uint32_t RVA_CMD_CLEAR            = 0x373D50; // void CommandStack::clear()
static const uint32_t RVA_SCORE_CLEAR_UNDO     = 0x383C20; // void Score::clearUndoStack()
static const uint32_t RVA_CMD_BEGIN_MACRO      = 0x373B60; // CommandStack::beginMacroCommand()
static const uint32_t RVA_CMD_END_MACRO        = 0x373EE0; // CommandStack::endMacroCommand(bool,bool)
static const uint32_t RVA_CMD_UNDO             = 0x3758A0; // CommandStack::undo()
static const uint32_t RVA_CMD_REDO             = 0x3751C0; // CommandStack::redo()
static const uint32_t RVA_CMD_UNDOCOUNT        = 0x375E00; // unsigned CommandStack::undoCount() const
static const uint32_t RVA_CMD_REDOCOUNT        = 0x3756C0; // unsigned CommandStack::redoCount() const
static const uint32_t RVA_CMD_UNDOAVAILABLE    = 0x375D20; // bool CommandStack::undoAvailable() const
static const uint32_t RVA_CMD_REDOAVAILABLE    = 0x3755F0; // bool CommandStack::redoAvailable() const
static const uint32_t RVA_SCORE_UNDO           = 0x386A90; // Score::undo()
static const uint32_t RVA_SCORE_REDO           = 0x3857A0; // Score::redo()

// ---- M2.5 read-side additions (GPCore/AMUtils 8.1.5.31; see m1-read-field-inventory.md
// and hand\m25\step0-report.md for the RVA/evidence table).
static const uint32_t RVA_BEAT_RHYTHM           = 0x2D1340; // RhythmValue const& Beat::rhythm() const
static const uint32_t RVA_RV_GETNOTEValue       = 0x35FF20; // RhythmValue::Value getNoteValue() const
static const uint32_t RVA_RV_GETAUGDOT          = 0x35FF00; // uint getAugmentationDot() const
static const uint32_t RVA_RV_GETPRIMTUPLET      = 0x35FF30; // pair<uchar,uchar> const& getPrimaryTupletRatio() const
static const uint32_t RVA_RV_HASPRIMTUPLET      = 0x35FF70; // bool hasPrimaryTuplet() const
static const uint32_t RVA_RV_GETSECONDTUPLET    = 0x35FF40; // pair<uchar,uchar> const& getSecondaryTupletRatio() const
static const uint32_t RVA_RV_HASSECONDTUPLET    = 0x35FF90; // bool hasSecondaryTuplet() const
static const uint32_t RVA_RV_GETLENGTH          = 0x35FF10; // rational const& getLength() const
static const uint32_t RVA_NOTE_ISTIEORIGIN      = 0x307CB0; // bool Note::isTieOrigin() const
static const uint32_t RVA_NOTE_ISTIEDEST        = 0x307CA0; // bool Note::isTieDestination() const
static const uint32_t RVA_SCOREMODEL_MASTERTRACK = 0x315110; // shared_ptr<MasterTrack> const& ScoreModel::masterTrack() const
static const uint32_t RVA_MASTERTRACK_MASTERBARS = 0x2F70B0; // vector<shared_ptr<MasterBar>> const& MasterTrack::masterBars() const
static const uint32_t RVA_MASTERBAR_TRIPLETFEEL  = 0x2EF310; // TripletFeel MasterBar::tripletFeel() const
static const uint32_t RVA_MASTERBAR_HASTRIPLETFEEL = 0x2EE3F0; // bool MasterBar::hasTripletFeel() const
static const uint32_t RVA_MASTERBAR_TFTOQSTRING  = 0x2EF320; // static QString MasterBar::tripletFeelToQString(TripletFeel)
static const uint32_t RVA_TRACK_TYPE            = 0x33DAC0; // InstrumentSet::Type Track::type() const
static const uint32_t RVA_INSTRUMENTSET_ISSTRINGED = 0x24C050; // static bool InstrumentSet::isStringed(Type)
static const uint32_t RVA_STAFF_TUNING           = 0x32F160; // GuitarTuning& Staff::tuning() const
static const uint32_t RVA_TUNING_STRINGCOUNT     = 0x3B5A00; // uint GuitarTuning::stringCount() const
static const uint32_t RVA_TUNING_MIDINUMBERS     = 0x3B48D0; // vector<int> const& GuitarTuning::midiNumbers() const
static const uint32_t RVA_TUNING_NAME            = 0x3B5000; // std::string const& GuitarTuning::name() const
static const uint32_t RVA_AMUTILS_NUMERATOR      = 0x52B20; // int am::utils::rational::numerator() const  (AMUtils.dll)
static const uint32_t RVA_AMUTILS_DENOMINATOR    = 0x52B10; // int am::utils::rational::denominator() const (AMUtils.dll)

// ---- M2.5 Step 1 write additions (GPCore 8.1.5.31; step1 research write-api.md)
static const uint32_t RVA_RHYTHM_CTOR4            = 0x35F260; // RhythmValue::RhythmValue(Value,int dots,int tupleNum,int tupleDen)
static const uint32_t RVA_SCORE_SET_BEAT_RHYTHM   = 0x1403F0; // Score::setBeatRhythm(range, RhythmValue const&)  (NoteValue only; keeps dots/tuplet)
static const uint32_t RVA_SCORE_SET_NOTE_AUG_DOT  = 0x19B860; // Score::setNoteAugmentationDot(range, bool checked, unsigned dots)
static const uint32_t RVA_SCORE_SET_BEAT_TUPLET   = 0x146CE0; // Score::setBeatTuplet(range, bool active, pair<uchar,uchar> const&, TupletLevel)
static const uint32_t RVA_SCORE_REMOVE_BEAT       = 0x12BDC0; // Score::removeBeat(ScoreModelIndex const&)
static const uint32_t RVA_CMD_MAXIMUM_UNDO        = 0x373FF0; // unsigned CommandStack::maximumUndo() const (read-only; never call setMaximumUndo)

// ---- M2.5 Step 2 prework additions (cursor isolation + hidden-field reads)
static const uint32_t RVA_CURSOR_GET_RHYTHM       = 0x38B4F0; // RhythmValue const& ScoreCursor::nextInsertRhythm() const
static const uint32_t RVA_CURSOR_SET_RHYTHM       = 0x38D340; // void ScoreCursor::setNextInsertRhythm(RhythmValue const&)
static const uint32_t RVA_CURSOR_GET_DYNAMIC      = 0x38B4C0; // NoteDynamic const& ScoreCursor::nextInsertDynamic() const (SIDE EFFECT: normalizes raw 0)
static const uint32_t RVA_CURSOR_SET_DYNAMIC      = 0x38D320; // void ScoreCursor::setNextInsertDynamic(NoteDynamic const&)
static const uint32_t RVA_CURSOR_GET_OTTAVIA      = 0x38B4E0; // Ottavia ScoreCursor::nextInsertOttavia() const
static const uint32_t RVA_CURSOR_SET_OTTAVIA      = 0x38D330; // void ScoreCursor::setNextInsertOttavia(Ottavia)
static const uint32_t RVA_CURSOR_GET_SOUND        = 0x38B500; // unsigned ScoreCursor::nextInsertSound() const (effective; selection-dependent, pure)
static const uint32_t RVA_CURSOR_SET_SOUND        = 0x38D350; // void ScoreCursor::setNextInsertSound(unsigned) (fallback Impl+0x68 only)
static const uint32_t RVA_RHYTHM_COPY_CTOR        = 0x35F1D0; // RhythmValue::RhythmValue(RhythmValue const&)
static const uint32_t RVA_NOTE_DYNAMIC_CTOR       = 0x3554D0; // NoteDynamic::NoteDynamic(am::music::Dynamic)
static const uint32_t RVA_NOTE_DYNAMIC_DTOR       = 0x355540; // NoteDynamic::~NoteDynamic()
static const uint32_t RVA_NOTE_DYNAMIC_VALUE      = 0x355C70; // am::music::Dynamic NoteDynamic::value() const
static const uint32_t RVA_BEAT_DYNAMIC            = 0x2C9FA0; // NoteDynamic const& Beat::dynamic() const
static const uint32_t RVA_BEAT_OTTAVIA            = 0x2CFDA0; // Ottavia Beat::ottavia() const
static const uint32_t RVA_BEAT_SOUNDINDEX         = 0x2D4520; // int Beat::soundIndex() const
static const uint32_t RVA_BEAT_LEGATO_ORIGIN      = 0x2CD2B0; // bool Beat::isLegatoOrigin() const
static const uint32_t RVA_BEAT_LEGATO_DEST        = 0x2CD2A0; // bool Beat::isLegatoDestination() const
static const uint32_t RVA_NOTE_MIDIVELOCITY       = 0x308320; // int Note::midiVelocity() const
static const uint32_t RVA_NOTE_RELVELOCITY        = 0x30B8E0; // int Note::relativeVelocity() const
static const uint32_t RVA_NOTE_ACCIDENTAL         = 0x302690; // Accidental Note::accidental() const
static const uint32_t RVA_NOTE_INSTRARTIC         = 0x3063E0; // int Note::instrumentArticulation() const
static const uint32_t RVA_NOTE_ISPALMMUTED        = 0x306D30; // bool Note::isPalmMuted() const
static const uint32_t RVA_NOTE_ISDEAD             = 0x3068D0; // bool Note::isDead() const
static const uint32_t RVA_BEAT_ISDEAD             = 0x2CD070; // bool Beat::isDead() const
static const uint32_t RVA_BEAT_ISDEADSLAPPED      = 0x2CD0C0; // bool Beat::isDeadSlapped() const

// ---- task-50 read-context additions (research/read-context/read-context-plan.md)
static const uint32_t RVA_AUTOMATIONPROXY_GETAUTOMATIONS = 0xB7DA0; // void getAutomations(Type, vector<shared_ptr<Automation>>*) const
static const uint32_t RVA_AUTOMATION_BARINDEX      = 0xA9BB0; // uint Automation::barIndex() const
static const uint32_t RVA_AUTOMATION_POSITION      = 0xAA370; // float Automation::position() const
static const uint32_t RVA_AUTOMATION_VALUE         = 0xAB7B0; // float Automation::value() const
static const uint32_t RVA_TEMPOAUTO_UNIT           = 0xC4360; // TempoUnit TempoAutomation::unit() const
static const uint32_t RVA_TEMPOAUTO_QUARTER        = 0xC42C0; // float TempoAutomation::quarterTempo() const
// ---- Batch 2-B2 (W1 second batch): Tempo automation full replace + Lyrics
static const uint32_t RVA_AUTOMATION_MAKE          = 0xA9DB0; // shared_ptr<Automation> Automation::make(Type) [sret, Type in EDX]
static const uint32_t RVA_AUTOMATION_SETBARINDEX   = 0xAA6E0; // void Automation::setBarIndex(uint)
static const uint32_t RVA_AUTOMATION_SETPOSITION   = 0xAA720; // void Automation::setPosition(float)
static const uint32_t RVA_AUTOMATION_SETVALUE      = 0xAA7F0; // void Automation::setValue(float)
static const uint32_t RVA_AUTOMATION_SETLINEAR     = 0xAA700; // void Automation::setLinear(bool)
static const uint32_t RVA_AUTOMATION_SETVISIBLE    = 0xAA800; // void Automation::setVisible(bool)
static const uint32_t RVA_AUTOMATION_SETTEXT       = 0xAA7C0; // void Automation::setText(std::string const&)
static const uint32_t RVA_AUTOMATION_TYPE          = 0xAA820; // Automation::Type Automation::type() const
static const uint32_t RVA_AUTOMATION_LINEAR        = 0xA9D90; // bool Automation::isLinear() const
static const uint32_t RVA_AUTOMATION_VISIBLE       = 0xA9DA0; // bool Automation::isVisible() const
static const uint32_t RVA_AUTOMATIONPROXY_GETALL   = 0xB7D00; // void getAutomations(all, vector<shared_ptr<Automation>>*) const
static const uint32_t RVA_AUTOMATIONPROXY_BYPASSED = 0xB8300; // bool isTypeBypassed(Type) const
static const uint32_t RVA_SCORE_MODIFY_MASTER_AUTOMATIONS = 0xFB1C0; // void modifyMasterTrackAutomations(vector const*, map<Type,bool> const*)
static const uint32_t RVA_TEMPOAUTO_SETUNIT        = 0xC4350; // void TempoAutomation::setUnit(TempoUnit)
static const uint32_t RVA_SCORE_SET_LYRICS         = 0x14D6A0; // void Score::setLyrics(range, uint line, string const&)
static const uint32_t RVA_SCORE_SET_LYRICS_BAR_OFFSET = 0x14D720; // void Score::setLyricsBarOffset(range, uint line, string const&)
static const uint32_t RVA_SCORE_SET_LYRICS_VISIBLE = 0x14DD20; // void Score::setLyricsVisible(range, bool)
static const uint32_t RVA_SCORE_UNSET_LYRICS       = 0x14DF40; // void Score::unsetLyrics(range)
static const uint32_t RVA_TRACK_LYRICS             = 0x33BB90; // Lyrics* Track::lyrics() const
// ---- Batch 2-B3 (W1 third batch): chords + diagrams
static const uint32_t RVA_BEAT_CHORD               = 0x2C9570; // QString const& Beat::chord() const (BeatImpl+0x70 item id)
static const uint32_t RVA_CHORD_CTOR               = 0xCB770;  // Chord::Chord(PitchClass const& key, PitchClass const& bass, Type)
static const uint32_t RVA_CHORD_SETNAME            = 0xD7780;  // void Chord::setName(QString const&)
static const uint32_t RVA_PITCHCLASS_CTOR          = 0x357000; // PitchClass::PitchClass(NoteName const&, NoteAccidental const&)
static const uint32_t RVA_DIAGRAM_CTOR             = 0xDED50;  // Diagram::Diagram(uint stringCount, uint fretCount)
static const uint32_t RVA_DIAGRAM_SETFREET         = 0xE4D90;  // void Diagram::setFret(uint string, uint fret, FretValueType)
static const uint32_t RVA_DIAGRAM_SETSHOWDIAGRAM   = 0xE4FD0;  // void Diagram::setShowDiagram(bool)
static const uint32_t RVA_DIAGRAM_SETSHOWFINGERING = 0xE4FE0;  // void Diagram::setShowFingering(bool)
static const uint32_t RVA_DIAGRAM_SETSHOWNAME      = 0xE4FF0;  // void Diagram::setShowName(bool)
static const uint32_t RVA_DIAGRAM_SETBARENABLED    = 0xE4CE0;  // void Diagram::setBarEnabled(uint fret, bool)
static const uint32_t RVA_FREEDIAGRAM_SETBASEFRET  = 0x23BAD0; // void FreeDiagram::setBaseFret(uint)
static const uint32_t RVA_SCORE_SET_CHORD_ACD      = 0x15A200; // setChord(range, Chord const&, Diagram const&)
static const uint32_t RVA_SCORE_SET_CHORD_NAME     = 0x15A2B0; // setChord(range, QString const&)
static const uint32_t RVA_SCORE_SET_CHORD_NAME_D   = 0x15A2C0; // setChord(range, QString const&, Diagram const&)
static const uint32_t RVA_SCORE_UNSET_CHORD        = 0x15A3D0; // unsetChord(range)
static const uint32_t RVA_SCORE_UNSET_CHORDS       = 0x15A400; // unsetChords(range)
static const uint32_t RVA_STAFF_DIAGRAM_COLLECTION = 0x32D560; // DiagramCollection* Staff::diagramCollection() const
static const uint32_t RVA_MASTERBAR_TIMESIG        = 0x2EF0D0; // TimeSignature const& MasterBar::timeSignature() const
static const uint32_t RVA_TIMESIG_NUM              = 0x12D80; // int TimeSignature::getNumerator() const
static const uint32_t RVA_TIMESIG_DEN              = 0x12D70; // int TimeSignature::getDenominator() const
static const uint32_t RVA_TIMESIG_TERNARY          = 0x3611A0; // bool TimeSignature::isTernary() const
static const uint32_t RVA_MASTERBAR_CONCERTKEY     = 0x2EC610; // KeySignature const& MasterBar::concertKeySignature() const
static const uint32_t RVA_KEYSIG_ACCIDENTAL        = 0x351A70; // int KeySignature::accidentalCount() const
static const uint32_t RVA_KEYSIG_ISMAJOR           = 0x351C50; // bool KeySignature::isMajor() const
static const uint32_t RVA_KEYSIG_TRANSPOSE         = 0x352630; // bool KeySignature::transposeAsSharps() const
static const uint32_t RVA_MASTERBAR_HASSECTION     = 0x2EE3E0; // bool MasterBar::hasSection() const
static const uint32_t RVA_MASTERBAR_SECTION        = 0x2EE9E0; // Section const& MasterBar::section() const
static const uint32_t RVA_MASTERBAR_HASANACRUSIS   = 0x2EE080; // bool MasterBar::hasAnacrusis() const
static const uint32_t RVA_MASTERBAR_HASFERMATA     = 0x2EE3A0; // bool MasterBar::hasFermata() const
static const uint32_t RVA_MASTERBAR_HASFREETIME    = 0x2EE3B0; // bool MasterBar::hasFreeTime() const
static const uint32_t RVA_SCORE_CURSOR_SELECTIONRANGE = 0x38D000; // ScoreModelRange const& ScoreCursor::selectionRange() const
static const uint32_t RVA_RANGE_BASE               = 0x31E6C0; // ScoreModelIndex const& ScoreModelRange::baseModelIndex() const
static const uint32_t RVA_RANGE_EXTENT             = 0x323660; // ScoreModelIndex const& ScoreModelRange::extentModelIndex() const
static const uint32_t RVA_RANGE_LOWER              = 0x323B80; // ScoreModelIndex const& lowerModelIndex() const
static const uint32_t RVA_RANGE_UPPER              = 0x325990; // ScoreModelIndex const& upperModelIndex() const
static const uint32_t RVA_RANGE_MODES              = 0x325270; // uint selectionModes() const
static const uint32_t RVA_RANGE_ISMULTISEL         = 0x323980; // bool isMultiSelection() const
static const uint32_t RVA_RANGE_ISMULTIVOICE       = 0x3239A0; // bool isMultiVoice() const
static const uint32_t RVA_RANGE_ISMULTITRACK       = 0x323990; // bool isMultiTrack() const (modes == 7)
static const uint32_t RVA_RANGE_ISMULTIBAR         = 0x323930; // bool isMultiBar() const
static const uint32_t RVA_RANGE_ISSINGLEBEAT       = 0x323A40; // bool isSingleBeat() const
static const uint32_t RVA_RANGE_ISPLACEHOLDER      = 0x3239B0; // bool isPlaceholder() const
static const uint32_t RVA_RANGE_HASANYBEAT         = 0x323670; // bool hasAnyBeat() const
static const uint32_t RVA_RANGE_ISFULLRANGE        = 0x323790; // bool isFullRange() const
static const uint32_t RVA_RANGE_ISSORTED           = 0x323A80; // bool isSorted() const
static const uint32_t RVA_INDEX_TRACK              = 0x31CC00; // int ScoreModelIndex::trackIndex() const
static const uint32_t RVA_INDEX_BAR                = 0x316980; // int ScoreModelIndex::barIndex() const
static const uint32_t RVA_INDEX_BEAT               = 0x316D10; // int ScoreModelIndex::beatIndex() const
static const uint32_t RVA_INDEX_VOICE              = 0x31D6B0; // int ScoreModelIndex::voiceIndex() const
static const uint32_t RVA_INDEX_STAFF              = 0x31C8A0; // int ScoreModelIndex::staffIndex() const
static const uint32_t RVA_INDEX_ISTRACKVALID       = 0x318170; // bool isTrackValid() const
static const uint32_t RVA_INDEX_ISBARVALID         = 0x317D50; // bool isBarValid() const
static const uint32_t RVA_INDEX_ISBEATVALID        = 0x317DD0; // bool isBeatValid() const
static const uint32_t RVA_INDEX_ISNOTEVALID        = 0x3180F0; // bool isNoteValid() const
static const uint32_t RVA_CURSOR_TRACK             = 0x38E7E0; // int ScoreCursor::trackIndex() const
static const uint32_t RVA_CURSOR_STAFF             = 0x38D6E0; // int ScoreCursor::staffIndex() const
static const uint32_t RVA_CURSOR_BAR               = 0x388D90; // int ScoreCursor::barIndex() const
static const uint32_t RVA_CURSOR_VOICE             = 0x390DD0; // int ScoreCursor::voiceIndex() const
static const uint32_t RVA_CURSOR_BEAT              = 0x388EB0; // int ScoreCursor::beatIndex() const
static const uint32_t RVA_CURSOR_ISTRACKVALID      = 0x38A250; // bool ScoreCursor::isTrackValid() const
static const uint32_t RVA_CURSOR_ISBARVALID        = 0x38A150; // bool ScoreCursor::isBarValid() const
static const uint32_t RVA_CURSOR_ISBEATVALID       = 0x38A190; // bool ScoreCursor::isBeatValid() const
static const uint32_t RVA_CURSOR_ISNOTEVALID       = 0x38A200; // bool ScoreCursor::isNoteValid() const

// ---- task-53 technique write/read additions (research/techniques/techniques-plan.md)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_BEND  = 0x1B09D0; // (range,bool,BendParam,bool mergeable)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_SLIDE = 0x1B6130; // (range,bool,SlideFlag,int string,int fret)
static const uint32_t RVA_SCORE_UNSET_STRINGED_NOTE_SLIDE = 0x1B6190; // (range)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_HOPO  = 0x1B2370; // (range,bool checked,bool preview)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_PALMMUTE = 0x1B4060; // (range,bool checked,bool mergeable)
static const uint32_t RVA_SCORE_SET_STRINGED_NOTE_DEAD  = 0x1B17F0; // (range,bool checked,int string,int fret)
static const uint32_t RVA_SCORE_SET_NOTE_TIED          = 0x1AD710; // (range,bool tied)
static const uint32_t RVA_SCORE_SET_BEAT_TIED          = 0x1AD6D0; // (range,bool tied)
static const uint32_t RVA_NOTE_ISBENDED                = 0x306880;
static const uint32_t RVA_NOTE_BENDTYPE                = 0x3030E0;
static const uint32_t RVA_NOTE_BEND_ORIGIN_VALUE       = 0x302D80;
static const uint32_t RVA_NOTE_BEND_MIDDLE_VALUE       = 0x302CF0;
static const uint32_t RVA_NOTE_BEND_DEST_VALUE         = 0x302BE0;
static const uint32_t RVA_NOTE_BEND_ORIGIN_OFFSET      = 0x302D70;
static const uint32_t RVA_NOTE_BEND_MIDDLE_OFFSET1     = 0x302CD0;
static const uint32_t RVA_NOTE_BEND_MIDDLE_OFFSET2     = 0x302CE0;
static const uint32_t RVA_NOTE_BEND_DEST_OFFSET        = 0x302BD0;
static const uint32_t RVA_NOTE_ISBENDVALID             = 0x306760;
static const uint32_t RVA_NOTE_SLIDEFLAGS              = 0x30E770;
static const uint32_t RVA_NOTE_HAS_SHIFTSLIDE          = 0x306200;
static const uint32_t RVA_NOTE_HAS_LEGATOSLIDE         = 0x306180;
static const uint32_t RVA_NOTE_HAS_OUT_DOWN            = 0x3061C0;
static const uint32_t RVA_NOTE_HAS_OUT_UP              = 0x3061E0;
static const uint32_t RVA_NOTE_HAS_IN_BELOW            = 0x3060C0;
static const uint32_t RVA_NOTE_HAS_IN_ABOVE            = 0x3060B0;
static const uint32_t RVA_NOTE_IS_SHIFT_DEST           = 0x307AF0;
static const uint32_t RVA_NOTE_IS_LEGATO_DEST          = 0x306AA0;
static const uint32_t RVA_NOTE_ISSLIDED                = 0x307BF0;
static const uint32_t RVA_NOTE_ISSLIDEVALID            = 0x307BD0;
static const uint32_t RVA_NOTE_ISHOPO_ORIGIN           = 0x306A80;
static const uint32_t RVA_NOTE_ISHOPO_DEST             = 0x306A70;
static const uint32_t RVA_NOTE_HAS_COMPLETE_HOPO       = 0x305F90;
static const uint32_t RVA_NOTE_HAS_INCOMPLETE_HOPO     = 0x3060D0;
static const uint32_t RVA_INDEX_SETNOTEMIDI            = 0x31C630; // void ScoreModelIndex::setNoteMidi(uint)
static const uint32_t RVA_INDEX_SETNOTESTRING          = 0x31C650; // void ScoreModelIndex::setNoteString(uint)

// ---- task-56 second-batch notation effects (research/effects-inventory/effects-inventory.md)
static const uint32_t RVA_SCORE_SET_NOTE_LETRING            = 0x1A5F70; // (range,bool,bool)
static const uint32_t RVA_SCORE_SET_NOTE_ORNAMENT           = 0x1A6A80; // (range,bool,Ornament)
static const uint32_t RVA_SCORE_SET_NOTE_VIBRATO            = 0x1B6E70; // (range,bool,Vibrato)
static const uint32_t RVA_SCORE_SET_NOTE_TAPPING_RIGHT      = 0x1B49B0; // (range,bool)
static const uint32_t RVA_SCORE_SET_NOTE_TAPPING_LEFT       = 0x1B2CF0; // (range,bool)
static const uint32_t RVA_SCORE_SET_BEAT_PICKSTROKE         = 0x13F620; // (range,bool,Direction)
static const uint32_t RVA_SCORE_SET_BEAT_GOLPE              = 0x139670; // (range,bool,Golpe)
static const uint32_t RVA_SCORE_SET_BEAT_FADDING            = 0x136910; // (range,bool,Fadding)
static const uint32_t RVA_SCORE_SET_WAH                    = 0x156470; // (range,bool,WahWah)
static const uint32_t RVA_SCORE_SET_BEAT_SLASHED            = 0x140E20; // (range,bool)
static const uint32_t RVA_SCORE_SET_BEAT_TIMER              = 0x145000; // (range,bool)
static const uint32_t RVA_SCORE_SET_BEAT_BASSATTACK         = 0x1525A0; // (range,bool,BassAttack)
static const uint32_t RVA_SCORE_SET_BEAT_VIBRATO            = 0x153A00; // (range,bool,Vibrato)
static const uint32_t RVA_SCORE_SET_BEAT_LEGATO             = 0x13B720; // (range,bool)
static const uint32_t RVA_SCORE_SET_BEAT_ARPEGGIO           = 0x12F1B0; // (range,bool,Direction,int,float)
static const uint32_t RVA_SCORE_SET_BRUSH                   = 0x148970; // (range,bool,Direction,int,float)
static const uint32_t RVA_SCORE_SET_BEAT_RASGUEADO          = 0x152F60; // (range,Rasgueado)
// readback
static const uint32_t RVA_NOTE_HASLETRING                   = 0x306190;
static const uint32_t RVA_NOTE_ISTAPPED                     = 0x307C90;
static const uint32_t RVA_NOTE_ISLEFTHANDTAPPED             = 0x306A90;
static const uint32_t RVA_NOTE_ORNAMENT                     = 0x30AD40;
static const uint32_t RVA_NOTE_HASORNAMENT                  = 0x3061A0;
static const uint32_t RVA_NOTE_ISORNAMENTVALID              = 0x306CD0;
static const uint32_t RVA_NOTE_VIBRATO                      = 0x3111D0;
static const uint32_t RVA_NOTE_HASVIBRATO                   = 0x306230;
static const uint32_t RVA_NOTE_ISVIBRATOVALID               = 0x307D10;
static const uint32_t RVA_NOTE_HASOUTDOWN_PICKSCRAPE        = 0x3061B0;
static const uint32_t RVA_NOTE_HASOUTUP_PICKSCRAPE          = 0x3061D0;
static const uint32_t RVA_BEAT_PICKSTROKE                   = 0x2CFEE0;
static const uint32_t RVA_BEAT_ISPICKSTROKED                = 0x2CD320;
static const uint32_t RVA_BEAT_GOLPE                        = 0x2CC400;
static const uint32_t RVA_BEAT_HASGOLPE                     = 0x2CC880;
static const uint32_t RVA_BEAT_FADDING                      = 0x2CA0A0;
static const uint32_t RVA_BEAT_HASFADDING                   = 0x2CC860;
static const uint32_t RVA_BEAT_WAH                          = 0x2D56D0;
static const uint32_t RVA_BEAT_HASWAH                       = 0x2CCC00;
static const uint32_t RVA_BEAT_ISSLASHED                    = 0x2CD460;
static const uint32_t RVA_BEAT_HASTIMER                    = 0x2CCBA0;
static const uint32_t RVA_BEAT_TIMER                        = 0x2D4CE0;
static const uint32_t RVA_BEAT_ISSLAPPED                    = 0x2CD450;
static const uint32_t RVA_BEAT_ISPOPPED                     = 0x2CD340;
static const uint32_t RVA_BEAT_WIDEVIBRATO                  = 0x2D56C0;
static const uint32_t RVA_BEAT_HASWIDEVIBRATO               = 0x2CCBF0;
static const uint32_t RVA_BEAT_HASCOMPLETELEGATO            = 0x2CC760;
static const uint32_t RVA_BEAT_ARPEGGIO                     = 0x2C9040;
static const uint32_t RVA_BEAT_HASARPEGGIO                  = 0x2CC730;
static const uint32_t RVA_BEAT_BRUSH                        = 0x2C9090;
static const uint32_t RVA_BEAT_ISBRUSHED                    = 0x2CD060;
static const uint32_t RVA_BEAT_RASGUEADO                    = 0x2D0C00;
static const uint32_t RVA_BEAT_HASRASGUEADO                 = 0x2CCA40;
// ---- Track B (12 planned -> implemented): harmonic, tremolo, trill, whammy, dead_slapped, 7 patterns
static const uint32_t RVA_SCORE_SET_NOTE_NAT_HARMONIC       = 0x1B3640; // (range,bool,Harmonic::Fret)
static const uint32_t RVA_SCORE_SET_NOTE_ART_HARMONIC       = 0x1AF7F0; // (range,bool,Harmonic::Type,Harmonic::Fret)
static const uint32_t RVA_SCORE_UNSET_NOTE_HARMONIC         = 0x1AF850; // (range)
static const uint32_t RVA_NOTE_ISHARMONIC                   = 0x306A00;
static const uint32_t RVA_NOTE_HARMONIC_TYPE                = 0x305F60;
static const uint32_t RVA_NOTE_HARMONIC_FRET                = 0x305EE0;
static const uint32_t RVA_HARMONIC_FRET_FROM_FLOAT          = 0x347490; // static Harmonic::Fret fretFromFloat(float)
static const uint32_t RVA_HARMONIC_FRET_TO_FLOAT            = 0x347510; // static float fretToFloat(Harmonic::Fret)
static const uint32_t RVA_HARMONIC_VALID_FRET_FLOAT         = 0x348030; // static bool validFretFromFloat(float)
static const uint32_t RVA_SCORE_SET_BEAT_TREMOLO            = 0x145C40; // (range,bool,rational const&)
static const uint32_t RVA_BEAT_HASTREMOLO                   = 0x2CCBB0;
static const uint32_t RVA_BEAT_TREMOLO                      = 0x2D4DB0;
static const uint32_t RVA_AMUTILS_RATIONAL_CTOR_II          = 0x51C90;  // AMUtils.dll rational(int,int)
static const uint32_t RVA_SCORE_SET_NOTE_TRILL              = 0x1AEA70; // (range,bool,uint,uint)
static const uint32_t RVA_NOTE_ISTRILLED                    = 0x307D00;
static const uint32_t RVA_NOTE_ISTRILLVALID                 = 0x307CC0;
static const uint32_t RVA_NOTE_TRILLFRET                    = 0x30FC50;
static const uint32_t RVA_NOTE_TRILLMIDI                    = 0x30FD40;
static const uint32_t RVA_SCORE_SET_BEAT_WHAMMY             = 0x154CF0; // (range,bool,WhammyBarParam)
static const uint32_t RVA_BEAT_HASWHAMMY                    = 0x2CCC10;
static const uint32_t RVA_BEAT_WHAMMY_TYPE                  = 0x2D6430;
static const uint32_t RVA_BEAT_WHAMMY_EXTEND                = 0x2D6140;
static const uint32_t RVA_BEAT_WHAMMY_ORIGIN_VAL            = 0x2D6200;
static const uint32_t RVA_BEAT_WHAMMY_MID_VAL               = 0x2D6170;
static const uint32_t RVA_BEAT_WHAMMY_DEST_VAL              = 0x2D5C60;
static const uint32_t RVA_BEAT_WHAMMY_ORIGIN_OFF            = 0x2D61F0;
static const uint32_t RVA_BEAT_WHAMMY_MID_OFF1              = 0x2D6150;
static const uint32_t RVA_BEAT_WHAMMY_MID_OFF2              = 0x2D6160;
static const uint32_t RVA_BEAT_WHAMMY_DEST_OFF              = 0x2D5C50;
static const uint32_t RVA_SCORE_SET_BEAT_DEADSLAPPED        = 0x134EE0; // (range,bool) - CLEARS NOTES!
static const uint32_t RVA_SCORE_SET_PICKSTROKE_PATTERN      = 0x13F6C0; // (range,vector<Direction> const&,bool)
static const uint32_t RVA_SCORE_SET_PICKSTROKE_DEF_PATTERN  = 0x13F670; // (range,PickStrokePattern,bool)
static const uint32_t RVA_SCORE_SET_ARPEGGIO_PATTERN        = 0x12F0F0; // (range,vector<Direction> const&,bool)
static const uint32_t RVA_SCORE_SET_BRUSH_PATTERN           = 0x1489E0; // (range,vector<Direction> const&,bool)
static const uint32_t RVA_SCORE_SET_GOLPE_PATTERN           = 0x1396C0; // (range,vector<Golpe> const&,bool)
static const uint32_t RVA_SCORE_SET_WAH_PATTERN             = 0x1564C0; // (range,vector<WahWah> const&,bool)
static const uint32_t RVA_SCORE_SET_BASSATTACK_PATTERN      = 0x1524E0; // (range,vector<BassAttack> const&,bool)
// ---- task-63 A2/A4 grace readback
static const uint32_t RVA_BEAT_GRACETYPE                    = 0x2CC710; // GraceType Beat::graceType() const (0=None,1=OnBeat,2=BeforeBeat)
static const uint32_t RVA_BEAT_ISGRACED                     = 0x2CD1E0; // bool Beat::isGraced() const
static const uint32_t RVA_BEAT_GRACEBEATCOUNT               = 0x2CC410; // uint Beat::graceBeatCount() const
static const uint32_t RVA_SCORE_SET_ANACRUSIS               = 0x190670; // void Score::setAnacrusis(bool)
static const uint32_t RVA_SCORE_SET_MASTERBAR_SECTION        = 0x1898E0; // setMasterBarSection(index,checked,Section const&,merge)
static const uint32_t RVA_NOTE_BUILDMODELINDEX               = 0x3034C0; // Note::buildModelIndex(ScoreModelIndex&) const
static const uint32_t RVA_SCORE_SET_BEAT_GRACENOTES         = 0x13A260; // setBeatGraceNotes(range,bool,GraceType)
static const uint32_t RVA_SCORE_SET_BEAT_FREETEXT           = 0x137DF0; // setBeatFreeText(range,std::string const&,bool)
static const uint32_t RVA_SCORE_UNSET_FREETEXT              = 0x137E70; // unsetFreeText(range)

// ---- Batch 2-B1 (W1 first batch): repeat / alternate endings / directions / accent / triplet feel
static const uint32_t RVA_SCORE_SET_BAR_REPEAT_START        = 0x178F20; // setBarRepeatStart(range,bool)
static const uint32_t RVA_SCORE_SET_BAR_REPEAT_END          = 0x178420; // setBarRepeatEnd(range,bool,int)
static const uint32_t RVA_SCORE_SET_BAR_ALT_ENDINGS         = 0x1726D0; // setBarAlternateEndings(range,bool,int,bool)
static const uint32_t RVA_SCORE_SET_BAR_DIRECTION           = 0x1761A0; // setBarDirection(range,bool,DirectionMark)
static const uint32_t RVA_SCORE_SET_BAR_DIRECTIONS          = 0x1761F0; // setBarDirections(range,bool,std::set<DirectionMark> const&)
static const uint32_t RVA_SCORE_UNSET_BAR_DIRECTIONS        = 0x176820; // unsetBarDirections(range)
static const uint32_t RVA_SCORE_SET_NOTE_ACCENT_FLAG        = 0x198DA0; // setNoteAccentFlag(range,bool,AccentFlag)
static const uint32_t RVA_SCORE_SET_NOTE_ANTI_ACCENT        = 0x19AC20; // setNoteAntiAccent(range,bool,AntiAccent)
static const uint32_t RVA_SCORE_SET_MASTERBAR_TRIPLETFEEL   = 0x18E800; // setMasterBarTripletFeel(range,bool,TripletFeel)
static const uint32_t RVA_MASTERBAR_HASREPEATSTART          = 0x2EE3D0; // bool MasterBar::hasRepeatStart() const
static const uint32_t RVA_MASTERBAR_HASREPEATEND            = 0x2EE3C0; // bool MasterBar::hasRepeatEnd() const
static const uint32_t RVA_MASTERBAR_REPEATCOUNT             = 0x2EE980; // uint MasterBar::repeatCount() const
static const uint32_t RVA_MASTERBAR_ALTENDINGMASK           = 0x2EC3F0; // int MasterBar::alternateEndingMask() const
static const uint32_t RVA_MASTERBAR_HASALTENDINGS           = 0x2EE070; // bool MasterBar::hasAlternateEndings() const
static const uint32_t RVA_MASTERTRACK_DIRECTIONSATBAR       = 0x2F4F80; // std::set<DirectionMark> MasterTrack::directionsAtBarIndex(int) const
static const uint32_t RVA_NOTE_ACCENTFLAGS                  = 0x302680; // uint Note::accentFlags() const
static const uint32_t RVA_NOTE_ANTIACCENT                   = 0x302B90; // AntiAccent Note::antiAccent() const

// ---- task-59 structure write wrappers
static const uint32_t RVA_SCORE_REMOVE_BAR_RANGE            = 0x11AE60; // removeBarRange(first,last)
static const uint32_t RVA_SCORE_SET_TEMPO                   = 0x192810; // setTempo(std::string const&,TempoUnit,float)
static const uint32_t RVA_SCORE_SET_MASTER_TIME_SIG         = 0x18C470; // setMasterBarTimeSignature(range,bool,TimeSignature const&)
static const uint32_t RVA_SCORE_SET_MASTER_KEY_SIG          = 0x186100; // setMasterBarKeySignature(range,bool,KeySignature const&,bool)
static const uint32_t RVA_KEYSIG_CTOR3                      = 0x350E20; // KeySignature(int,bool,bool)
static const uint32_t RVA_KEYSIG_DTOR                       = 0x350FE0;
static const uint32_t RVA_MASTERTRACK_TEMPO_LABEL           = 0x2F80A0; // std::string const& MasterTrack::tempoLabel() const
static const uint32_t RVA_CURSOR_SELECTNOTE            = 0x38CF20; // void ScoreCursor::selectNote(shared_ptr<Note const> const&, int)
static const uint32_t RVA_CURSOR_SELECT                = 0x38BDA0; // void ScoreCursor::select(ScoreModelIndex const&, ScoreModelIndex const&)
static const uint32_t RVA_CURSOR_NOTE                  = 0x38B5B0; // Note* ScoreCursor::note() const (null for multi-selection)

// ---- M2.5 Step 2 additions (drums + pitched new notes; research/step2-plan/step2-write-plan.md)
static const uint32_t RVA_SCORE_CREATE_NONPITCHED = 0x195000; // Score::createNonPitchedNote(range, RhythmValue const&, InstrumentArticulation const&)
static const uint32_t RVA_SCORE_CLEAR_BEAT        = 0x128A70; // void Score::clearBeat(ScoreModelIndex const&)
static const uint32_t RVA_SCORE_REMOVE_NONPITCHED = 0x1982B0; // void Score::removeNonPitchedNoteFromMidiAndString(ScoreModelIndex const&, uint midi, uint string)
static const uint32_t RVA_SCORE_SET_BEAT_DYNAMIC = 0x135F00; // Score::setBeatDynamic(range, Dynamic, bool previewing) - undoable
static const uint32_t RVA_BEAT_DRAWING_OFFSET     = 0x2C9E00; // rational const& Beat::drawingOffset() const (returns pointer)
static const uint32_t RVA_BEAT_DRAWING_LENGTH     = 0x2C9BE0; // rational Beat::drawingLength() const (member sret: Beat* RCX, rational* RDX)
static const uint32_t RVA_COMPUTE_LEFT_FINGERING  = 0x2DDCD0; // pair<unsigned,int> computeLeftFingering(Voice,rational,rational,uint) (sret first arg)
static const uint32_t RVA_TRACK_INSTRUMENTSET     = 0x33B7A0; // InstrumentSet const& Track::instrumentSet() const
static const uint32_t RVA_INSTRUMENTSET_ARTICULATIONS = 0x24B390; // vector<InstrumentArticulation> const&
static const uint32_t RVA_INSTRUMENTSET_INDEX_OF_ART  = 0x24B660; // int indexOfArticulation(InstrumentArticulation const&) const
static const uint32_t RVA_INSTRUMENTSET_INDEX_OF_ART_MIDI = 0x24B6D0; // int indexOfArticulationWithMidi(uint) const
static const uint32_t RVA_INSTRUMENTSET_ISPERCUSSIONKIT = 0x24BFE0; // static bool isPercussionKit(Type)
static const uint32_t RVA_INSTRUMENTSET_ISPITCHED = 0x24C010; // static bool isPitched(Type)
static const uint32_t RVA_INSTRUMENTSET_ISVOCAL  = 0x24C0E0; // static bool isVocal(Type)
static const uint32_t RVA_ART_ELEMENT             = 0x244180; // InstrumentSetElement const& element() const (returns pointer)
static const uint32_t RVA_ART_INPUT_MIDIS         = 0x244210; // vector<unsigned> const& inputMidiNumbers() const (returns vector ptr)
static const uint32_t RVA_ELEMENT_INDEX           = 0x254050; // uint InstrumentSetElement::index() const
static const uint32_t RVA_AMUTILS_RATIONAL_COPY_CTOR = 0x51C40; // AMUtils.dll am::utils::rational::rational(rational const&)
static const uint32_t RVA_AMUTILS_RATIONAL_DTOR   = 0x51D40; // AMUtils.dll am::utils::rational::~rational()
// ScoreCursor raw layout (research/f11/f11-research.md):
//   Score+0x50 = 8-byte handle -> Impl (0x98)
//   Impl+0x28 RhythmValue (0x38), Impl+0x60 dynamic (4B, default 9), Impl+0x64 ottavia (4B, default 0),
//   Impl+0x68 sound fallback (4B, default 0), Impl+0x70 bank pointer (not used by createBeat)
static const uint32_t CURSOR_IMPL_RHYTHM_OFF = 0x28;
static const uint32_t CURSOR_IMPL_DYNAMIC_OFF = 0x60;
static const uint32_t CURSOR_IMPL_OTTAVIA_OFF = 0x64;
static const uint32_t CURSOR_IMPL_SOUND_OFF = 0x68;

// ---- Live Score stylesheet (HO-20261229-003, section 3 and Addendum A)
// GPCore.dll: setters take optional<Enum> const&, getters return effective native enums.
static const uint32_t RVA_SCORE_NEW_STYLESHEET               = 0x3848E0; // shared_ptr<Stylesheet> const& Score::newStylesheet() const
static const uint32_t RVA_SCORE_UPDATE_TRANSPOSITION_PITCHES = 0x386B00;
static const uint32_t RVA_STYLE_SET_HEADER_DIAG_VIS          = 0x4E6200;
static const uint32_t RVA_STYLE_GET_HEADER_DIAG_VIS          = 0x4E3550;
static const uint32_t RVA_STYLE_SET_SCORE_DIAG_VIS           = 0x4E64F0;
static const uint32_t RVA_STYLE_GET_SCORE_DIAG_VIS           = 0x4E3BB0;
static const uint32_t RVA_STYLE_SET_HEADER_CHORD_NAME        = 0x4E6140;
static const uint32_t RVA_STYLE_GET_HEADER_CHORD_NAME        = 0x4E3410;
static const uint32_t RVA_STYLE_SET_SCORE_CHORD_NAME         = 0x4E6430;
static const uint32_t RVA_STYLE_GET_SCORE_CHORD_NAME         = 0x4E3A70;
static const uint32_t RVA_STYLE_SET_HIDE_EMPTY_STAVES        = 0x4E7450;
static const uint32_t RVA_STYLE_GET_HIDE_EMPTY_STAVES        = 0x4E9470;
// GuitarPro.exe
static const uint32_t RVA_EXE_EMIT_STYLESHEET_CHANGED        = 0x4EA7B0; // (Score*, sender, event slot)
static const uint32_t RVA_EXE_IDOC_SAVE                      = 0x3D3580; // bool IDocument::save(SavePermissionOption)
static const uint32_t RVA_EXE_IDOC_SET_DIRTY                 = 0x3D4270; // (IDocument*, bool)

// ---- Batch 1 Step 1: A-class UI switches / views / playbackState / zoom / transport
// RVAs verified against GPCore.dll / GPRSE.dll / GuitarPro.exe 8.1.5.31 exports & gap-b-notes.md.
static const uint32_t RVA_SCORE_VIEWS                = 0x386B50; // ScoreViewCollection& Score::views()
static const uint32_t RVA_SCORE_SET_TRACK_PLAYBACK   = 0x386410; // void Score::setTrackPlaybackState(TrackBase&, PlaybackState)
static const uint32_t RVA_SCORE_PREFERENCES          = 0x9F490;  // GPDocumentPreferences& Score::preferences()
static const uint32_t RVA_TRACKBASE_PLAYBACKSTATE    = 0x33E820; // PlaybackState TrackBase::playbackState() const
static const uint32_t RVA_SVC_VIEWCOUNT              = 0x3E0870; // uint ScoreViewCollection::viewCount() const
static const uint32_t RVA_SVC_VIEW                   = 0x3E0850; // ScoreView* ScoreViewCollection::view(uint)
static const uint32_t RVA_SVC_ACTIVEVIEW             = 0x3DE580; // ScoreView* ScoreViewCollection::activeView()
static const uint32_t RVA_SVC_ZOOM                   = 0x3E0890; // double ScoreViewCollection::zoom() const
static const uint32_t RVA_SVC_ZOOMPOLICY             = 0x3E08A0; // ZoomPolicy ScoreViewCollection::zoomPolicy() const
static const uint32_t RVA_SVC_LAYOUT                 = 0x3DEAE0; // Layout ScoreViewCollection::layout() const
static const uint32_t RVA_SVC_SETZOOM                = 0x3E0450; // void ScoreViewCollection::setZoom(double)
static const uint32_t RVA_SVC_SETZOOMPOLICY          = 0x3E04C0; // void ScoreViewCollection::setZoomPolicy(ZoomPolicy)
static const uint32_t RVA_ZOOMPOLICY_TO_STRING       = 0x3E09F0; // std::string zoomPolicyToString(ZoomPolicy)
static const uint32_t RVA_ZOOMPOLICY_FROM_STRING     = 0x3E08B0; // ZoomPolicy zoomPolicyFromString(std::string const&)
static const uint32_t RVA_SCOREVIEW_ID               = 0x3D5070; // int ScoreView::id() const
static const uint32_t RVA_SCOREVIEW_ISMULTITRACK     = 0x3D5510; // bool ScoreView::isMultiTrack() const
static const uint32_t RVA_SCOREVIEW_NAME             = 0x3D57F0; // std::string const& ScoreView::name() const
static const uint32_t RVA_SCOREVIEW_TVG_COUNT        = 0x3D6280; // uint ScoreView::trackViewGroupCount() const
static const uint32_t RVA_SCOREVIEW_TVG              = 0x3D61B0; // TrackViewGroup& ScoreView::trackViewGroup(uint)
static const uint32_t RVA_SCOREVIEW_VISIBLE_TVG_CNT  = 0x3D6580; // uint ScoreView::visibleTrackViewGroupCount() const
static const uint32_t RVA_TVG_ISVISIBLE              = 0x3E1790; // bool TrackViewGroup::isVisible() const
static const uint32_t RVA_TVG_SETVISIBLE             = 0x3E1890; // void TrackViewGroup::setVisible(bool)
static const uint32_t RVA_TVG_TRACKINDEX             = 0x3E19F0; // uint TrackViewGroup::trackIndex() const
static const uint32_t RVA_EXE_CONDUCTOR_CONTROLLER   = 0x334150; // ConductorController* active conductor controller getter (exe)
// GPRSE.dll RVAs (image base 0x180000000)
static const uint32_t RVA_RSE_CC_ISPLAYING           = 0x27780;
static const uint32_t RVA_RSE_CC_ISLOOP              = 0x27770;
static const uint32_t RVA_RSE_CC_ISCOUNTINGDOWN      = 0x27760;
static const uint32_t RVA_RSE_CC_ISCOUNTDOWNLOOP     = 0x27750;
static const uint32_t RVA_RSE_CC_METRONOME           = 0x27790;
static const uint32_t RVA_RSE_CC_METRONOMEVOLUME     = 0x277A0;
static const uint32_t RVA_RSE_CC_PLAYHEAD            = 0x277E0;
static const uint32_t RVA_RSE_CC_PLAY                = 0x277B0;
static const uint32_t RVA_RSE_CC_STOP                = 0x27A90;
static const uint32_t RVA_RSE_CC_SEEK_INT            = 0x27800;
static const uint32_t RVA_RSE_CC_SEEK_BAR_INT        = 0x27840;
static const uint32_t RVA_RSE_CC_SETLOOP             = 0x278A0;
static const uint32_t RVA_RSE_CC_SETMETRONOME        = 0x278B0;
static const uint32_t RVA_RSE_CC_SETMETRONOMEVOL     = 0x278C0;
static const uint32_t RVA_RSE_CC_SETCOUNTDOWN        = 0x27880;
static const uint32_t RVA_RSE_CC_SETCOUNTDOWNBARS    = 0x27870;
static const uint32_t RVA_RSE_CC_SETCOUNTDOWNLOOP    = 0x27890;
static const uint32_t RVA_RSE_PLAYHEAD_DTOR          = 0x1D60;
static const uint32_t RVA_RSE_MET_ISENABLED          = 0xA1AF0;
static const uint32_t RVA_RSE_MET_ISCOUNTDOWN        = 0xA1AC0;
static const uint32_t RVA_RSE_MET_COUNTDOWNBARS      = 0xA19A0;
// ---- Track C: RSE Soundbanks / Track Sound switching + Headless WAV AudioExportManager
static const uint32_t RVA_SCORE_SHARED_FROM_THIS     = 0xA0740;  // shared_ptr<Score> Score::shared_from_this()
static const uint32_t RVA_CORE_INSTANCE              = 0x3EECF0; // static Core& Core::instance()
static const uint32_t RVA_CORE_FIND_SOUNDBANK_PATCH  = 0x3EC670; // shared_ptr<SoundbankPatch> findSoundbankPatch(string const&) const
static const uint32_t RVA_CORE_SOUNDBANK_PATCHES     = 0x3F0140; // unordered_map<string,shared_ptr<SoundbankPatch>> const& soundbankPatches() const
static const uint32_t RVA_SBPATCH_ID                 = 0x3A55B0; // string const& SoundbankPatch::id() const
static const uint32_t RVA_SBPATCH_NAME               = 0x3A5610; // string const& SoundbankPatch::name() const
static const uint32_t RVA_SBPATCH_INSTALLED          = 0x3A55C0; // bool SoundbankPatch::installed() const
static const uint32_t RVA_SBPATCH_INSTRSETNAME       = 0x3A55E0; // string const& SoundbankPatch::instrumentSetName() const
static const uint32_t RVA_SBPATCH_ISPITCHED          = 0x3A55F0; // bool SoundbankPatch::isPitched() const
static const uint32_t RVA_SOUND_COPY_CTOR            = 0x3A1D00; // Sound::Sound(Sound const&)
static const uint32_t RVA_SOUND_DTOR                 = 0x3A1F70; // Sound::~Sound()
static const uint32_t RVA_SOUND_MUTABLE_RSE          = 0x3A2970; // RSESound& Sound::mutableRseSound()
static const uint32_t RVA_SOUND_RSE                  = 0x3A2BD0; // RSESound const& Sound::rseSound() const
static const uint32_t RVA_SOUND_NAME                 = 0x3A2980; // string const& Sound::name() const
static const uint32_t RVA_SOUND_LABEL                = 0x3A2940; // string const& Sound::label() const
static const uint32_t RVA_MASTERTRACK_MASTERING      = 0x2F70C0; // Mastering& MasterTrack::mastering()
static const uint32_t RVA_RSESOUND_EFFECTCHAIN       = 0x3A15C0; // EffectChain const& RSESound::effectChain() const
static const uint32_t RVA_MASTERING_EFFECT           = 0x39FA70; // Effect* Mastering::effect(Stage) const
static const uint32_t RVA_EFFECTCHAIN_EFFECT         = 0x4FD290; // Effect* EffectChain::effect(uint) const
static const uint32_t RVA_EFFECT_ISBYPASS            = 0x39C9D0; // bool Effect::isBypass() const
static const uint32_t RVA_EFFECT_ID                  = 0x39C9C0; // string const& Effect::id() const
static const uint32_t RVA_EFFECTCHAIN_COUNT          = 0x4FD2C0; // uint EffectChain::effectCount() const
static const uint32_t RVA_EFFECT_PARAMCOUNT          = 0x39CA40; // uint Effect::parameterCount() const
static const uint32_t RVA_EFFECT_PARAMS              = 0x39CA60; // vector<float> const& Effect::parameters() const
static const uint32_t RVA_SOUND_SET_NAME             = 0x3A2C20; // void Sound::setName(string const&)
static const uint32_t RVA_SOUND_SET_LABEL            = 0x3A2BF0; // void Sound::setLabel(string const&)
static const uint32_t RVA_RSESOUND_SET_PATCH         = 0x3A1890; // void RSESound::setSoundbankPatch(shared_ptr<SoundbankPatch const> const&)
static const uint32_t RVA_RSESOUND_PATCH             = 0x3A19A0; // shared_ptr<SoundbankPatch const> const& RSESound::soundbankPatch() const
static const uint32_t RVA_SCORE_SET_TRACK_SOUND      = 0x213610; // void Score::setTrackSound(Track&, uint, Sound const&, bool)
// GPRSE.dll AudioExportManager RVAs
static const uint32_t RVA_RSE_AEM_CTOR               = 0xD8D90;
static const uint32_t RVA_RSE_AEM_DTOR               = 0xD8F00;
static const uint32_t RVA_RSE_AEM_FRAMES_PROVIDED    = 0xD9A60;
static const uint32_t RVA_RSE_AEM_PREPARE            = 0xD9E20;
static const uint32_t RVA_RSE_AEM_PROCESS_FRAME      = 0xD9FF0;
static const uint32_t RVA_RSE_AEM_SET_COUNTDOWN      = 0xDA2F0;
static const uint32_t RVA_RSE_AEM_SET_METRONOME      = 0xDA300;
static const uint32_t RVA_RSE_AEM_SET_SELECTION      = 0xDA310;
static const uint32_t RVA_RSE_AEM_SET_SEPARATE       = 0xDA340;
static const uint32_t RVA_RSE_AEM_SOUNDING_LEN       = 0xDA350;

#ifdef GP8M25_TEST_ONLY
// Direct model setters, used ONLY by the separate test build to simulate an
// unsaved user edit for get_changes verification (not in the shipped DLL).
static const uint32_t RVA_NOTE_SETFret         = 0x30C210; // void Note::setFret(int)
static const uint32_t RVA_NOTE_SETMIDI         = 0x30C850; // void Note::setMidi(int)
static const uint32_t RVA_NOTE_SETSTRING       = 0x30D1D0; // void Note::setString(unsigned)
// M3a hidden-field mutation hook (test-only; get_changes/rev3 evidence)
static const uint32_t RVA_BEAT_SETDYNAMIC       = 0x2D1DC0; // void Beat::setDynamicValue(am::music::Dynamic)
static const uint32_t RVA_NOTE_SETMIDIVELOCITY  = 0x30C990; // void Note::setMidiVelocity(int)
static const uint32_t RVA_NOTE_SETRELVELOCITY   = 0x30CE20; // void Note::setRelativeVelocity(int)
#endif
#endif // GP8_RVA_8_1_5_31_H
