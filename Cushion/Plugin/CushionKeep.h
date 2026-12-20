#pragma once
// Cushion answers Keep: when another piece keeps a take (Vane's Keep, for now), it leaves a keep call in the suite
// library folder (Source/Takes/KeepCall.h). Cushion looks for calls ten times a second, cuts the same stretch of
// time out of its memory (Source/TakeRing.h) and adds two audio lanes to that take, beside take.json:
//
//   <take> cushion-wet.wav   what Cushion played: the sound as heard, after the room (role "wet")
//   <take> cushion-dry.wav   what came into Cushion: the sound as played into it (role "input")
//   (<take> is the take folder's name, so each file says which take it is; before 2026-12-20, cushion-wet.wav...)
//   lanes/cushion.json   the add-on that lists them, with the preset and settings in force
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
#include "Follows.h"
#include "../../Source/Takes/KeepAnswer.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <set>
#include <thread>

namespace cushion
{
class KeepAnswer final : private juce::Timer
{
public:
    struct Sound { juce::String preset; bool edited = false; juce::var settings; double tailSeconds = 2.0;
                   juce::String group, trackName, trackColour; };   // the Group setting; the host's track, when it says
    // ring: the processor's memory; sound: what Cushion is set to now (the message thread asks it when answering)
    KeepAnswer (TakeRing& r, std::function<Sound()> s) : ring (r), sound (std::move (s))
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
                                  const juce::String& follows = {})
    {
        // Several Cushions may answer the same call at once, in this process or others: each takes its name under a
        // lock across processes and holds it with an empty add-on until its own is written.
        juce::String why;
        const auto addOn = vane::keepanswer::reserveAddOn (c.take, "cushion", why);
        if (addOn == juce::File()) return error (why);
        const auto stem = addOn.getFileNameWithoutExtension();   // cushion, cushion-2...
        // each sound named after the take as well (2026-12-20), so out of its folder it still says which take it is
        const auto files = c.take.getFileName() + " " + stem;
        const auto wetFile = c.take.getChildFile (files + "-wet.wav"), dryFile = c.take.getChildFile (files + "-dry.wav");
        if (! vane::keepanswer::writeWav (wetFile, cut.wet, cut.frames, rate) || ! vane::keepanswer::writeWav (dryFile, cut.dry, cut.frames, rate))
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
        o->setProperty ("lanes", juce::var (juce::Array<juce::var> {
            lane (stem + "-wet", "wet", "Cushion" + n + " (wet)", wetFile),
            lane (stem + "-dry", "input", "Cushion" + n + " input (dry)", dryFile) }));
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
        o->setProperty ("state", juce::var (st));
        juce::var json (o);
        if (! addOn.replaceWithText (juce::JSON::toString (json))) return error ("could not write " + addOn.getFullPathName());
        return json;
    }

private:
    struct Waiting { vane::keepcall::Call call; juce::uint32 since = 0; };

    void timerCallback() override
    {
        if (! ring.ready()) return;
        for (const auto& c : calls.fresh()) waiting.push_back ({ c, juce::Time::getMillisecondCounter() });
        for (auto it = waiting.begin(); it != waiting.end();)
            it = answer (*it) ? waiting.erase (it) : std::next (it);
    }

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
        if (silent (cut->dry) && silent (cut->wet)) return true;   // Cushion heard nothing then
        const double takeSeconds = (double) (end - start) / rate;
        auto done = onAnswered;
        std::thread ([c, cut, rate, takeSeconds, s, done] {
            juce::var json;
            const auto heard = whoItHeard (c, *cut, rate, takeSeconds);
            if (c.groupId.isEmpty() && heard.compared && heard.who.isEmpty())
                json = skipped ("Cushion didn't hear this take's sound");   // a Cushion on another track
            else
                json = writeAnswer (c, *cut, rate, takeSeconds, s, heard.who);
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

    TakeRing& ring;
    std::function<Sound()> sound;
    vane::keepanswer::CallWatcher calls;
    std::vector<Waiting> waiting;
};
} // namespace cushion
