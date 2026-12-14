#pragma once
// Cushion answers Keep: when another piece keeps a take (Vane's Keep, for now), it leaves a keep call in the suite
// library folder (Source/Takes/KeepCall.h). Cushion looks for calls ten times a second, cuts the same stretch of
// time out of its memory (Source/TakeRing.h) and adds two audio lanes to that take, beside take.json:
//
//   cushion-wet.wav   what Cushion played: the sound as heard, after the room (role "wet")
//   cushion-dry.wav   what came into Cushion: the sound as played into it (role "input")
//   lanes/cushion.json   the add-on that lists them, with the preset and settings in force
//
// A reverb keeps sounding after the playing stops, so the wet side runs on past the take's end by the room's tail
// (Cushion waits until it has heard it, at most 15 s). A take from before Cushion's memory reaches is left alone;
// one that starts earlier than it reaches starts late, and the add-on says by how much. A stretch where Cushion
// heard nothing at all is left alone too. Several Cushions answer one call each: the second writes
// cushion-2-wet.wav and lanes/cushion-2.json, and so on.
//
// Message thread (a Timer); the files are written on a background thread.
#include "TakeRing.h"
#include "../../Source/Takes/KeepCall.h"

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
    struct Sound { juce::String preset; bool edited = false; juce::var settings; double tailSeconds = 2.0; };
    // ring: the processor's memory; sound: what Cushion is set to now (the message thread asks it when answering)
    KeepAnswer (TakeRing& r, std::function<Sound()> s) : ring (r), sound (std::move (s))
    {
        // calls left before this Cushion started aren't for it
        for (const auto& c : vane::keepcall::recent()) seen.insert (c.id);
        startTimerHz (10);
    }
    ~KeepAnswer() override { stopTimer(); }

    // (the check) one look for calls, now; and what each answer came to, as it is written
    void lookNow() { timerCallback(); }
    std::function<void (const juce::var&)> onAnswered;

    // The lanes Cushion adds for `c` from `cut`: the files written into the take folder and the add-on describing
    // them. Returns the add-on (with "error" when something couldn't be written). Any thread.
    static juce::var writeAnswer (const vane::keepcall::Call& c, const TakeRing::Cut& cut, double rate, double takeSeconds, const Sound& s)
    {
        auto lanesDir = c.take.getChildFile ("lanes");
        if (! lanesDir.createDirectory()) return error ("could not make " + lanesDir.getFullPathName());
        // Several Cushions may answer the same call at once, in this process or others: each takes its name under a
        // lock across processes and holds it with an empty add-on until its own is written.
        juce::File addOn;
        {
            juce::InterProcessLock lock ("enkerli-take-lanes");
            juce::InterProcessLock::ScopedLockType hold (lock);
            addOn = vane::keepcall::freeName (lanesDir, "cushion", ".json");
            if (! addOn.replaceWithText ("{}")) return error ("could not write " + addOn.getFullPathName());
        }
        const auto stem = addOn.getFileNameWithoutExtension();   // cushion, cushion-2...
        const auto wetFile = c.take.getChildFile (stem + "-wet.wav"), dryFile = c.take.getChildFile (stem + "-dry.wav");
        if (! writeWav (wetFile, cut.wet, cut.frames, rate) || ! writeWav (dryFile, cut.dry, cut.frames, rate))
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
        for (const auto& c : vane::keepcall::recent())
            if (seen.insert (c.id).second) waiting.push_back ({ c, juce::Time::getMillisecondCounter() });
        for (auto it = waiting.begin(); it != waiting.end();)
            it = answer (*it) ? waiting.erase (it) : std::next (it);
    }

    // true when done with the call (answered, or nothing to answer with); false to look again later
    bool answer (const Waiting& w)
    {
        const auto& c = w.call;
        const double rate = ring.rate();
        int64_t end = 0, start = 0;
        if (! ring.positionAt (c.end, end)) return true;   // over before the memory reaches
        if (! ring.positionAt (c.start, start)) start = end - (int64_t) ((double) (c.end - c.start) * rate / 1.0e9);
        const auto s = sound();
        const int64_t tailEnd = end + (int64_t) (juce::jlimit (0.25, 8.0, s.tailSeconds) * rate);
        const bool timeUp = juce::Time::getMillisecondCounter() - w.since > 15000;
        if (ring.written() < tailEnd && ! timeUp) return false;   // the room is still sounding: wait for its tail
        auto cut = std::make_shared<TakeRing::Cut>();
        if (! ring.cut (start, tailEnd, *cut)) return true;
        if (silent (cut->dry) && silent (cut->wet)) return true;   // Cushion heard nothing then
        const double takeSeconds = (double) (end - start) / rate;
        auto done = onAnswered;
        std::thread ([c, cut, rate, takeSeconds, s, done] {
            auto json = writeAnswer (c, *cut, rate, takeSeconds, s);
            if (done) juce::MessageManager::callAsync ([done, json] { done (json); });
        }).detach();
        return true;
    }

    static bool silent (const std::vector<int16_t>& v)
    {
        for (auto x : v) if (std::abs ((int) x) > 3) return false;   // (-80 dB)
        return true;
    }
    static double round3 (double x) { return std::round (x * 1000.0) / 1000.0; }
    static juce::var error (const juce::String& why) { auto* o = new juce::DynamicObject(); o->setProperty ("error", why); return juce::var (o); }

    static bool writeWav (const juce::File& f, const std::vector<int16_t>& v, int frames, double rate)
    {
        juce::AudioBuffer<float> buf (2, frames);
        for (int i = 0; i < frames; ++i)
        {
            buf.setSample (0, i, v[(size_t) i * 2] / 32767.0f);
            buf.setSample (1, i, v[(size_t) i * 2 + 1] / 32767.0f);
        }
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        if (os == nullptr) return false;
        auto* w = wav.createWriterFor (os.get(), rate, 2, 16, {}, 0);
        if (w == nullptr) return false;
        os.release();
        std::unique_ptr<juce::AudioFormatWriter> wr (w);
        return wr->writeFromAudioSampleBuffer (buf, 0, frames);
    }

    TakeRing& ring;
    std::function<Sound()> sound;
    std::set<juce::String> seen;
    std::vector<Waiting> waiting;
};
} // namespace cushion
