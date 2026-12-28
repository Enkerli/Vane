#pragma once
// What Cushion writes from its memory of MIDI (Source/MidiRing.h) into a take: one type-1 MIDI file and the lanes
// it holds (LIBRARY_SPEC §8, §8.5), and the chords the suite's SysEx carried.
//
//   track 0  the tempo (the host's, else 120 bpm), its time signature, and a text naming who played
//   track 1  the MIDI as it reached Cushion: notes, controllers, pressure, bend, and the suite's SysEx frames whole,
//            so playing the file into the suite again sends its chords on as they came
//   track 2  the chords as markers (meta 0x06), one at each change: the `chords` lane (only when there are any)
//
// Beside it, state/<stem>/chords.json lists each chord with its time in seconds from the take's start, and what the
// message said of it: symbol, pitch classes (pcs, leftmost = LSB), root, notes, the next chord, and who sent it.
//
// Where the chords come from, the first that has any (chordsFor): the suite's SysEx; else chords held as notes on
// channel 16 (GloriArp's "Chords as notes on 16", Progression Studio's chord-channel layout); else the chords the
// senders left in the suite library folder (Source/SuiteChords.hpp), for hosts that drop SysEx between plug-ins.
// Not for the audio thread.
#include "MidiRing.h"
#include "../../Source/SuiteChords.hpp"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <vector>

namespace cushion::midi
{
struct Chord
{
    double at = 0;                  // seconds after the take's start
    juce::String symbol, next, from;
    int pcs = -1, root = -1;
    juce::Array<juce::var> notes;
    juce::String name() const { return symbol.isNotEmpty() ? symbol : pcs >= 0 ? "pcs " + juce::String (pcs) : juce::String ("?"); }
};

/** The chords the suite's SysEx carried in `cut`, from sample `start` on, at `rate`: one at each change. */
inline std::vector<Chord> chordsIn (const MidiRing::Cut& cut, int64_t start, double rate)
{
    std::vector<Chord> out;
    for (const auto& m : SuiteFrames::messages (cut.frames))
    {
        const auto j = juce::JSON::parse (juce::String::fromUTF8 (m.json.data(), (int) m.json.size()));
        if (j.getProperty ("type", "").toString() != "chord") continue;
        const auto body = j.getProperty ("body", {});
        Chord c;
        c.at = juce::jmax (0.0, (double) (m.pos - start) / rate);
        c.symbol = body.getProperty ("symbol", "").toString();
        c.next = body.getProperty ("next", "").toString();
        c.from = j.getProperty ("from", "").toString();
        if (body.hasProperty ("pcs")) c.pcs = (int) body.getProperty ("pcs", -1);
        if (body.hasProperty ("root")) c.root = (int) body.getProperty ("root", -1);
        if (const auto* a = body.getProperty ("notes", {}).getArray()) c.notes = *a;
        if (c.symbol.isEmpty() && c.pcs < 0) continue;
        // a chord sent again (each time round a loop, or on start) is not a change
        if (! out.empty() && out.back().symbol == c.symbol && out.back().pcs == c.pcs) continue;
        out.push_back (c);
    }
    return out;
}

/** Chords held as notes on channel 16 in `cut`: at each note-on there, the notes then held (three or more), named. */
inline std::vector<Chord> chordsHeld (const MidiRing::Cut& cut, int64_t start, double rate)
{
    std::vector<Chord> out;
    bool held[128] {};
    size_t i = 0;
    const auto& ev = cut.events;
    while (i < ev.size())
    {
        // the messages at one moment (one block's worth of slack: a chord's notes arrive together)
        const int64_t at = ev[i].pos;
        bool started = false;
        for (; i < ev.size() && ev[i].pos - at <= 64; ++i)
        {
            const auto& e = ev[i];
            if (e.size < 3 || (e.bytes[0] & 0x0F) != 15) continue;
            const int st = e.bytes[0] & 0xF0, n = e.bytes[1] & 0x7F;
            if (st == 0x90 && e.bytes[2] > 0) { held[n] = true; started = true; }
            else if (st == 0x80 || st == 0x90) held[n] = false;
        }
        if (! started) continue;
        int pcs = 0, count = 0, bass = -1;
        for (int n = 0; n < 128; ++n)
            if (held[n]) { pcs |= 1 << (n % 12); ++count; if (bass < 0) bass = n % 12; }
        if (count < 3) continue;
        Chord c;
        c.at = juce::jmax (0.0, (double) (at - start) / rate);
        c.pcs = pcs; c.root = bass;
        c.symbol = juce::String (enkerli::suitechords::nameOf (pcs, bass));
        c.from = "channel 16";
        for (int n = 0; n < 128; ++n) if (held[n]) c.notes.add (n);
        if (! out.empty() && out.back().pcs == c.pcs) continue;
        out.push_back (c);
    }
    return out;
}

/** The chords other pieces left in the suite library folder, as the keeper placed them in `cut`. */
inline std::vector<Chord> chordsShared (const MidiRing::Cut& cut, int64_t start, double rate)
{
    std::vector<Chord> out;
    for (const auto& x : cut.shared)
    {
        Chord c;
        c.at = juce::jmax (0.0, (double) (x.pos - start) / rate);
        c.symbol = juce::String::fromUTF8 (x.symbol.c_str());
        c.next = juce::String::fromUTF8 (x.next.c_str());
        c.from = juce::String::fromUTF8 (x.from.c_str());
        c.pcs = x.pcs; c.root = x.root;
        if (c.symbol.isEmpty() && c.pcs < 0) continue;
        if (! out.empty() && out.back().symbol == c.symbol && out.back().pcs == c.pcs) continue;
        out.push_back (c);
    }
    return out;
}

/** The take's chords: from the suite's SysEx; else held on channel 16; else from the suite library folder. */
inline std::vector<Chord> chordsFor (const MidiRing::Cut& cut, int64_t start, double rate)
{
    auto c = chordsIn (cut, start, rate);
    if (c.empty()) c = chordsHeld (cut, start, rate);
    if (c.empty()) c = chordsShared (cut, start, rate);
    return c;
}

/** A cut that reaches back before the take (`lead` samples) brought down to the take's stretch [start, end): its
 *  messages inside it; the chord in force as it starts (the last chord message before it, whose frames move to the
 *  start); and a note-off at the end for each note still held, so no note in the file hangs. */
inline MidiRing::Cut toTake (const MidiRing::Cut& wide, int64_t start, int64_t end)
{
    MidiRing::Cut out;
    // the last chord message completed before the start: its frames, by their message id
    int lastChord = -1;
    std::vector<MidiRing::Frame> early;
    for (const auto& f : wide.frames) if (f.pos < start) early.push_back (f);
    for (const auto& m : SuiteFrames::messages (early))
        if (m.json.find ("\"type\":\"chord\"") != std::string::npos) lastChord = m.msgId;
    for (const auto& f : wide.frames)
    {
        SuiteFrames::Info info;
        if (f.pos >= start && f.pos < end) out.frames.push_back (f);
        else if (f.pos < start && lastChord >= 0 && SuiteFrames::decode (f.bytes, info) && info.msgId == lastChord)
            out.frames.push_back ({ start, f.bytes });
    }
    std::stable_sort (out.frames.begin(), out.frames.end(), [] (const MidiRing::Frame& a, const MidiRing::Frame& b) { return a.pos < b.pos; });
    // the chords from the library folder: the one in force at the start (moved to it), then those inside
    const MidiRing::Shared* inForce = nullptr;
    for (const auto& x : wide.shared) if (x.pos < start) inForce = &x;
    if (inForce != nullptr) { auto x = *inForce; x.pos = start; out.shared.push_back (x); }
    for (const auto& x : wide.shared) if (x.pos >= start && x.pos < end) out.shared.push_back (x);
    // the chord held on channel 16 as the take starts: its notes again at the start, so the take names it
    bool held[16][128] {};
    {
        bool on16[128] {};
        for (const auto& e : wide.events)
        {
            if (e.pos >= start) break;
            if (e.size < 3 || (e.bytes[0] & 0x0F) != 15) continue;
            const int st = e.bytes[0] & 0xF0;
            if (st == 0x90 && e.bytes[2] > 0) on16[e.bytes[1] & 0x7F] = true;
            else if (st == 0x80 || st == 0x90) on16[e.bytes[1] & 0x7F] = false;
        }
        int count = 0;
        for (bool b : on16) count += b ? 1 : 0;
        if (count >= 3)
            for (int n = 0; n < 128; ++n)
                if (on16[n]) { MidiRing::Event e; e.pos = start; e.size = 3; e.bytes[0] = 0x9F; e.bytes[1] = (uint8_t) n; e.bytes[2] = 64; out.events.push_back (e); held[15][n] = true; }
    }
    for (const auto& e : wide.events)
    {
        if (e.pos < start || e.pos >= end) continue;
        out.events.push_back (e);
        const int st = e.bytes[0] & 0xF0, ch = e.bytes[0] & 0x0F;
        if (e.size >= 3 && st == 0x90 && e.bytes[2] > 0) held[ch][e.bytes[1] & 0x7F] = true;
        else if (e.size >= 3 && (st == 0x80 || st == 0x90)) held[ch][e.bytes[1] & 0x7F] = false;
    }
    for (int ch = 0; ch < 16; ++ch)
        for (int n = 0; n < 128; ++n)
            if (held[ch][n]) { MidiRing::Event e; e.pos = end; e.size = 3; e.bytes[0] = (uint8_t) (0x80 | ch); e.bytes[1] = (uint8_t) n; out.events.push_back (e); }
    return out;
}

/** What a cut holds, lane by lane (a lane is listed only when it holds something). */
struct Held { bool notes = false, breath = false, expression = false, pressure = false, slide = false; int noteCount = 0;
              bool any() const { return notes || breath || expression || pressure || slide; } };
inline Held whatIsIn (const MidiRing::Cut& cut)
{
    Held h;
    for (const auto& e : cut.events)
    {
        const int st = e.bytes[0] & 0xF0;
        if (st == 0x90 && e.size >= 3 && e.bytes[2] > 0) { h.notes = true; ++h.noteCount; }
        else if (st == 0xB0 && e.size >= 3 && e.bytes[1] == 2)  h.breath = true;
        else if (st == 0xB0 && e.size >= 3 && e.bytes[1] == 11) h.expression = true;
        else if (st == 0xB0 && e.size >= 3 && e.bytes[1] == 74) h.slide = true;
        else if (st == 0xD0 || st == 0xA0) h.pressure = true;
    }
    return h;
}

/** "4/4" → 4, 4 (0, 0 when it isn't a time signature). */
inline void meterOf (const juce::String& m, int& num, int& den)
{
    num = m.upToFirstOccurrenceOf ("/", false, false).getIntValue();
    den = m.fromFirstOccurrenceOf ("/", false, false).getIntValue();
    if (num < 1 || num > 64 || den < 1 || den > 64 || (den & (den - 1)) != 0) num = den = 0;
}

/** The MIDI file (above): samples from `start` at `rate`, written at `bpm` (else 120). False when it can't be written. */
inline bool writeFile (const juce::File& f, const MidiRing::Cut& cut, int64_t start, double rate, double bpm,
                       const juce::String& meter, const juce::String& who, const std::vector<Chord>& chords)
{
    const int usPerQuarter = juce::roundToInt (60.0e6 / (bpm >= 20.0 && bpm <= 999.0 ? bpm : 120.0));
    const double ticksPerSecond = 960.0 * 1.0e6 / usPerQuarter;
    auto tick = [&] (int64_t pos) { return juce::jmax (0.0, (double) (pos - start) / rate * ticksPerSecond); };
    juce::MidiMessageSequence meta, played, marks;
    meta.addEvent (juce::MidiMessage::tempoMetaEvent (usPerQuarter), 0.0);
    int num = 0, den = 0;
    meterOf (meter, num, den);
    if (num > 0) meta.addEvent (juce::MidiMessage::timeSignatureMetaEvent (num, den), 0.0);
    meta.addEvent (juce::MidiMessage::textMetaEvent (1, who), 0.0);
    for (const auto& e : cut.events) played.addEvent (juce::MidiMessage (e.bytes, e.size), tick (e.pos));
    for (const auto& fr : cut.frames) played.addEvent (juce::MidiMessage (fr.bytes.data(), (int) fr.bytes.size()), tick (fr.pos));
    played.sort();
    played.updateMatchedPairs();
    for (const auto& c : chords) marks.addEvent (juce::MidiMessage::textMetaEvent (6, c.name()), c.at * ticksPerSecond);
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote (960);
    mf.addTrack (meta);
    mf.addTrack (played);
    if (! chords.empty()) mf.addTrack (marks);
    f.deleteFile();
    juce::FileOutputStream fos (f);
    return fos.openedOk() && mf.writeTo (fos, 1);
}

/** The lanes the file holds: notes and controllers in track 1, chords in track 2. */
inline juce::Array<juce::var> lanesFor (const Held& h, bool chords, const juce::String& stem, const juce::String& name)
{
    juce::Array<juce::var> lanes;
    auto lane = [&] (const juce::String& id, const juce::String& kind, const juce::String& n, int track, int cc)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", stem + "-" + id); o->setProperty ("kind", kind); o->setProperty ("name", n); o->setProperty ("track", track);
        if (cc >= 0) o->setProperty ("cc", cc);
        lanes.add (juce::var (o));
    };
    if (h.notes)      lane ("notes", "notes", name, 1, -1);
    if (h.breath)     lane ("breath", "breath", name + " breath", 1, 2);
    if (h.expression) lane ("expression", "expression", name + " expression", 1, 11);
    if (h.slide)      lane ("slide", "slide", name + " slide", 1, 74);
    if (h.pressure)   lane ("pressure", "pressure", name + " pressure", 1, -1);
    if (chords)       lane ("chords", "chords", name + " chords", 2, -1);
    return lanes;
}

/** state/<stem>/chords.json: the chords, each with what its message said. */
inline juce::var chordsJson (const std::vector<Chord>& chords)
{
    juce::Array<juce::var> list;
    for (const auto& c : chords)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("at", std::round (c.at * 1000.0) / 1000.0);
        o->setProperty ("symbol", c.name());
        if (c.pcs >= 0) o->setProperty ("pcs", c.pcs);
        if (c.root >= 0) o->setProperty ("root", c.root);
        if (! c.notes.isEmpty()) o->setProperty ("notes", c.notes);
        if (c.next.isNotEmpty()) o->setProperty ("next", c.next);
        if (c.from.isNotEmpty()) o->setProperty ("from", c.from);
        list.add (juce::var (o));
    }
    auto* o = new juce::DynamicObject();
    o->setProperty ("format", "mtilt-take-chords");
    o->setProperty ("formatVersion", 1);
    o->setProperty ("chords", juce::var (list));
    return juce::var (o);
}

/** Whether a take already holds notes from `who` (a member's label, or the piece or title that kept the take), so a
 *  Cushion behind that instrument doesn't add the same notes again; and whether it holds any chords. */
inline void alreadyIn (const juce::File& take, const juce::String& who, bool& notesFromWho, bool& chords)
{
    notesFromWho = chords = false;
    auto manifest = take.getChildFile (take.getFileName() + ".json");
    if (! manifest.existsAsFile()) manifest = take.getChildFile ("take.json");
    const auto m = juce::JSON::parse (manifest);
    auto scan = [&] (const juce::var& lanes, bool theirs)
    {
        if (const auto* a = lanes.getArray())
            for (const auto& l : *a)
            {
                const auto kind = l.getProperty ("kind", "").toString();
                if (kind == "chords") chords = true;
                if (theirs && kind == "notes") notesFromWho = true;
            }
    };
    if (m.isObject() && who.isNotEmpty())
    {
        // the manifest's player, as Source/Takes/KeepAnswer.h soundsIn() names it
        const juce::String piece = m.getProperty ("piece", m.getProperty ("product", "")).toString();
        bool theirs = who == piece || who == m.getProperty ("title", "").toString();
        if (const auto* a = m.getProperty ("lanes", {}).getArray())
            for (const auto& l : *a)
                if (l.getProperty ("role", "") == "main"
                    && l.getProperty ("name", "").toString().upToLastOccurrenceOf (" (sound)", false, false).trim() == who) theirs = true;
        scan (m.getProperty ("lanes", {}), theirs);
        // a vane-take: its MIDI is the take's own file, no lanes listed
        if (theirs && ! m.hasProperty ("lanes") && (int) m.getProperty ("notes", 0) > 0) notesFromWho = true;
    }
    for (const auto& f : take.getChildFile ("lanes").findChildFiles (juce::File::findFiles, false, "*.json"))
    {
        const auto a = juce::JSON::parse (f);
        const auto label = a.getProperty ("member", {}).getProperty ("label", a.getProperty ("piece", "")).toString();
        scan (a.getProperty ("lanes", {}), who.isNotEmpty() && label == who);
    }
}
} // namespace cushion::midi
