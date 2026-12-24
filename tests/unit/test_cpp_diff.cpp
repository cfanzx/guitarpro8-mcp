// test_cpp_diff.cpp - offline unit test for get_changes diff coverage (no GP8, no pipe).
//
// Includes the single translation unit src/Gp8HandM25.cpp directly so the test exercises
// the real Snapshot structs, computeRevision(), diffSnapshots() and
// changesJsonForSnapshots(). Only synthetic Snapshot values are used (makeSnapshot /
// buildSnapshot are never called). Build with MSVC as a console exe, run, then delete
// the exe/obj. Do NOT load it into GuitarPro.
//
// __FILE__ = tests/unit/test_cpp_diff.cpp -> ../../src/Gp8HandM25.cpp
#include "../../src/Gp8HandM25.cpp"

#include <cstdio>
#include <iostream>

static int g_failures = 0;
static int g_passes = 0;

static void check(bool cond, const std::string &name)
{
    if (cond) {
        ++g_passes;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_failures;
        std::cout << "FAIL " << name << "\n";
    }
}

static bool contains(const std::string &s, const std::string &needle)
{
    return s.find(needle) != std::string::npos;
}

static Snapshot makeFixture()
{
    Snapshot s;
    s.ok = true;
    s.documentId = "mock";
    s.title = "Mock";
    s.path = "mock.gp";
    s.globalBarCount = 1;

    BarMeta bm;
    bm.bar = 1;
    bm.ok = true;
    bm.hasTripletFeel = true;
    bm.tripletFeelRaw = 0;
    bm.tripletFeel = "None";
    bm.repeatOk = true;
    bm.altEndingsOk = true;
    bm.directionsOk = true;
    s.barMeta.push_back(bm);

    TrackMeta tm;
    tm.index = 0;
    tm.name = "Guitar";
    tm.staffCount = 1;
    tm.staffBarCounts.push_back(1);
    tm.lyrics.ok = true;
    tm.lyrics.dispatched = false;
    for (int i = 0; i < 5; ++i) {
        tm.lyrics.text[i] = "";
        tm.lyrics.offset[i] = 0;
    }
    s.tracks.push_back(tm);

    BeatSample b;
    b.track = 0;
    b.staff = 1;
    b.bar = 1;
    b.voice = 1;
    b.beat = 0;
    b.placeholder = false;
    b.rest = false;
    b.notesOk = true;
    b.rhythmOk = true;
    b.rhythmName = "quarter";
    b.durationNum = 1;
    b.durationDen = 4;
    NoteSample n;
    n.midi = 64;
    n.stringNo = 1;
    n.fret = 3;
    n.accentFlagsOk = true;
    n.accentFlags = 0;
    n.antiAccentOk = true;
    n.antiAccent = 0;
    b.notes.push_back(n);
    b.noteCount = 1;
    s.beats.push_back(b);
    return s;
}

static std::string revOf(const Snapshot &s)
{
    return computeRevision(s);
}

struct CaseResult {
    std::string beforeRev;
    std::string afterRev;
    std::string json;
    int diffTotal = 0;
};

static CaseResult runCase(const Snapshot &before, const Snapshot &after)
{
    CaseResult r;
    r.beforeRev = revOf(before);
    r.afterRev = revOf(after);
    ChangeSink sink;
    diffSnapshots(before, after, sink);
    r.diffTotal = (int)sink.total;
    r.json = changesJsonForSnapshots(before, after, r.beforeRev);
    return r;
}

int main()
{
    const Snapshot base = makeFixture();
    const std::string baseRev = revOf(base);

    // 1) no-op
    {
        CaseResult r = runCase(base, base);
        check(r.beforeRev == r.afterRev, "noop: revision unchanged");
        check(r.diffTotal == 0, "noop: zero diff entries");
    }

    auto singleBar = [&](const std::string &name, const char *field, Snapshot after) {
        CaseResult r = runCase(base, after);
        check(r.beforeRev != r.afterRev, name + ": revision changed");
        check(r.diffTotal == 1, name + ": exactly one diff entry");
        check(contains(r.json, "\"ok\":true"), name + ": get_changes ok");
        check(!contains(r.json, "revision_diff_inconsistent"), name + ": no revision_diff_inconsistent");
        check(contains(r.json, std::string("\"type\":\"bar_field_changed\",\"field\":\"") + field + "\""),
              name + ": bar_field_changed " + field);
        return r;
    };
    auto singleTrack = [&](const std::string &name, const char *field, Snapshot after) {
        CaseResult r = runCase(base, after);
        check(r.beforeRev != r.afterRev, name + ": revision changed");
        check(r.diffTotal == 1, name + ": exactly one diff entry");
        check(contains(r.json, "\"ok\":true"), name + ": get_changes ok");
        check(!contains(r.json, "revision_diff_inconsistent"), name + ": no revision_diff_inconsistent");
        check(contains(r.json, std::string("\"type\":\"track_field_changed\",\"field\":\"") + field + "\""),
              name + ": track_field_changed " + field);
        return r;
    };
    auto singleNote = [&](const std::string &name, const char *field, Snapshot after) {
        CaseResult r = runCase(base, after);
        check(r.beforeRev != r.afterRev, name + ": revision changed");
        check(r.diffTotal == 1, name + ": exactly one diff entry");
        check(contains(r.json, "\"ok\":true"), name + ": get_changes ok");
        check(!contains(r.json, "revision_diff_inconsistent"), name + ": no revision_diff_inconsistent");
        check(contains(r.json, std::string("\"type\":\"note_field_changed\",\"field\":\"") + field + "\""),
              name + ": note_field_changed " + field);
        return r;
    };

    // 2) Batch 2 six+ missing fields, each changed alone
    {
        Snapshot s = base; s.barMeta[0].repeatStart = true;
        singleBar("repeatStart", "repeatStart", s);
    }
    {
        Snapshot s = base; s.barMeta[0].repeatEnd = true;
        singleBar("repeatEnd", "repeatEnd", s);
    }
    {
        Snapshot s = base; s.barMeta[0].repeatCount = 2;
        singleBar("repeatCount", "repeatCount", s);
    }
    {
        Snapshot s = base; s.barMeta[0].alternateEndingMask = 1;
        singleBar("alternateEndingMask", "alternateEndingMask", s);
    }
    {
        Snapshot s = base; s.barMeta[0].directions.push_back(1);
        CaseResult r = singleBar("directions", "directions", s);
        check(contains(r.json, "\"new\":[1]"), "directions: new value [1]");
    }
    {
        Snapshot s = base; s.tracks[0].lyrics.text[0] = "la";
        singleTrack("lyrics_text", "lyrics", s);
    }
    {
        Snapshot s = base; s.tracks[0].lyrics.offset[0] = 3;
        singleTrack("lyrics_offset", "lyrics", s);
    }
    {
        Snapshot s = base; s.tracks[0].lyrics.dispatched = true;
        singleTrack("lyrics_visible", "lyrics", s);
    }
    {
        Snapshot s = base; s.beats[0].notes[0].accentFlags = 1;
        singleNote("accentFlags", "accentFlags", s);
    }
    {
        Snapshot s = base; s.beats[0].notes[0].antiAccent = 1;
        singleNote("antiAccent", "antiAccent", s);
    }
    // 3) existing Batch 2-B3 chord + B1 tripletFeel still report
    {
        Snapshot s = base;
        s.beats[0].chordOk = true;
        s.beats[0].chordResolved = true;
        s.beats[0].chordId = "c1";
        s.beats[0].chordName = "Am";
        s.beats[0].chordEmpty = true;
        CaseResult r = runCase(base, s);
        check(r.beforeRev != r.afterRev, "chord: revision changed");
        check(r.diffTotal == 1, "chord: exactly one diff entry");
        check(contains(r.json, "\"ok\":true"), "chord: get_changes ok");
        check(contains(r.json, "\"type\":\"beat_field_changed\",\"field\":\"chord\""), "chord: beat_field_changed chord");
    }
    {
        Snapshot s = base;
        s.barMeta[0].tripletFeelRaw = 1;
        s.barMeta[0].tripletFeel = "Triplet8th";
        CaseResult r = runCase(base, s);
        check(r.beforeRev != r.afterRev, "tripletFeel: revision changed");
        check(r.diffTotal == 1, "tripletFeel: exactly one diff entry");
        check(contains(r.json, "\"ok\":true"), "tripletFeel: get_changes ok");
        check(contains(r.json, "\"type\":\"bar_field_changed\",\"field\":\"tripletFeel\""),
              "tripletFeel: bar_field_changed tripletFeel");
    }
    // 4) mixed lyrics + track name -> both entries reported
    {
        Snapshot s = base;
        s.tracks[0].lyrics.text[0] = "la";
        s.tracks[0].name = "Guitar2";
        CaseResult r = runCase(base, s);
        check(r.beforeRev != r.afterRev, "lyrics+name: revision changed");
        check(r.diffTotal == 2, "lyrics+name: two diff entries");
        check(contains(r.json, "\"ok\":true"), "lyrics+name: get_changes ok");
        check(contains(r.json, "\"changeCount\":2"), "lyrics+name: changeCount 2");
        check(contains(r.json, "\"field\":\"lyrics\""), "lyrics+name: lyrics reported");
        check(contains(r.json, "\"field\":\"name\""), "lyrics+name: name reported");
        check(!contains(r.json, "revision_diff_inconsistent"), "lyrics+name: no revision_diff_inconsistent");
    }
    // 5) unsupportedFields cleanup
    {
        Snapshot s = base; s.tracks[0].name = "Guitar2";
        CaseResult r = runCase(base, s);
        std::string expected = "\"unsupportedFields\":[\"articulations\",\"articulationNames\",\"elementNames\","
                               "\"dirty\",\"dynamicName\",\"velocityCurves\",\"tempoPositionUnits\",\"lastUserSelection\"]";
        check(contains(r.json, expected), "unsupportedFields: cleaned list present");
        check(!contains(r.json, "\"chords\""), "unsupportedFields: no chords");
        check(!contains(r.json, "\"accents\""), "unsupportedFields: no accents");
        check(!contains(r.json, "\"repeats\""), "unsupportedFields: no repeats");
    }

    std::cout << "test_cpp_diff: " << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
