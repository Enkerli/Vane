#pragma once
// What every piece that answers a keep call shares (Cushion, Vane, Frankensax): finding new calls, reserving an
// add-on's name in the take folder under a lock shared by every process, writing a sound, the add-on's `member`
// block, and the sounds already in a take (its main lane and members' stems), which an effect compares its own
// input with to say which one it heard (Cushion/Source/Follows.h). LIBRARY_SPEC §8.1 and §8.5.
//
// Message thread, or the background thread that writes an answer; never the audio thread.
#include "KeepCall.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <set>
#include <vector>

namespace vane::keepanswer
{
/** The calls not yet seen. Calls left before the piece started aren't for it. */
class CallWatcher
{
public:
    CallWatcher() { for (const auto& c : keepcall::recent()) seen.insert (c.id); }
    std::vector<keepcall::Call> fresh()
    {
        std::vector<keepcall::Call> out;
        for (const auto& c : keepcall::recent())
            if (seen.insert (c.id).second) out.push_back (c);
        return out;
    }
private:
    std::set<juce::String> seen;
};

/** Takes "lanes/<stem>.json" (else <stem>-2, -3...) in the take folder and holds it with an empty add-on, under a
 *  lock across processes, so pieces answering at once never share a name. An empty File when it can't. */
inline juce::File reserveAddOn (const juce::File& take, const juce::String& stem, juce::String& error)
{
    const auto lanesDir = take.getChildFile ("lanes");
    if (! lanesDir.createDirectory()) { error = "could not make " + lanesDir.getFullPathName(); return {}; }
    juce::InterProcessLock lock ("enkerli-take-lanes");
    juce::InterProcessLock::ScopedLockType hold (lock);
    const auto f = keepcall::freeName (lanesDir, stem, ".json");
    if (! f.replaceWithText ("{}")) { error = "could not write " + f.getFullPathName(); return {}; }
    return f;
}

/** Interleaved stereo 16-bit samples written as a WAV. */
inline bool writeWav (const juce::File& f, const std::vector<int16_t>& v, int frames, double rate)
{
    juce::AudioBuffer<float> buf (2, juce::jmax (1, frames));
    buf.clear();
    for (int i = 0; i < frames; ++i)
    {
        buf.setSample (0, i, v[(size_t) i * 2] / 32767.0f);
        buf.setSample (1, i, v[(size_t) i * 2 + 1] / 32767.0f);
    }
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
    if (os == nullptr) return false;
    auto* w = wav.createWriterFor (os.get(), rate, 2, 16, {}, 0);
    if (w == nullptr) return false;
    os.release();
    std::unique_ptr<juce::AudioFormatWriter> wr (w);
    return wr->writeFromAudioSampleBuffer (buf, 0, frames);
}

/** A WAV read as interleaved stereo 16-bit (a mono file on both sides). False when it can't be read. */
inline bool readWav (const juce::File& f, std::vector<int16_t>& out, double& rate, double maxSeconds = 130.0)
{
    if (! f.existsAsFile()) return false;
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::AudioFormatReader> r (fmt.createReaderFor (f.createInputStream().release(), true));
    if (r == nullptr || r->sampleRate <= 0) return false;
    rate = r->sampleRate;
    const int frames = (int) juce::jmin ((juce::int64) (maxSeconds * rate), r->lengthInSamples);
    juce::AudioBuffer<float> b (2, juce::jmax (1, frames));
    b.clear();
    r->read (&b, 0, frames, 0, true, true);
    out.resize ((size_t) frames * 2);
    const int right = r->numChannels > 1 ? 1 : 0;
    for (int i = 0; i < frames; ++i)
    {
        out[(size_t) i * 2]     = (int16_t) juce::jlimit (-32767.0f, 32767.0f, b.getSample (0, i) * 32767.0f);
        out[(size_t) i * 2 + 1] = (int16_t) juce::jlimit (-32767.0f, 32767.0f, b.getSample (right, i) * 32767.0f);
    }
    return true;
}

/** A sound already in a take: its main lane, or a member's stem. */
struct Heard
{
    juce::String who;     // the member's label ("Tenor", "Frankensax 2"), or the piece that kept the take
    juce::File file;
    double start = 0;     // seconds after the take's start
};

/** The take's own sound and the stems members have added so far (each add-on's audio lanes of role "stem" or "main"). */
inline std::vector<Heard> soundsIn (const juce::File& take)
{
    std::vector<Heard> out;
    // the manifest: an mtilt-take's lanes, else a vane-take's one sound
    auto manifest = take.getChildFile ("take.json");
    if (! manifest.existsAsFile()) manifest = take.getChildFile (take.getFileName() + ".json");
    const auto m = juce::JSON::parse (manifest);
    const juce::String piece = m.getProperty ("piece", m.getProperty ("product", "the take")).toString();
    bool found = false;
    if (const auto* lanes = m.getProperty ("lanes", {}).getArray())
        for (const auto& l : *lanes)
            if (l.getProperty ("kind", "") == "audio" && l.getProperty ("role", "") == "main" && l.getProperty ("file", "").toString().isNotEmpty())
            {
                // who played it: the lane's name ("Alto (sound)" → "Alto"), else the take's title, else its piece
                auto who = l.getProperty ("name", "").toString().upToLastOccurrenceOf (" (sound)", false, false).trim();
                if (who.isEmpty()) who = m.getProperty ("title", piece).toString();
                out.push_back ({ who, take.getChildFile (l.getProperty ("file", "").toString()), (double) l.getProperty ("start", 0.0) });
                found = true;
            }
    if (! found)
        for (const auto& name : { take.getFileName() + ".wav", juce::String ("take.wav") })
            if (take.getChildFile (name).existsAsFile()) { out.push_back ({ piece, take.getChildFile (name), 0.0 }); break; }
    // members' stems
    for (const auto& f : take.getChildFile ("lanes").findChildFiles (juce::File::findFiles, false, "*.json"))
    {
        const auto a = juce::JSON::parse (f);
        const auto who = a.getProperty ("member", {}).getProperty ("label", a.getProperty ("piece", f.getFileNameWithoutExtension())).toString();
        if (const auto* lanes = a.getProperty ("lanes", {}).getArray())
            for (const auto& l : *lanes)
            {
                const auto role = l.getProperty ("role", "").toString();
                if (l.getProperty ("kind", "") == "audio" && (role == "stem" || role == "main") && l.getProperty ("file", "").toString().isNotEmpty())
                    out.push_back ({ who, take.getChildFile (l.getProperty ("file", "").toString()), (double) l.getProperty ("start", 0.0) });
            }
    }
    return out;
}

/** The add-on's `member` block: who answered, in which group, and (an effect) whose sound it heard. */
inline juce::var member (const juce::String& label, const juce::String& group, const juce::String& follows,
                         const juce::String& trackName = {}, const juce::String& trackColour = {})
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("label", label);
    if (trackName.isNotEmpty())
    {
        auto* t = new juce::DynamicObject();
        t->setProperty ("name", trackName);
        if (trackColour.isNotEmpty()) t->setProperty ("color", trackColour);
        o->setProperty ("track", juce::var (t));
    }
    o->setProperty ("group", group.trim().isEmpty() ? juce::var() : juce::var (group.trim()));
    o->setProperty ("follows", follows.isEmpty() ? juce::var() : juce::var (follows));
    return juce::var (o);
}

/** "Cushion", "Cushion 2"... from an add-on's stem ("cushion", "cushion-2"). */
inline juce::String numberedLabel (const juce::String& piece, const juce::String& stem)
{
    const auto n = stem.fromLastOccurrenceOf ("-", false, false);
    return n.containsOnly ("0123456789") && n.isNotEmpty() && stem.contains ("-") ? piece + " " + n : piece;
}
} // namespace vane::keepanswer
