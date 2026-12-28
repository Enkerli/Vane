// cushion-keepcheck: Cushion answers another piece's Keep, the plugin's own code driven directly (no host), with the
// suite library and the take in a temporary folder of their own (the user's are never touched).
//   cushion-keepcheck
// Plays four seconds through Cushion in real time (the shared clock has to move with the samples), leaves a keep
// call for the second second, as Vane's Keep does, and checks what Cushion adds to the take: its wet and dry sound,
// the same stretch, the wet one running on by the room's tail, and lanes/cushion.json describing them. A second
// Cushion answers the same call beside the first. A call for a time before Cushion's memory is left alone.
// Then the groups and what Cushion heard (LIBRARY_SPEC §8.5): a group's call gets the sound of the Cushion in that
// group only; a call with no group whose take has its own sound gets Cushion's sound only when Cushion heard it.
// Then MIDI (2026-12-28): the notes and the suite's chord SysEx sent to Cushion go into its answer, as a MIDI file and
// a chords lane, unless the instrument it heard kept those notes already; and Keep at Cushion: the last phrase, as the
// group's take, which another Cushion in the group answers, and its library item once the answers close.
#include "CushionProcessor.h"
#include "../../Source/SuiteChords.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace
{
int fails = 0;
void check (bool ok, const juce::String& what)
{
    std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok) ++fails;
}

constexpr double kRate = 48000;
constexpr int kBlock = 480;   // 10 ms

float toneAt (int64_t sample) { return 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * (double) sample / kRate); }
// a rhythm of notes: which blocks sound in the later checks
bool restAt (int blk) { return (blk / 7) % 3 == 0 || (blk / 23) % 4 == 1; }

// MIDI for the first Cushion (when on): a note every 20 blocks (held 10), and the suite's chord message every 50
// blocks, Cmaj7 and F7 in turn, each naming the next, as GloriArp sends them
CushionProcessor* midiTo = nullptr;
bool midiOn = true;   // (Keep at Cushion: notes only in the phrase)
// how the chords travel: the suite's SysEx (as above); held as notes on channel 16; or (a host that drops SysEx)
// through the suite library folder, which the check writes as GloriArp's worker would
enum class Route { sysex, channel16, folder };
Route route = Route::sysex;
juce::MidiBuffer midiFor (int64_t sample)
{
    juce::MidiBuffer m;
    if (! midiOn) return m;
    const int64_t blk = sample / kBlock;
    if (blk % 20 == 0) m.addEvent (juce::MidiMessage::noteOn (1, 60 + (int) (blk / 20) % 12, (juce::uint8) 100), 3);
    if (blk % 20 == 10) m.addEvent (juce::MidiMessage::noteOff (1, 60 + (int) (blk / 20) % 12), 3);
    if (blk % 50 == 0 && route == Route::channel16)
    {
        const bool c = (blk / 50) % 2 == 0;
        static const int cmaj7[] { 48, 52, 55, 59 }, f7[] { 53, 57, 60, 63 };
        for (int n : (c ? f7 : cmaj7)) m.addEvent (juce::MidiMessage::noteOff (16, n), 1);
        for (int n : (c ? cmaj7 : f7)) m.addEvent (juce::MidiMessage::noteOn (16, n, (juce::uint8) 64), 2);
    }
    if (blk % 50 == 0 && route == Route::sysex)
    {
        const bool c = (blk / 50) % 2 == 0;
        const std::string json = std::string ("{\"protocol\":\"enkerli-suite\",\"v\":1,\"id\":\"check-chord\",\"from\":\"gloriarp\",\"to\":\"*\",")
                               + "\"sentAt\":\"2026-12-28T00:00:00Z\",\"type\":\"chord\",\"body\":{\"symbol\":\"" + (c ? "Cmaj7" : "F7")
                               + "\",\"pcs\":" + (c ? "2193" : "553") + ",\"next\":\"" + (c ? "F7" : "Cmaj7") + "\"}}";
        for (const auto& f : cushion::SuiteFrames::encode (json, (int) (blk % 1000), 64))
            m.addEvent (f.data(), (int) f.size(), 0);
    }
    return m;
}

// one block of a 220 Hz tone (silence when quiet) through both Cushions; returns the clock at the block's start
int64_t play (std::vector<CushionProcessor*>& ps, int64_t& sample, bool quiet)
{
    const int64_t now = enkerli::steadyNanos();
    for (auto* p : ps)
    {
        juce::AudioBuffer<float> b (2, kBlock);
        juce::MidiBuffer m = p == midiTo ? midiFor (sample) : juce::MidiBuffer();
        for (int i = 0; i < kBlock; ++i)
        {
            const float v = quiet ? 0.0f : toneAt (sample + i);
            b.setSample (0, i, v); b.setSample (1, i, v);
        }
        p->processBlock (b, m);
    }
    sample += kBlock;
    return now;
}

std::unique_ptr<juce::AudioFormatReader> wav (const juce::File& f)
{
    if (! f.existsAsFile()) return {};
    juce::WavAudioFormat fmt;
    return std::unique_ptr<juce::AudioFormatReader> (fmt.createReaderFor (f.createInputStream().release(), true));
}
} // namespace

int main()
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI gui;
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("cushion-keepcheck-" + juce::String (juce::Time::currentTimeMillis()));
    const auto lib = root.getChildFile ("Library"), take = root.getChildFile ("Takes/2026-12-13 20-00-00 Dio Smoothie");
    take.createDirectory();
    take.getChildFile ("take.json").replaceWithText ("{\"sound\":\"Dio Smoothie\",\"seconds\":1}");
   #if JUCE_WINDOWS
    _putenv_s ("ENKERLI_LIBRARY_DIR", lib.getFullPathName().toRawUTF8());
   #else
    setenv ("ENKERLI_LIBRARY_DIR", lib.getFullPathName().toRawUTF8(), 1);
   #endif
   #if JUCE_WINDOWS
    _putenv_s ("ENKERLI_TAKES_DIR", root.getChildFile ("Takes").getFullPathName().toRawUTF8());
   #else
    setenv ("ENKERLI_TAKES_DIR", root.getChildFile ("Takes").getFullPathName().toRawUTF8(), 1);
   #endif

    CushionProcessor a, b;
    std::vector<CushionProcessor*> ps { &a, &b };
    for (auto* p : ps) { p->setPlayConfigDetails (2, 2, kRate, kBlock); p->prepareToPlay (kRate, kBlock); }
    // a call from before either Cushion's memory: left alone
    {
        juce::String why;
        vane::keepcall::write (take, 1000, 2000, "check", why);
    }

    // in real time (the shared clock has to move with the samples): the tone plays from 0.5 s to 2.5 s, the call
    // covers 1 s to 2 s and is left at 2.6 s, as Vane's Keep leaves one once its take is written; then the Cushions
    // play on until they have heard the room's tail and answer
    const auto addOn = take.getChildFile ("lanes/cushion.json"), addOn2 = take.getChildFile ("lanes/cushion-2.json");
    int64_t sample = 0, from = 0, to = 0;
    juce::String id, why;
    auto next = std::chrono::steady_clock::now();
    int answeredAt = -1;
    for (int blk = 0; blk < 1500 && answeredAt < 0; ++blk)
    {
        const int64_t at = play (ps, sample, blk < 50 || blk >= 250);
        if (blk == 100) from = at;
        if (blk == 200) to = at;
        if (blk == 260)
        {
            id = vane::keepcall::write (take, from, to, "check", why);
            check (id.isNotEmpty(), "the call is written" + (why.isEmpty() ? juce::String() : " (" + why + ")"));
            check (lib.getChildFile ("calls").findChildFiles (juce::File::findFiles, false, "keep-*.json").size() == 2, "the calls are in the library's calls folder");
        }
        if (blk > 260 && blk % 10 == 0)
        {
            a.keepAnswerForChecks()->lookNow();
            b.keepAnswerForChecks()->lookNow();
        }
        if (addOn.existsAsFile() && addOn2.existsAsFile()) answeredAt = blk;
        next += std::chrono::milliseconds (10);
        std::this_thread::sleep_until (next);
    }
    std::this_thread::sleep_for (std::chrono::milliseconds (300));   // (the files are written on another thread)
    check (answeredAt > 0, "each Cushion adds its own lanes: lanes/cushion.json, lanes/cushion-2.json (at " + juce::String (answeredAt / 100.0, 2) + " s)");

    const auto j = juce::JSON::parse (addOn);
    check (j.getProperty ("format", "") == "mtilt-take-lanes" && j.getProperty ("call", "") == id, "the add-on names its format and the call it answers");
    const auto* lanes = j.getProperty ("lanes", {}).getArray();
    check (lanes != nullptr && lanes->size() == 2
           && (*lanes)[0].getProperty ("role", "") == "wet" && (*lanes)[0].getProperty ("file", "") == take.getFileName() + " cushion-wet.wav"
           && (*lanes)[1].getProperty ("role", "") == "input" && (*lanes)[1].getProperty ("file", "") == take.getFileName() + " cushion-dry.wav",
           "two audio lanes: the wet sound and the input, named after the take");
    check (j.getProperty ("state", {}).getProperty ("preset", "").toString().isNotEmpty()
           && j.getProperty ("state", {}).getProperty ("settings", {}).hasProperty ("mix"), "with the preset and the settings");
    const double tail = j.getProperty ("tailSeconds", 0.0);
    check (tail > 0.2, "the wet sound runs on past the take by the room's tail (" + juce::String (tail, 2) + " s)");

    auto wet = wav (take.getChildFile (take.getFileName() + " cushion-wet.wav")), dry = wav (take.getChildFile (take.getFileName() + " cushion-dry.wav"));
    check (wet != nullptr && dry != nullptr && wet->lengthInSamples == dry->lengthInSamples, "both sounds are written, the same length");
    if (dry != nullptr)
    {
        const double secs = (double) dry->lengthInSamples / kRate;
        check (std::abs (secs - (1.0 + tail)) < 0.05, "the stretch is the second asked for, plus the tail (" + juce::String (secs, 3) + " s)");
        // the dry side is the tone as played: within a block or so of the sample the call started at (block 100)
        juce::AudioBuffer<float> d (2, 4800);
        dry->read (&d, 0, 4800, 0, true, true);
        double best = 0; int lag = 0;
        for (int k = -480; k <= 480; ++k)
        {
            double c = 0;
            for (int i = 600; i < 4200; ++i)
                c += d.getSample (0, i) * 0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * (double) (48000 + i + k) / kRate);
            if (c > best) { best = c; lag = k; }
        }
        check (best > 300 && std::abs (lag) <= 48, "the dry sound is the tone heard then, lined up to within 1 ms by the clock (off by " + juce::String (lag) + " samples)");
    }
    if (wet != nullptr)
    {
        juce::AudioBuffer<float> w (2, (int) wet->lengthInSamples);
        wet->read (&w, 0, w.getNumSamples(), 0, true, true);
        const int stop = (int) (1.5 * kRate);   // the tone stopped 1.5 s into the stretch
        check (w.getRMSLevel (0, stop + 2400, juce::jmin (4800, w.getNumSamples() - stop - 2400)) > 1.0e-4, "the wet sound still rings after the tone stops");
    }
    check (take.getChildFile ("take.json").loadFileAsString() == "{\"sound\":\"Dio Smoothie\",\"seconds\":1}", "take.json is left as it was");

    // ── groups and what each Cushion heard ──
    // Plays a rhythm of notes in real time from now, leaves a call for blocks 50 to 150 of it at block 210, and
    // looks for answers until `until` holds (or 8 s). `before` runs just before the call is left (blk, first sample).
    auto round = [&] (const juce::File& t, const vane::keepcall::Extra& extra, std::function<bool()> until,
                      std::function<void (int64_t)> before = {})
    {
        int64_t f = 0, e = 0, first = 0;
        auto at = std::chrono::steady_clock::now();
        for (int blk = 0; blk < 800; ++blk)
        {
            if (blk == 50) first = sample;
            const int64_t now = play (ps, sample, blk < 20 || blk >= 190 || restAt (blk));
            if (blk == 50) f = now;
            if (blk == 150) e = now;
            if (blk == 210)
            {
                if (before) before (first);
                juce::String w;
                check (vane::keepcall::write (t, f, e, "check", w, extra).isNotEmpty(), "a call is written" + (w.isEmpty() ? juce::String() : " (" + w + ")"));
            }
            if (blk > 210 && blk % 10 == 0) { a.keepAnswerForChecks()->lookNow(); b.keepAnswerForChecks()->lookNow(); }
            if (blk > 210 && until()) break;
            at += std::chrono::milliseconds (10);
            std::this_thread::sleep_until (at);
        }
        std::this_thread::sleep_for (std::chrono::milliseconds (500));
    };
    auto newTake = [&] (const juce::String& name, const juce::String& manifest)
    {
        auto t = root.getChildFile ("Takes/Groups/" + name);
        t.createDirectory();
        t.getChildFile ("take.json").replaceWithText (manifest);
        return t;
    };

    {
        a.setGroup ("Horns"); b.setGroup ("Strings");
        const auto t = newTake ("2026-12-20 10-00-00 Horns", "{\"format\":\"mtilt-take\",\"formatVersion\":1,\"piece\":\"check\",\"when\":\"2026-12-20T15:00:00Z\",\"seconds\":1,\"lanes\":[]}");
        vane::keepcall::Extra x; x.group = "horns "; x.invite = "members";
        round (t, x, [&] { return t.getChildFile ("lanes/cushion.json").existsAsFile(); });
        const auto j = juce::JSON::parse (t.getChildFile ("lanes/cushion.json"));
        check (j.getProperty ("member", {}).getProperty ("group", "") == "Horns", "a group's call: the Cushion in group Horns answers, and says so");
        check (! t.getChildFile ("lanes/cushion-2.json").existsAsFile(), "the Cushion in another group doesn't");
        check (j.getProperty ("member", {}).getProperty ("label", "").toString().startsWith ("Cushion"), "it is labelled Cushion when the host gives no track name");
    }
    {
        a.setGroup ({}); b.setGroup ({});
        // a take whose own sound is another part (a rhythm of its own): neither Cushion heard it
        const auto lanes = juce::String ("{\"format\":\"mtilt-take\",\"formatVersion\":1,\"piece\":\"check\",\"when\":\"2026-12-20T15:00:00Z\",\"seconds\":1,"
                                         "\"lanes\":[{\"id\":\"main\",\"kind\":\"audio\",\"role\":\"main\",\"name\":\"Alto\",\"file\":\"main.wav\"}]}");
        auto writeMain = [] (const juce::File& t, int64_t first, bool same)
        {
            std::vector<int16_t> v ((size_t) 100 * kBlock * 2, 0);
            for (int i = 0; i < 100 * kBlock; ++i)
            {
                const int blk = 50 + i / kBlock;
                const bool quiet = same ? restAt (blk) : (blk / 5) % 2 == 0;   // the same rhythm, or another
                const auto x = (int16_t) (quiet ? 0 : std::lround (toneAt (first + i) * 32767.0f));
                v[(size_t) i * 2] = v[(size_t) i * 2 + 1] = x;
            }
            vane::keepanswer::writeWav (t.getChildFile ("main.wav"), v, 100 * kBlock, kRate);
        };
        const auto other = newTake ("2026-12-20 10-01-00 Other", lanes);
        round (other, {}, [&] { return false; }, [&] (int64_t first) { writeMain (other, first, false); });
        check (! other.getChildFile ("lanes").getChildFile ("cushion.json").existsAsFile(), "a call with no group whose sound Cushion didn't hear: no answer");

        const auto heard = newTake ("2026-12-20 10-02-00 Heard", lanes);
        round (heard, {}, [&] { return heard.getChildFile ("lanes/cushion-2.json").existsAsFile(); },
               [&] (int64_t first) { writeMain (heard, first, true); });
        const auto j = juce::JSON::parse (heard.getChildFile ("lanes/cushion.json"));
        check (heard.getChildFile ("lanes/cushion-2.json").existsAsFile() && j.getProperty ("member", {}).getProperty ("follows", "") == "Alto",
               "the same playing: both answer, and say they follow the Alto (follows: "
               + j.getProperty ("member", {}).getProperty ("follows", "nothing").toString() + ")");
    }

    // ── MIDI: notes and chords in an answer ──
    midiTo = &a;
    {
        a.setGroup ("Keys"); b.setGroup ({});
        const auto t = newTake ("2026-12-28 10-00-00 Keys", "{\"format\":\"mtilt-take\",\"formatVersion\":1,\"piece\":\"check\",\"when\":\"2026-12-28T15:00:00Z\",\"seconds\":1,\"lanes\":[]}");
        vane::keepcall::Extra x; x.group = "Keys"; x.invite = "members";
        round (t, x, [&] { return t.getChildFile ("lanes/cushion.json").existsAsFile(); });
        const auto j = juce::JSON::parse (t.getChildFile ("lanes/cushion.json"));
        juce::StringArray kinds;
        if (const auto* l = j.getProperty ("lanes", {}).getArray()) for (const auto& v : *l) kinds.add (v.getProperty ("kind", "").toString());
        check (kinds.contains ("notes") && kinds.contains ("chords") && kinds.contains ("audio"),
               "the answer holds its sound, the notes it was sent, and a chords lane (" + kinds.joinIntoString (",") + ")");
        const auto midName = j.getProperty ("files", {}).getProperty ("midi", "").toString();
        check (midName == t.getFileName() + " cushion.mid", "its MIDI file is named after the take (" + midName + ")");
        juce::MidiFile mf;
        juce::FileInputStream in (t.getChildFile (midName));
        const bool read = in.openedOk() && mf.readFrom (in);
        check (read && mf.getNumTracks() == 3, "the MIDI file reads, with three tracks (" + juce::String (mf.getNumTracks()) + ")");
        if (read && mf.getNumTracks() == 3)
        {
            int notes = 0, sysex = 0;
            for (const auto* e : *mf.getTrack (1)) { if (e->message.isNoteOn()) ++notes; if (e->message.isSysEx()) ++sysex; }
            juce::StringArray marks;
            double firstMark = -1;
            for (const auto* e : *mf.getTrack (2))
                if (e->message.isTextMetaEvent()) { if (firstMark < 0) firstMark = e->message.getTimeStamp(); marks.add (e->message.getTextFromTextMetaEvent()); }
            bool alternate = marks.size() >= 2;
            for (int i = 1; i < marks.size(); ++i) alternate = alternate && marks[i] != marks[i - 1] && (marks[i] == "Cmaj7" || marks[i] == "F7");
            check (notes == 5, "track 1 holds the five notes played in the stretch (" + juce::String (notes) + ")");
            check (sysex >= 2, "and the suite's SysEx, whole (" + juce::String (sysex) + " frames)");
            check (alternate && marks.size() <= 3 && firstMark == 0.0,
                   "track 2 marks the chord in force at the start, then each change (" + marks.joinIntoString (",") + ")");
        }
        const auto chords = juce::JSON::parse (t.getChildFile ("state/cushion/chords.json"));
        const auto* list = chords.getProperty ("chords", {}).getArray();
        bool fine = list != nullptr && list->size() >= 2 && (double) (*list)[0].getProperty ("at", -1.0) == 0.0;
        if (fine)
            for (int i = 0; i < list->size(); ++i)
                fine = fine && (*list)[i].getProperty ("from", "") == "gloriarp" && (int) (*list)[i].getProperty ("pcs", -1) > 0
                            && (i == 0 || ((*list)[i - 1].getProperty ("next", "") == (*list)[i].getProperty ("symbol", "")
                                           && std::abs ((double) (*list)[i].getProperty ("at", 0.0) - (double) (*list)[i - 1].getProperty ("at", 0.0) - (i == 1 ? 0.0 : 0.5)) < (i == 1 ? 0.5 : 0.02)));
        check (fine, "chords.json: each chord with its time (half a second apart), the next one, and who sent it ("
                     + (list != nullptr ? juce::JSON::toString (chords, true) : juce::String ("none")) + ")");
        const auto j2 = juce::JSON::parse (t.getChildFile ("lanes/cushion-2.json"));
        check (j2.isObject() && ! j2.hasProperty ("files"), "the Cushion with no group answers too, with its sound alone: no MIDI reached it");
    }
    {
        // the take's instrument kept its own notes, and the sound Cushion heard is that instrument's: no notes again
        a.setGroup ({}); b.setGroup ("Elsewhere");
        const auto t = newTake ("2026-12-28 10-01-00 Alto", "{\"format\":\"mtilt-take\",\"formatVersion\":1,\"piece\":\"frankensax\",\"when\":\"2026-12-28T15:01:00Z\",\"seconds\":1,"
                                   "\"lanes\":[{\"id\":\"fs-notes\",\"kind\":\"notes\",\"name\":\"Alto\",\"track\":1},"
                                   "{\"id\":\"fs-out\",\"kind\":\"audio\",\"role\":\"main\",\"name\":\"Alto (sound)\",\"file\":\"main.wav\"}]}");
        round (t, {}, [&] { return t.getChildFile ("lanes/cushion.json").existsAsFile(); }, [&] (int64_t first)
        {
            std::vector<int16_t> v ((size_t) 100 * kBlock * 2, 0);
            for (int i = 0; i < 100 * kBlock; ++i)
            {
                const auto x = (int16_t) (restAt (50 + i / kBlock) ? 0 : std::lround (toneAt (first + i) * 32767.0f));
                v[(size_t) i * 2] = v[(size_t) i * 2 + 1] = x;
            }
            vane::keepanswer::writeWav (t.getChildFile ("main.wav"), v, 100 * kBlock, kRate);
        });
        const auto j = juce::JSON::parse (t.getChildFile ("lanes/cushion.json"));
        juce::StringArray kinds;
        if (const auto* l = j.getProperty ("lanes", {}).getArray()) for (const auto& v : *l) kinds.add (v.getProperty ("kind", "").toString());
        check (j.getProperty ("member", {}).getProperty ("follows", "") == "Alto" && ! kinds.contains ("notes") && kinds.contains ("chords"),
               "behind an instrument that keeps its notes: Cushion adds the chords, not the notes again (" + kinds.joinIntoString (",") + ")");
    }
    // ── Keep at Cushion: the group's take ──
    {
        a.setGroup ("Keys"); b.setGroup ("keys");
        auto* ka = a.keepAnswerForChecks();
        ka->answerWindowSeconds = 3;
        juce::var kept, closed;
        ka->onKept = [&] (const juce::var& v) { if (v.hasProperty ("closed")) closed = v; else kept = v; };
        auto at = std::chrono::steady_clock::now();
        juce::String said;
        for (int blk = 0; blk < 1500 && ! closed.isObject(); ++blk)
        {
            // 2.5 s of quiet, then a 1 s phrase (tone and notes), then quiet; Keep at 3.8 s
            midiOn = blk >= 250 && blk < 350;
            play (ps, sample, blk < 250 || blk >= 350 || restAt (blk));
            if (blk == 380) said = a.keepNow();
            if (blk > 380 && blk % 10 == 0) { ka->lookNow(); b.keepAnswerForChecks()->lookNow(); }
            at += std::chrono::milliseconds (10);
            std::this_thread::sleep_until (at);
        }
        check (said.startsWith ("Keeping the last 1."), "Keep says what it keeps (" + said + ")");
        const juce::File dir (kept.getProperty ("path", "").toString());
        check (dir.isDirectory() && dir.getParentDirectory() == root.getChildFile ("Takes/Groups") && dir.getFileName().endsWith (" Keys"),
               "the group's take is in Takes/Groups, named after the group (" + dir.getFileName() + ")");
        const auto m = juce::JSON::parse (dir.getChildFile (dir.getFileName() + ".json"));
        juce::StringArray kinds;
        if (const auto* l = m.getProperty ("lanes", {}).getArray()) for (const auto& v : *l) kinds.add (v.getProperty ("kind", "").toString() + "/" + v.getProperty ("role", "").toString());
        check (m.getProperty ("piece", "") == "cushion" && m.getProperty ("group", {}).getProperty ("call", "").toString().isNotEmpty(),
               "its manifest: piece cushion, the group, and the call it left");
        check (kinds.contains ("audio/main") && kinds.contains ("audio/wet") && kinds.contains ("notes/") && kinds.contains ("chords/"),
               "its lanes: the sound that came in (main), the room, the notes and the chords (" + kinds.joinIntoString (",") + ")");
        check (std::abs ((double) m.getProperty ("seconds", 0.0) - 1.0) < 0.15, "the take is the phrase played (" + m.getProperty ("seconds", 0).toString() + " s)");
        const auto other = juce::JSON::parse (dir.getChildFile ("lanes/cushion.json"));
        check (other.getProperty ("member", {}).getProperty ("group", "") == "keys" && other.getProperty ("member", {}).getProperty ("follows", "") == "Cushion",
               "the other Cushion in the group answers, and heard the same sound (follows: " + other.getProperty ("member", {}).getProperty ("follows", "nothing").toString() + ")");
        check (! dir.getChildFile ("lanes/cushion-2.json").existsAsFile(), "the Cushion that kept it doesn't answer its own call");
        check (closed.getProperty ("libraryItem", "").toString().startsWith ("group-take-")
               && lib.getChildFile ("items").getChildFile (closed.getProperty ("libraryItem", "").toString()).existsAsFile(),
               "once the answers close, the take's library item (" + closed.getProperty ("libraryItem", closed.getProperty ("libraryError", "none")).toString() + ")");
        const auto item = juce::JSON::parse (lib.getChildFile ("items").getChildFile (closed.getProperty ("libraryItem", "").toString()));
        check (item.getProperty ("facets", {}).getProperty ("members", "") == "cushion,cushion", "the item names its members (" + item.getProperty ("facets", {}).getProperty ("members", "").toString() + ")");
        check (a.keepStatus().contains ("in the library"), "the panel's words say so (" + a.keepStatus() + ")");
    }
    // ── Keep at Cushion with no group: its own take ──
    {
        a.setGroup ({}); b.setGroup ({});
        auto* ka = a.keepAnswerForChecks();
        juce::var kept, closed;
        ka->onKept = [&] (const juce::var& v) { if (v.hasProperty ("closed")) closed = v; else kept = v; };
        auto at = std::chrono::steady_clock::now();
        for (int blk = 0; blk < 1500 && ! closed.isObject(); ++blk)
        {
            midiOn = blk >= 250 && blk < 300;
            play (ps, sample, blk < 250 || blk >= 300);
            if (blk == 330) a.keepNow ("Bridge");
            if (blk > 330 && blk % 10 == 0) { ka->lookNow(); b.keepAnswerForChecks()->lookNow(); }
            at += std::chrono::milliseconds (10);
            std::this_thread::sleep_until (at);
        }
        const juce::File dir (kept.getProperty ("path", "").toString());
        check (dir.getParentDirectory() == root.getChildFile ("Takes/Cushion") && dir.getFileName().endsWith (" Bridge"),
               "with no group, Takes/Cushion, under the title given (" + dir.getFileName() + ")");
        const auto item = juce::JSON::parse (lib.getChildFile ("items").getChildFile (closed.getProperty ("libraryItem", "").toString()));
        check (closed.getProperty ("libraryItem", "").toString().startsWith ("cushion-take-") && item.getProperty ("title", "").toString().startsWith ("Bridge, "),
               "its library item, titled Bridge (" + item.getProperty ("title", "none").toString() + ")");
    }
    // ── Chords around a host that drops SysEx: held on channel 16, or through the suite library folder ──
    for (const Route r : { Route::channel16, Route::folder })
    {
        route = r;
        // past the look-back for the chord in force (30 s), so the earlier scenarios' SysEx chords are out of reach
        midiOn = false;
        for (int i = 0; i < 3200; ++i) play (ps, sample, true);
        const juce::String title = r == Route::channel16 ? "Sixteen" : "Folder";
        auto* ka = a.keepAnswerForChecks();
        juce::var kept, closed;
        ka->onKept = [&] (const juce::var& v) { if (v.hasProperty ("closed")) closed = v; else kept = v; };
        auto at = std::chrono::steady_clock::now();
        const int64_t base = sample / kBlock;   // the phrase's first block: a whole number of 50s on, so the chords fall in it
        const int64_t first = ((base + 49) / 50) * 50 + 250;
        for (int64_t blk = base; blk < base + 2000 && ! closed.isObject(); ++blk)
        {
            const int64_t g = sample / kBlock;
            midiOn = g >= first && g < first + 80;
            const int64_t now = play (ps, sample, ! midiOn);
            if (r == Route::folder && midiOn && g % 50 == 0)
            {
                // GloriArp's worker leaving the chord now (no SysEx reaches Cushion in this host)
                enkerli::suitechords::Chord c;
                const bool maj = (g / 50) % 2 == 0;
                c.from = "gloriarp"; c.instance = "check-sender"; c.symbol = maj ? "Cmaj7" : "F7"; c.next = maj ? "F7" : "Cmaj7";
                c.pcs = maj ? 2193 : 553; c.root = maj ? 0 : 5; c.at = now; c.playing = true;
                std::string why;
                check (enkerli::suitechords::write (c, why), "the sender's chord file is written (" + juce::String (why) + ")");
            }
            if (g % 5 == 0) ka->lookNow();
            if (g == first + 110) a.keepNow (title);
            if (g > first + 110 && g % 10 == 0) b.keepAnswerForChecks()->lookNow();
            at += std::chrono::milliseconds (10);
            std::this_thread::sleep_until (at);
        }
        const juce::File dir (kept.getProperty ("path", "").toString());
        const auto chords = juce::JSON::parse (dir.getChildFile ("state/cushion/chords.json"));
        juce::StringArray names, froms;
        if (const auto* l = chords.getProperty ("chords", {}).getArray())
            for (const auto& c : *l) { names.add (c.getProperty ("symbol", "").toString()); froms.add (c.getProperty ("from", "").toString()); }
        const bool expectFrom = r == Route::channel16 ? froms.size() == 2 && froms[0] == "channel 16" : froms.size() == 2 && froms[0] == "gloriarp";
        check (names.joinIntoString (" ") == ((first / 50) % 2 == 0 ? "Cmaj7 F7" : "F7 Cmaj7") && expectFrom,
               title + ": the take's chords (" + names.joinIntoString (" ") + ", from " + froms.joinIntoString (", ") + ")");
        bool hasChordLane = false;
        if (const auto* l = kept.getProperty ("lanes", {}).getArray())
            for (const auto& v : *l) hasChordLane = hasChordLane || v.getProperty ("kind", "") == "chords";
        check (hasChordLane, title + ": a chords lane in the take");
    }
    route = Route::sysex;
    midiTo = nullptr; midiOn = true;

    for (auto* p : ps) p->releaseResources();
    root.deleteRecursively();
    std::printf (fails ? "cushion-keepcheck: %d failures\n" : "cushion-keepcheck: ok\n", fails);
    return fails != 0;
}
