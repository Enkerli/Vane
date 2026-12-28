#pragma once
// Cushion answers Keep: when another piece keeps a take (Vane's Keep, for now), it leaves a keep call in the suite
// library folder (Source/Takes/KeepCall.h). Cushion looks for calls ten times a second, cuts the same stretch of
// time out of its memory (Source/TakeRing.h) and adds two audio lanes to that take, beside take.json:
//
//   <take> cushion-wet.wav   what Cushion played: the sound as heard, after the room (role "wet")
//   <take> cushion-dry.wav   what came into Cushion: the sound as played into it (role "input")
//   (<take> is the take folder's name, so each file says which take it is; before 2026-12-20, cushion-wet.wav...)
//   <take> cushion.mid   what reached Cushion's MIDI input (since 2026-12-28; CushionMidi.h): notes and controllers,
//                        the suite's SysEx whole, and the chords it carried as markers
//   state/cushion/chords.json   those chords, when there were any
//   lanes/cushion.json   the add-on that lists them, with the preset and settings in force
//
// MIDI (2026-12-28). Cushion keeps two minutes of the MIDI it is sent too (Source/MidiRing.h), so a track whose
// instrument keeps no memory of its own (a hardware synth, Menagerie, Swoop) still gets its notes into a take, and
// the chords GloriArp and Progression Studio send as the suite's SysEx get a `chords` lane. It leaves out the notes
// when the take already holds them from the instrument whose sound it heard (Vane, Frankensax keep their own), and
// the chords when the take already has a chords lane.
//
// Keep at Cushion (2026-12-28, GROUP_TAKES.md §4.3): Cushion's own Keep keeps the last phrase it heard (from the first
// sound or note after two seconds of quiet), waits for the room's tail, and writes a take of its own:
//   with a Group: <MTILT>/Takes/Groups/<date time> <group>/, the group's take, and a call inviting its members;
//   without one:  <MTILT>/Takes/Cushion/<date time> <title>/, and a call to the effects that heard it (other Cushions).
// Its lanes: the sound that came in as the take's main lane (the group's sum on a bus), the room as `wet`, and its
// MIDI. Answers can come in for 20 s after the take's end; then Cushion writes the take's one library item.
//
// A reverb keeps sounding after the playing stops, so the wet side runs on past the take's end by the room's tail
// (Cushion waits until it has heard it, at most 15 s). A take from before Cushion's memory reaches is left alone;
// one that starts earlier than it reaches starts late, and the add-on says by how much. A stretch where Cushion
// heard nothing at all is left alone too. Several Cushions answer one call each: the second writes
// cushion-2-wet.wav and lanes/cushion-2.json, and so on.
//
// Which calls Cushion answers (LIBRARY_SPEC §8.5, 2026-12-20). Cushion has a Group setting (empty by default):
//   - with a group, it answers only that group's calls and calls with no group; without one, every call;
//   - it compares its dry input with the sounds already in the take (the take's main lane, members' stems:
//     Source/Follows.h). A call with no group is answered only when Cushion heard one of them; a group's call is
//     answered either way. The add-on's member.follows names the sound it heard, when it heard one.
// A take with no sound to compare with (a take kept before 2026-12-13, a piece that keeps no sound) is answered as
// before.
//
// Message thread (a Timer); the files are written on a background thread.
#include "TakeRing.h"
#include "MidiRing.h"
#include "Follows.h"
#include "CushionMidi.h"
#include "../../Source/Takes/GroupTake.h"
#include "../../Source/Takes/KeepAnswer.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <map>
#include <deque>
#include <memory>
#include <set>
#include <thread>

namespace cushion
{
class KeepAnswer final : private juce::Timer
{
public:
    struct Sound { juce::String preset; bool edited = false; juce::var settings; double tailSeconds = 2.0;
                   juce::String group, trackName, trackColour;   // the Group setting; the host's track, when it says
                   double bpm = 0; juce::String meter; };        // the host's tempo and time signature (0: none)
    // ring, midi: the processor's memory; sound: what Cushion is set to now (the message thread asks it when answering)
    KeepAnswer (TakeRing& r, MidiRing& m, std::function<Sound()> s) : ring (r), midiRing (m), sound (std::move (s))
    {
        startTimerHz (10);   // (calls left before this Cushion started aren't for it: the watcher skips them)
    }
    ~KeepAnswer() override { stopTimer(); }

    // (the check) one look for calls, now; and what each answer came to, as it is written
    void lookNow() { timerCallback(); }
    std::function<void (const juce::var&)> onAnswered;

    // The lanes Cushion adds for `c` from `cut`: the files written into the take folder and the add-on describing
    // them. Returns the add-on (with "error" when something couldn't be written). Any thread.
    static juce::var writeAnswer (const vane::keepcall::Call& c, const TakeRing::Cut& cut, double rate, double takeSeconds, const Sound& s,
                                  const juce::String& follows = {}, const MidiRing::Cut* heardMidi = nullptr)
    {
        // what of the MIDI goes in (above): none of the notes the instrument it heard kept already, no second chords lane
        MidiRing::Cut m;
        if (heardMidi != nullptr) m = *heardMidi;
        bool theirNotes = false, haveChords = false;
        midi::alreadyIn (c.take, follows, theirNotes, haveChords);
        if (theirNotes) m.events.clear();
        const auto chords = haveChords ? std::vector<midi::Chord>() : midi::chordsFor (m, cut.start, rate);
        if (haveChords) m.frames.clear();
        const auto held = midi::whatIsIn (m);
        const bool sound = ! silent (cut.dry) || ! silent (cut.wet);
        if (! sound && ! held.any() && chords.empty()) return skipped ("Cushion heard nothing then");

        // Several Cushions may answer the same call at once, in this process or others: each takes its name under a
        // lock across processes and holds it with an empty add-on until its own is written.
        juce::String why;
        const auto addOn = vane::keepanswer::reserveAddOn (c.take, "cushion", why);
        if (addOn == juce::File()) return error (why);
        const auto stem = addOn.getFileNameWithoutExtension();   // cushion, cushion-2...
        // each sound named after the take as well (2026-12-20), so out of its folder it still says which take it is
        const auto files = c.take.getFileName() + " " + stem;
        const auto wetFile = c.take.getChildFile (files + "-wet.wav"), dryFile = c.take.getChildFile (files + "-dry.wav");
        if (sound && (! vane::keepanswer::writeWav (wetFile, cut.wet, cut.frames, rate) || ! vane::keepanswer::writeWav (dryFile, cut.dry, cut.frames, rate)))
            return error ("could not write the sound into " + c.take.getFullPathName());

        const double seconds = (double) cut.frames / rate;
        auto lane = [&] (const juce::String& id, const juce::String& role, const juce::String& name, const juce::File& f)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", id); o->setProperty ("kind", "audio"); o->setProperty ("role", role);
            o->setProperty ("name", name); o->setProperty ("file", f.getFileName());
            o->setProperty ("start", round3 (cut.lateSeconds)); o->setProperty ("seconds", round3 (seconds));
            return juce::var (o);
        };
        const juce::String n = stem == "cushion" ? juce::String() : " " + stem.fromLastOccurrenceOf ("-", false, false);
        auto* o = new juce::DynamicObject();
        o->setProperty ("format", "mtilt-take-lanes");
        o->setProperty ("formatVersion", 1);
        o->setProperty ("piece", "cushion");
        o->setProperty ("call", c.id);
        o->setProperty ("when", juce::Time::getCurrentTime().toISO8601 (true));
        const auto label = s.trackName.isNotEmpty() ? s.trackName : vane::keepanswer::numberedLabel ("Cushion", stem);
        o->setProperty ("member", vane::keepanswer::member (label, s.group, follows, s.trackName, s.trackColour));
        juce::Array<juce::var> lanes;
        if (sound)
        {
            lanes.add (lane (stem + "-wet", "wet", "Cushion" + n + " (wet)", wetFile));
            lanes.add (lane (stem + "-dry", "input", "Cushion" + n + " input (dry)", dryFile));
        }
        if (held.any() || ! chords.empty())
        {
            const auto midName = files + ".mid";
            if (! midi::writeFile (c.take.getChildFile (midName), m, cut.start, rate, c.hostBpm > 0 ? c.hostBpm : s.bpm,
                                   c.hostBpm > 0 ? c.hostMeter : s.meter, label + " (heard by Cushion)", chords))
                return error ("could not write " + midName);
            auto* f = new juce::DynamicObject();
            f->setProperty ("midi", midName);
            o->setProperty ("files", juce::var (f));
            lanes.addArray (midi::lanesFor (held, ! chords.empty(), stem, label));
            if (! chords.empty()) writeChords (c.take, stem, chords);
            o->setProperty ("notes", held.noteCount);
        }
        o->setProperty ("lanes", juce::var (lanes));
        auto* align = new juce::DynamicObject();
        align->setProperty ("clock", "steady");   // lined up by the shared clock, to within a block or so
        align->setProperty ("refine", "input");   // the input lane is the same sound as the take's own: line it up on that
        o->setProperty ("align", juce::var (align));
        o->setProperty ("tailSeconds", round3 (juce::jmax (0.0, seconds + cut.lateSeconds - takeSeconds)));
        if (cut.lateSeconds > 0) o->setProperty ("lateSeconds", round3 (cut.lateSeconds));
        auto* st = new juce::DynamicObject();
        st->setProperty ("preset", s.preset);
        st->setProperty ("edited", s.edited);
        st->setProperty ("settings", s.settings);
        if (! chords.empty()) st->setProperty ("chords", "state/" + stem + "/chords.json");
        o->setProperty ("state", juce::var (st));
        juce::var json (o);
        if (! addOn.replaceWithText (juce::JSON::toString (json))) return error ("could not write " + addOn.getFullPathName());
        return json;
    }

    // ── Keep at Cushion ─────────────────────────────────────────────────────────────────────────────────────────

    // Where Cushion's own takes go when it has no group (tests point it elsewhere; ENKERLI_TAKES_DIR moves both).
    static juce::File ownTakesFolder() { return vane::suitelib::toFile (vane::suitelib::shared::takesDir()).getChildFile ("Cushion"); }

    // (message thread) Keep: the last phrase Cushion heard, as a take of its own. Returns what happens now, in words
    // for the panel (the answer comes later through onKept and status()).
    juce::String keep (const juce::String& title = {})
    {
        if (! ring.ready()) return setStatus ("Keep: Cushion isn't running yet (start the transport or play into it).");
        if (own != nullptr) return setStatus ("Keep: still keeping the last one.");
        int64_t start = 0, end = 0, startNs = 0, endNs = 0;
        if (! ring.lastPhrase (start, end))
        {
            // chords alone start no take, but say whether any reached Cushion (the suite's SysEx is easy to lose on the way)
            MidiRing::Cut heard;
            const int64_t now = ring.written();
            midiRing.cut (now - (int64_t) (TakeRing::kSeconds * ring.rate()), now, heard);
            const auto msgs = SuiteFrames::messages (heard.frames).size();
            size_t shared = 0;
            for (const auto& x : sharedChords) shared += x.pos >= now - (int64_t) (TakeRing::kSeconds * ring.rate()) ? 1 : 0;
            return setStatus ("Keep: no notes or sound in the last two minutes"
                              + (msgs > 0 ? " (" + juce::String ((int) msgs) + " suite messages, such as chords, did arrive)."
                                 : shared > 0 ? " (" + juce::String ((int) shared) + " chords did arrive through the suite folder)."
                                 : juce::String (", and no suite messages either.")));
        }
        const bool known = ring.timeAt (start, startNs) && ring.timeAt (end, endNs);
        own = std::make_unique<Own>();
        own->start = start; own->end = end; own->startNs = startNs; own->endNs = endNs; own->clockKnown = known;
        own->title = title.trim(); own->since = juce::Time::getMillisecondCounter(); own->when = juce::Time::getCurrentTime();
        return setStatus ("Keeping the last " + seconds ((double) (end - start) / ring.rate()) + ", with the room's tail...");
    }
    // (message thread) what Keep at Cushion last did, in words; and each step as it happens (the checks hear the JSON)
    juce::String status() const { return statusText; }
    std::function<void (const juce::var&)> onKept;

    // (any thread) Cushion's own take, written from what it cut: the folder, its manifest, its files. Returns the
    // manifest (with "path"), or one with "error".
    static juce::var writeOwn (const TakeRing::Cut& cut, const MidiRing::Cut& m, double rate, double takeSeconds, const Sound& s,
                               const juce::String& title, const juce::Time& when, const juce::File& groupsRoot = {}, const juce::File& ownRoot = {})
    {
        const bool grouped = vane::keepcall::groupSlug (s.group).isNotEmpty();
        const auto root = grouped ? (groupsRoot != juce::File() ? groupsRoot : vane::grouptake::groupsFolder())
                                  : (ownRoot != juce::File() ? ownRoot : ownTakesFolder());
        root.createDirectory();
        const auto who = s.trackName.isNotEmpty() ? s.trackName : juce::String ("Cushion");
        const auto name = title.isNotEmpty() ? title : grouped ? s.group.trim() : who;
        auto dir = root.getNonexistentChildFile (when.formatted ("%Y-%m-%d %H-%M-%S") + " " + juce::File::createLegalFileName (name).substring (0, 60), "", false);
        if (! dir.createDirectory()) return error ("could not create " + dir.getFullPathName());
        const auto stem = dir.getFileName();
        const auto chords = midi::chordsFor (m, cut.start, rate);
        const auto held = midi::whatIsIn (m);
        const double seconds = (double) cut.frames / rate;

        juce::Array<juce::var> lanes;
        auto audio = [&] (const juce::String& id, const juce::String& role, const juce::String& n, const juce::String& file)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", id); o->setProperty ("kind", "audio"); o->setProperty ("role", role);
            o->setProperty ("name", n); o->setProperty ("file", file);
            o->setProperty ("start", round3 (cut.lateSeconds)); o->setProperty ("seconds", round3 (seconds));
            lanes.add (juce::var (o));
        };
        if (! silent (cut.dry) || ! silent (cut.wet))
        {
            const auto dryName = stem + ".wav", wetName = stem + " room.wav";
            if (! vane::keepanswer::writeWav (dir.getChildFile (dryName), cut.dry, cut.frames, rate)
                || ! vane::keepanswer::writeWav (dir.getChildFile (wetName), cut.wet, cut.frames, rate))
                return error ("could not write the sound into " + dir.getFullPathName());
            audio ("cushion-in", "main", who + " (sound)", dryName);   // what came in: the take's clock
            audio ("cushion-wet", "wet", who + " (room)", wetName);
        }
        auto* o = new juce::DynamicObject();
        o->setProperty ("format", "mtilt-take");
        o->setProperty ("formatVersion", 1);
        o->setProperty ("piece", "cushion");
        o->setProperty ("title", name);
        o->setProperty ("when", when.toISO8601 (true));
        o->setProperty ("seconds", round3 (takeSeconds));
        auto* clk = new juce::DynamicObject();
        clk->setProperty ("bpm", s.bpm > 0 ? std::round (s.bpm * 100.0) / 100.0 : 120.0);
        if (s.meter.isNotEmpty()) clk->setProperty ("meter", s.meter);
        clk->setProperty ("followed", s.bpm > 0);
        o->setProperty ("clock", juce::var (clk));
        auto* keepObj = new juce::DynamicObject();
        keepObj->setProperty ("reach", "since-quiet");   // the last phrase: since a sound or note after two seconds of quiet
        keepObj->setProperty ("at", "cushion");
        o->setProperty ("keep", juce::var (keepObj));
        if (held.any() || ! chords.empty())
        {
            const auto midName = stem + ".mid";
            if (! midi::writeFile (dir.getChildFile (midName), m, cut.start, rate, s.bpm, s.meter, who, chords))
                return error ("could not write " + midName);
            auto* f = new juce::DynamicObject();
            f->setProperty ("midi", midName);
            o->setProperty ("files", juce::var (f));
            lanes.addArray (midi::lanesFor (held, ! chords.empty(), "cushion", who));
            if (! chords.empty()) writeChords (dir, "cushion", chords);
            o->setProperty ("notes", held.noteCount);
        }
        if (lanes.isEmpty()) { dir.deleteRecursively(); return skipped ("Cushion heard nothing then"); }
        o->setProperty ("lanes", juce::var (lanes));
        if (grouped)
        {
            auto* g = new juce::DynamicObject();
            g->setProperty ("id", vane::keepcall::groupSlug (s.group));
            g->setProperty ("name", s.group.trim());
            o->setProperty ("group", juce::var (g));
        }
        auto* st = new juce::DynamicObject();
        st->setProperty ("preset", s.preset);
        st->setProperty ("edited", s.edited);
        st->setProperty ("settings", s.settings);
        if (! chords.empty()) st->setProperty ("chords", "state/cushion/chords.json");
        o->setProperty ("state", juce::var (st));
        if (cut.lateSeconds > 0) o->setProperty ("lateSeconds", round3 (cut.lateSeconds));
        // the sound runs on past the phrase by the room's tail (seconds is the phrase; the WAVs are longer by this)
        if (! lanes.isEmpty() && lanes[0].getProperty ("kind", "") == "audio")
            o->setProperty ("tailSeconds", round3 (juce::jmax (0.0, seconds + cut.lateSeconds - takeSeconds)));
        juce::var json (o);
        if (! dir.getChildFile (stem + ".json").replaceWithText (juce::JSON::toString (json))) return error ("could not write " + stem + ".json");
        auto copy = juce::JSON::parse (juce::JSON::toString (json));
        copy.getDynamicObject()->setProperty ("path", dir.getFullPathName());
        return copy;
    }

    // (any thread) After the take's answers have closed: its one library item, with who answered. Returns the item's
    // file name, or empty with `why` set.
    static juce::String closeOwn (const juce::File& dir, juce::String& why)
    {
        const auto manifest = juce::JSON::parse (vane::grouptake::manifestOf (dir));
        if (! manifest.isObject()) { why = "no manifest in " + dir.getFullPathName(); return {}; }
       #ifdef JucePlugin_VersionString
        const juce::String version (JucePlugin_VersionString);
       #else
        const juce::String version;
       #endif
        auto item = vane::grouptake::item (manifest, dir, version);
        const bool grouped = manifest.getProperty ("group", {}).isObject();
        if (auto* io = item.getDynamicObject())
        {
            io->setProperty ("tags", juce::var (grouped ? juce::Array<juce::var> { "take", "group" } : juce::Array<juce::var> { "take" }));
            if (! grouped) io->setProperty ("title", manifest.getProperty ("title", "Cushion").toString() + ", "
                                                     + juce::Time::fromISO8601 (manifest.getProperty ("when", "").toString()).formatted ("%Y-%m-%d %H:%M"));
        }
        const auto when = juce::Time::fromISO8601 (manifest.getProperty ("when", "").toString());
        const auto name = juce::String (grouped ? "group-take-" : "cushion-take-") + when.formatted ("%Y-%m-%d-%H-%M-%S") + "-"
                        + item.getProperty ("id", "").toString().removeCharacters ("-").substring (0, 8) + ".json";
        return vane::suitelib::writeNewItem (name, item, why);
    }

    // (any thread) who has answered a take so far: each add-on's member label, in the order they came
    static juce::StringArray answeredBy (const juce::File& dir)
    {
        juce::StringArray who;
        auto files = dir.getChildFile ("lanes").findChildFiles (juce::File::findFiles, false, "*.json");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getCreationTime() < b.getCreationTime(); });
        for (const auto& f : files)
        {
            const auto a = juce::JSON::parse (f);
            const auto label = a.getProperty ("member", {}).getProperty ("label", a.getProperty ("piece", "")).toString();
            if (label.isNotEmpty() && a.hasProperty ("lanes")) who.add (label);
        }
        return who;
    }

    // (the checks) this Cushion's id in the calls it writes, and a folder its own takes go to instead
    juce::String instance() const { return instanceId; }
    juce::File groupsOverride, ownOverride;
    int answerWindowSeconds = 20;   // how long members may answer after the take's end
    static constexpr double kChordReach = 30.0;   // how far back the chord in force as a take starts is looked for

private:
    struct Waiting { vane::keepcall::Call call; juce::uint32 since = 0; };

    void timerCallback() override
    {
        if (! ring.ready()) return;
        for (const auto& c : calls.fresh())
            if (c.from.isEmpty() || c.from != instanceId)   // never its own call
                waiting.push_back ({ c, juce::Time::getMillisecondCounter() });
        for (auto it = waiting.begin(); it != waiting.end();)
            it = answer (*it) ? waiting.erase (it) : std::next (it);
        pollSharedChords();
        keepOwn();
        closeDue();
    }

    // Chords other pieces leave in the suite library folder (Source/SuiteChords.hpp), for hosts that drop SysEx
    // between plug-ins (Bitwig): each change, placed in this memory's samples, from a sender in Cushion's group or none.
    std::deque<MidiRing::Shared> sharedChords;
    std::map<std::string, int64_t> sharedSeen;   // sender's instance → the chord change last taken
    void pollSharedChords()
    {
        const auto group = sound().group.toStdString();
        const int64_t now = enkerli::steadyNanos();
        for (const auto& c : enkerli::suitechords::recent (10.0))
        {
            if (! c.playing || ! enkerli::suitechords::groupsMatch (group, c.group)) continue;
            auto& seen = sharedSeen[c.instance];
            if (c.at <= seen) continue;
            int64_t pos = 0;
            if (! ring.positionAt (c.at, pos))
            {
                if (now - c.at < 2'000'000'000) continue;   // the memory hasn't reached it yet: look again
                seen = c.at; continue;                      // before the memory: let it go
            }
            seen = c.at;
            sharedChords.push_back ({ pos, c.symbol, c.next, c.from, c.pcs, c.root });
            while (sharedChords.size() > 4096) sharedChords.pop_front();
        }
    }
    void addShared (MidiRing::Cut& wide, int64_t from, int64_t to) const
    {
        for (const auto& x : sharedChords) if (x.pos >= from && x.pos < to) wide.shared.push_back (x);
        std::stable_sort (wide.shared.begin(), wide.shared.end(), [] (const MidiRing::Shared& a, const MidiRing::Shared& b) { return a.pos < b.pos; });
    }

    // Keep at Cushion, once its tail is heard: cut, then write the take, its call, and wait for answers.
    struct Own { int64_t start = 0, end = 0, startNs = 0, endNs = 0; bool clockKnown = false; juce::String title; juce::uint32 since = 0;
                 juce::Time when; bool writing = false; };
    std::unique_ptr<Own> own;
    struct Open { juce::File dir; int64_t answerBy = 0; juce::String name; int shown = -1; };
    std::vector<Open> open;
    std::shared_ptr<std::vector<juce::var>> written = std::make_shared<std::vector<juce::var>>();
    std::shared_ptr<juce::CriticalSection> writtenLock = std::make_shared<juce::CriticalSection>();

    void keepOwn()
    {
        // what the background thread wrote: its take is open for answers until answerBy
        {
            std::vector<juce::var> done;
            { const juce::ScopedLock sl (*writtenLock); done.swap (*written); }
            for (const auto& json : done)
            {
                own.reset();
                if (onKept) onKept (json);
                if (json.hasProperty ("error")) { setStatus ("Keep: " + json.getProperty ("error", "").toString()); continue; }
                if (json.hasProperty ("skipped")) { setStatus ("Keep: " + json.getProperty ("skipped", "").toString() + "."); continue; }
                const juce::File dir (json.getProperty ("path", "").toString());
                const int64_t by = (juce::int64) json.getProperty ("answerByNs", (juce::int64) 0);
                open.push_back ({ dir, by, json.getProperty ("title", "").toString() });
                bool sound = false;
                if (const auto* l = json.getProperty ("lanes", {}).getArray())
                    for (const auto& v : *l) sound = sound || v.getProperty ("kind", "") == "audio";
                setStatus ("Kept \"" + dir.getFileName() + "\"" + (sound ? juce::String() : juce::String (" (MIDI only: no sound reached Cushion. Is it after the instrument?)"))
                           + ". " + (by > 0 ? "Waiting for the others' parts..." : "No one else can add to it (no shared clock)."));
            }
        }
        if (own == nullptr || own->writing) return;
        const double rate = ring.rate();
        const auto s = sound();
        const int64_t tailEnd = own->end + (int64_t) (juce::jlimit (0.25, 8.0, s.tailSeconds) * rate);
        const bool timeUp = juce::Time::getMillisecondCounter() - own->since > 15000;
        if (ring.written() < tailEnd && ! timeUp) return;   // the room is still sounding
        auto cut = std::make_shared<TakeRing::Cut>();
        auto m = std::make_shared<MidiRing::Cut>();
        if (! ring.cut (own->start, tailEnd, *cut)) { own.reset(); setStatus ("Keep: the memory no longer reaches that far."); return; }
        {
            // the phrase's MIDI, from its first sound to its last (plus the block it ended in), and the chord in force
            MidiRing::Cut wide;
            const int64_t midiEnd = own->end + (int64_t) (0.25 * rate);
            midiRing.cut (cut->start - (int64_t) (kChordReach * rate), midiEnd, wide);
            addShared (wide, cut->start - (int64_t) (kChordReach * rate), midiEnd);
            *m = midi::toTake (wide, cut->start, midiEnd);
        }
        own->writing = true;
        const auto o = *own;
        const double takeSeconds = (double) (o.end - o.start) / rate;
        const auto groups = groupsOverride, mine = ownOverride;
        const auto id = instanceId;
        const int window = answerWindowSeconds;
        auto out = written; auto lock = writtenLock;
        std::thread ([cut, m, rate, takeSeconds, s, o, groups, mine, id, window, out, lock] {
            auto json = writeOwn (*cut, *m, rate, takeSeconds, s, o.title, o.when, groups, mine);
            if (auto* jo = json.getDynamicObject(); jo != nullptr && json.hasProperty ("path"))
            {
                // the call, now that the folder has its manifest: the group's members, or the effects that heard it
                const juce::File dir (json.getProperty ("path", "").toString());
                if (o.clockKnown)
                {
                    vane::keepcall::Extra x;
                    x.group = s.group; x.title = o.title; x.from = id;
                    const bool grouped = vane::keepcall::groupSlug (s.group).isNotEmpty();
                    if (grouped) x.invite = "members";
                    x.answerBy = vane::keepcall::answerByFrom (o.endNs, enkerli::steadyNanos(), (double) window);
                    if (s.bpm > 0) { x.bpm = s.bpm; x.meter = s.meter; }
                    juce::String why;
                    const auto call = vane::keepcall::write (dir, o.startNs, o.endNs, "cushion", why, x);
                    if (call.isNotEmpty())
                    {
                        jo->setProperty ("keepCall", call);
                        jo->setProperty ("answerByNs", (juce::int64) x.answerBy);
                        // the manifest names its call, as Vane's group takes do
                        auto manifest = juce::JSON::parse (vane::grouptake::manifestOf (dir));
                        if (grouped)
                        {
                            if (auto* g = manifest.getProperty ("group", {}).getDynamicObject())
                            {
                                g->setProperty ("call", call);
                                g->setProperty ("answerBy", (juce::Time::getCurrentTime()
                                    + juce::RelativeTime ((double) (x.answerBy - enkerli::steadyNanos()) / 1.0e9)).toISO8601 (true));
                            }
                        }
                        else if (auto* mo = manifest.getDynamicObject()) mo->setProperty ("call", call);
                        vane::grouptake::manifestOf (dir).replaceWithText (juce::JSON::toString (manifest));
                    }
                    else jo->setProperty ("keepCallError", why);
                }
                else jo->setProperty ("keepCallError", "the take's times on the shared clock aren't known");
            }
            const juce::ScopedLock sl (*lock);
            out->push_back (json);
        }).detach();
    }

    // Takes kept here whose answers have closed: their library item. Meanwhile, who has answered.
    void closeDue()
    {
        const int64_t now = enkerli::steadyNanos();
        for (auto it = open.begin(); it != open.end();)
        {
            const auto who = answeredBy (it->dir);
            if (now < it->answerBy)
            {
                if (who.size() != it->shown)
                {
                    it->shown = who.size();
                    setStatus ("Kept \"" + it->dir.getFileName() + "\". " + (who.isEmpty() ? juce::String ("Waiting for the others' parts...")
                                                                                         : "Parts from " + who.joinIntoString (", ") + "..."));
                }
                ++it; continue;
            }
            juce::String why;
            const auto item = closeOwn (it->dir, why);
            setStatus ("Kept \"" + it->dir.getFileName() + "\"" + (who.isEmpty() ? juce::String() : ", with " + who.joinIntoString (", "))
                       + (item.isNotEmpty() ? juce::String (", in the library.") : ". (Not in the library: " + why + ")"));
            if (onKept)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("closed", it->dir.getFullPathName());
                o->setProperty ("libraryItem", item);
                if (item.isEmpty()) o->setProperty ("libraryError", why);
                o->setProperty ("members", juce::var (who));
                onKept (juce::var (o));
            }
            it = open.erase (it);
        }
    }

    juce::String setStatus (const juce::String& t) { statusText = t; return t; }
    static juce::String seconds (double s) { return s < 10 ? juce::String (s, 1) + " s" : juce::String (juce::roundToInt (s)) + " s"; }

    // true when done with the call (answered, or nothing to answer with); false to look again later
    bool answer (const Waiting& w)
    {
        const auto& c = w.call;
        const auto now = sound();
        if (! vane::keepcall::groupsMatch (now.group, c.groupId)) return true;   // another group's take
        if (! vane::keepcall::invites (c, true)) return true;
        if (c.answerBy > 0 && enkerli::steadyNanos() > c.answerBy) return true;  // the take has closed
        const double rate = ring.rate();
        int64_t end = 0, start = 0;
        if (! ring.positionAt (c.end, end)) return true;   // over before the memory reaches
        if (! ring.positionAt (c.start, start)) start = end - (int64_t) ((double) (c.end - c.start) * rate / 1.0e9);
        const auto s = sound();
        const int64_t tailEnd = end + (int64_t) (juce::jlimit (0.25, 8.0, s.tailSeconds) * rate);
        bool timeUp = juce::Time::getMillisecondCounter() - w.since > 15000;
        if (c.answerBy > 0 && enkerli::steadyNanos() > c.answerBy - 500'000'000) timeUp = true;   // answer before it closes
        if (ring.written() < tailEnd && ! timeUp) return false;   // the room is still sounding: wait for its tail
        auto cut = std::make_shared<TakeRing::Cut>();
        if (! ring.cut (start, tailEnd, *cut)) return true;
        auto m = std::make_shared<MidiRing::Cut>(), wide = std::make_shared<MidiRing::Cut>();
        midiRing.cut (cut->start - (int64_t) (kChordReach * rate), end, *wide);   // the take's stretch, not the tail
        addShared (*wide, cut->start - (int64_t) (kChordReach * rate), end);
        *m = midi::toTake (*wide, cut->start, end);
        if (silent (cut->dry) && silent (cut->wet) && m->events.empty() && m->frames.empty()) return true;   // (chords alone are no part)   // Cushion heard nothing then
        const double takeSeconds = (double) (end - start) / rate;
        auto done = onAnswered;
        std::thread ([c, cut, m, rate, takeSeconds, s, done] {
            juce::var json;
            const auto heard = whoItHeard (c, *cut, rate, takeSeconds);
            if (c.groupId.isEmpty() && heard.compared && heard.who.isEmpty())
                json = skipped ("Cushion didn't hear this take's sound");   // a Cushion on another track
            else
                json = writeAnswer (c, *cut, rate, takeSeconds, s, heard.who, m.get());
            if (done) juce::MessageManager::callAsync ([done, json] { done (json); });
        }).detach();
        return true;
    }

    struct Heard { bool compared = false; juce::String who; double best = 0; };
    // Compares the dry side of the cut with each sound already in the take, over the take's stretch.
    static Heard whoItHeard (const vane::keepcall::Call& c, const TakeRing::Cut& cut, double rate, double takeSeconds)
    {
        Heard h;
        const size_t frames = (size_t) juce::jmin ((double) cut.frames, takeSeconds * rate);
        for (const auto& snd : vane::keepanswer::soundsIn (c.take))
        {
            std::vector<int16_t> other;
            double otherRate = 0;
            if (! vane::keepanswer::readWav (snd.file, other, otherRate) || std::abs (otherRate - rate) > 1.0) continue;
            // line both up at the cut's first sample: a cut that starts late skips the same in the other sound
            const auto skip = (size_t) juce::jmax (0.0, (cut.lateSeconds - snd.start) * rate);
            if (skip * 2 >= other.size()) continue;
            h.compared = true;
            const double sim = follows::similarity (cut.dry.data(), frames, other.data() + skip * 2,
                                                    juce::jmin (frames, other.size() / 2 - skip), rate);
            if (sim > h.best) { h.best = sim; if (sim >= follows::kThreshold) h.who = snd.who; }
        }
        return h;
    }

    static juce::var skipped (const juce::String& why) { auto* o = new juce::DynamicObject(); o->setProperty ("skipped", why); return juce::var (o); }

    static bool silent (const std::vector<int16_t>& v)
    {
        for (auto x : v) if (std::abs ((int) x) > 3) return false;   // (-80 dB)
        return true;
    }
    static double round3 (double x) { return std::round (x * 1000.0) / 1000.0; }
    static juce::var error (const juce::String& why) { auto* o = new juce::DynamicObject(); o->setProperty ("error", why); return juce::var (o); }
    static void writeChords (const juce::File& take, const juce::String& stem, const std::vector<midi::Chord>& chords)
    {
        const auto f = take.getChildFile ("state/" + stem + "/chords.json");
        f.getParentDirectory().createDirectory();
        f.replaceWithText (juce::JSON::toString (midi::chordsJson (chords)));
    }

    TakeRing& ring;
    MidiRing& midiRing;
    std::function<Sound()> sound;
    juce::String instanceId = juce::Uuid().toDashedString();
    juce::String statusText;
    vane::keepanswer::CallWatcher calls;
    std::vector<Waiting> waiting;
};
} // namespace cushion
