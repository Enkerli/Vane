// cushion-keepcheck: Cushion answers another piece's Keep, the plugin's own code driven directly (no host), with the
// suite library and the take in a temporary folder of their own (the user's are never touched).
//   cushion-keepcheck
// Plays four seconds through Cushion in real time (the shared clock has to move with the samples), leaves a keep
// call for the second second, as Vane's Keep does, and checks what Cushion adds to the take: its wet and dry sound,
// the same stretch, the wet one running on by the room's tail, and lanes/cushion.json describing them. A second
// Cushion answers the same call beside the first. A call for a time before Cushion's memory is left alone.
// Then the groups and what Cushion heard (LIBRARY_SPEC §8.5): a group's call gets the sound of the Cushion in that
// group only; a call with no group whose take has its own sound gets Cushion's sound only when Cushion heard it.
#include "CushionProcessor.h"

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

// one block of a 220 Hz tone (silence when quiet) through both Cushions; returns the clock at the block's start
int64_t play (std::vector<CushionProcessor*>& ps, int64_t& sample, bool quiet)
{
    const int64_t now = enkerli::steadyNanos();
    for (auto* p : ps)
    {
        juce::AudioBuffer<float> b (2, kBlock);
        juce::MidiBuffer m;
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

    for (auto* p : ps) p->releaseResources();
    root.deleteRecursively();
    std::printf (fails ? "cushion-keepcheck: %d failures\n" : "cushion-keepcheck: ok\n", fails);
    return fails != 0;
}
