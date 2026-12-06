// cushion-hostcheck: loads the built plugin as a host would (VST3 or LV2) and checks that it works.
//   cushion-hostcheck <path to Cushion.vst3 or Cushion.lv2>
// Checks:
//   - it loads, and its parameters' names are plain ASCII (Vane's rule)
//   - an impulse at full mix: a finite tail, which dies (the last 0.25 s at least 40 dB under the first)
//   - mix 0 at OUTPUT 0 dB passes the input untouched; at OUTPUT -6 dB, the input at -6 dB
//   - the state saved and restored brings the parameters back (VST3; in LV2 the host keeps them)
//   - ENGINE: an impulse response plays (a tail), and switching between the live reverb and an IR while a
//     chord plays adds no click (above 4 kHz, against the chord held in either engine)
//   - mono in, stereo out works (where the host offers that layout)
//   - the panel opens (where there is a display)
#include <juce_audio_processors/juce_audio_processors.h>
#include "Analysis.h"

#include <cstdio>

namespace
{
int fails = 0;
void check (bool ok, const juce::String& what)
{
    std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok) ++fails;
}

juce::AudioProcessorParameter* param (juce::AudioPluginInstance& p, const juce::String& name)
{
    for (auto* q : p.getParameters())
        if (q->getName (64) == name) return q;
    return nullptr;
}

// renders `seconds` of an impulse (or of the given signal), in 512-sample blocks
juce::AudioBuffer<float> render (juce::AudioPluginInstance& p, double fs, double seconds, int inChannels,
                                 const std::function<float (int)>& signal)
{
    const int n = (int) (seconds * fs), block = 512;
    const int ch = juce::jmax (inChannels, p.getTotalNumOutputChannels());
    juce::AudioBuffer<float> out (2, n), buf (ch, block);
    juce::MidiBuffer midi;
    for (int s = 0; s < n; s += block)
    {
        const int k = juce::jmin (block, n - s);
        buf.setSize (ch, k, false, false, true);
        buf.clear();
        for (int c = 0; c < inChannels; ++c)
            for (int i = 0; i < k; ++i) buf.setSample (c, i, signal (s + i));
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c)
            out.copyFrom (c, s, buf, juce::jmin (c, p.getTotalNumOutputChannels() - 1), 0, k);
    }
    return out;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2) { std::printf ("usage: cushion-hostcheck <Cushion.vst3 | Cushion.lv2>\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI gui;   // (VST3 hosting wants a message manager; no window is opened)
    juce::AudioPluginFormatManager formats;
#if __has_include(<juce_audio_processors/format/juce_AudioPluginFormatManagerHelpers.h>)
    juce::addDefaultFormatsToManager (formats);   // (JUCE's develop branch, 2026: the old call is deleted)
#else
    formats.addDefaultFormats();                  // (the JUCE 8.0.13 release, which CI fetches)
#endif
    const juce::String path = juce::File (argv[1]).getFullPathName();

    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* f : formats.getFormats())
        if (f->fileMightContainThisPluginType (path)) f->findAllTypesForFile (found, path);
    if (found.isEmpty()) { std::printf ("FAIL no plugin found in %s\n", path.toRawUTF8()); return 1; }
    const auto desc = *found[0];
    std::printf ("%s %s (%s)\n", desc.pluginFormatName.toRawUTF8(), desc.name.toRawUTF8(), desc.version.toRawUTF8());

    const double fs = 48000;
    juce::String err;
    auto p = formats.createPluginInstance (desc, fs, 512, err);
    check (p != nullptr, "loads" + (err.isEmpty() ? juce::String() : ": " + err));
    if (! p) return 1;

    // the parameters
    bool ascii = true;
    juce::StringArray names;
    for (auto* q : p->getParameters())
    {
        const auto nm = q->getName (64), label = q->getLabel();
        names.add (nm);
        for (auto c : nm + label) ascii = ascii && (juce::juce_wchar) c < 128;
    }
    std::printf ("     parameters: %s\n", names.joinIntoString (", ").toRawUTF8());
    check (names.size() >= 15 && ascii, "15 parameters, ASCII names and labels");
    auto* mix = param (*p, "Mix");
    auto* decay = param (*p, "Decay");
    auto* output = param (*p, "Output");
    check (mix != nullptr && decay != nullptr && output != nullptr, "Mix, Decay and Output found by name");
    if (! mix || ! decay || ! output) return 1;
    auto* outputRanged = dynamic_cast<juce::RangedAudioParameter*> (output);
    auto setOutputDb = [&] (float db)
    {
        // (a hosted parameter: its range isn't known here, but its text is: -12 .. +12 dB)
        output->setValueNotifyingHost (outputRanged != nullptr ? outputRanged->convertTo0to1 (db) : (db + 12.0f) / 24.0f);
    };

    p->setPlayConfigDetails (2, 2, fs, 512);
    p->prepareToPlay (fs, 512);

    // an impulse, full mix
    mix->setValueNotifyingHost (1.0f);
    auto h = render (*p, fs, 3.0, 2, [] (int i) { return i == 0 ? 1.0f : 0.0f; });
    double head = 0, tail = 0;
    bool finite = true;
    for (int i = 0; i < h.getNumSamples(); ++i)
    {
        const float v = h.getSample (0, i);
        finite = finite && std::isfinite (v);
        if (i < (int) (0.25 * fs)) head += v * v;
        if (i >= h.getNumSamples() - (int) (0.25 * fs)) tail += v * v;
    }
    const double db = 10 * std::log10 (juce::jmax (tail, 1e-30) / juce::jmax (head, 1e-30));
    check (finite && head > 1e-6 && db < -40, "an impulse at full mix: a tail, finite, the last 0.25 s at "
                                               + juce::String (db, 1) + " dB of the first");
    double lr = 0, ll = 0, rr = 0;
    for (int i = (int) (0.1 * fs); i < (int) (0.6 * fs); ++i)
    {
        const double a = h.getSample (0, i), b = h.getSample (1, i);
        lr += a * b; ll += a * a; rr += b * b;
    }
    check (ll > 0 && rr > 0 && lr / std::sqrt (ll * rr) < 0.5, "a stereo tail (L/R correlation "
                                                                + juce::String (lr / std::sqrt (ll * rr), 2) + ")");

    // mix 0 at OUTPUT 0 dB: the input untouched (after the mix has glided down); at -6 dB, the input at -6 dB
    mix->setValueNotifyingHost (0.0f);
    setOutputDb (0.0f);
    render (*p, fs, 3.0, 2, [] (int) { return 0.0f; });
    auto dry = render (*p, fs, 0.1, 2, [] (int i) { return (float) ((i * 7919) % 101) / 50.0f - 1.0f; });
    bool same = true;
    for (int i = 0; i < dry.getNumSamples(); ++i)
        same = same && dry.getSample (0, i) == (float) ((i * 7919) % 101) / 50.0f - 1.0f;
    check (same, "mix 0 at Output 0 dB passes the input untouched (Output reads " + output->getCurrentValueAsText() + ")");
    setOutputDb (-6.0f);
    render (*p, fs, 0.5, 2, [] (int) { return 0.0f; });
    auto quiet = render (*p, fs, 0.1, 2, [] (int i) { return (float) ((i * 7919) % 101) / 50.0f - 1.0f; });
    double worst = 0;
    const double g = std::pow (10.0, -6.0 / 20.0);
    for (int i = 0; i < quiet.getNumSamples(); ++i)
        worst = juce::jmax (worst, std::abs (quiet.getSample (0, i) - g * ((double) ((i * 7919) % 101) / 50.0 - 1.0)));
    check (worst < 1e-3, "mix 0 at Output -6 dB: the input at -6 dB (worst error " + juce::String (worst, 6) + ")");
    setOutputDb (1.5f);

    // the state (VST3 only: in LV2 the host owns the control ports, keeps their values and writes them into
    // the plugin every cycle, so restoring parameters is the host's job, not the plugin's)
    if (desc.pluginFormatName == "LV2")
        std::printf ("     (LV2: parameters are the host's control ports; the state round trip is not checked)\n");
    else
    {
        decay->setValueNotifyingHost (0.8f);
        const float saved = decay->getValue();
        juce::MemoryBlock state;
        p->getStateInformation (state);
        decay->setValueNotifyingHost (0.1f);
        p->setStateInformation (state.getData(), (int) state.getSize());
        check (std::fabs (decay->getValue() - saved) < 1e-4f, "the state saved and restored: Decay back to "
                                                              + decay->getCurrentValueAsText());
    }

    // ENGINE: an impulse response, and the switch to it and back
    if (auto* engine = param (*p, "Engine"))
    {
        const float live = 0.0f, ir = 1.0f / (float) (engine->getNumSteps() - 1);   // (choice 1: Cushion as a fixed IR)
        auto chord = [fs] (int i) {
            const double t = i / fs;
            return (float) (0.25 * std::sin (2 * 3.14159265358979 * 110.0 * t) + 0.2 * std::sin (2 * 3.14159265358979 * 165.0 * t));
        };
        mix->setValueNotifyingHost (0.5f);
        engine->setValueNotifyingHost (ir);
        // (the IR is rendered on the plugin's own thread: give it time in the real world, not only in samples)
        for (int i = 0; i < 100; ++i) { render (*p, fs, 0.05, 2, [] (int) { return 0.0f; }); juce::Thread::sleep (40); }
        mix->setValueNotifyingHost (1.0f);
        render (*p, fs, 0.5, 2, [] (int) { return 0.0f; });
        auto hi = render (*p, fs, 3.0, 2, [] (int i) { return i == 0 ? 1.0f : 0.0f; });
        double e0 = 0, e1 = 0;   // the first 0.25 s, the last
        const int quarter = (int) (0.25 * fs);
        for (int i = 0; i < hi.getNumSamples(); ++i)
        {
            const double v = hi.getSample (0, i);
            if (i < quarter) e0 += v * v;
            if (i >= hi.getNumSamples() - quarter) e1 += v * v;
        }
        check (e0 > 1e-6 && 10 * std::log10 (juce::jmax (e1, 1e-30) / e0) < -40, "IR mode: an impulse gives the IR's tail");

        mix->setValueNotifyingHost (0.5f);
        auto peak = [&] (float first, float second) {
            engine->setValueNotifyingHost (first);
            render (*p, fs, 1.0, 2, chord);
            auto y = render (*p, fs, 3.0, 2, [&] (int i) {
                if (i == (int) (1.0 * fs)) engine->setValueNotifyingHost (second);
                if (i == (int) (2.0 * fs)) engine->setValueNotifyingHost (first);
                return chord ((int) fs + i);
            });
            std::vector<float> l (y.getReadPointer (0), y.getReadPointer (0) + y.getNumSamples());
            return cushion::analysis::clickPeakDb (l, fs, (size_t) (0.1 * fs));
        };
        const double heldLive = peak (live, live), heldIr = peak (ir, ir), switching = peak (live, ir);
        check (switching <= juce::jmax (juce::jmax (heldLive, heldIr) + 6.0, -75.0),
               "switching live to IR and back under a chord: " + juce::String (switching, 1) + " dB above 4 kHz (held: "
               + juce::String (heldLive, 1) + " live, " + juce::String (heldIr, 1) + " IR)");
        // what each engine costs (reported, not checked: machines differ)
        for (float which : { live, ir })
        {
            engine->setValueNotifyingHost (which);
            render (*p, fs, 0.5, 2, chord);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            render (*p, fs, 10.0, 2, chord);
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            std::printf ("     %s: 10 s of stereo in %.0f ms (%.1f%% of one core)\n", which > 0 ? "IR mode" : "live",
                         ms, ms / 100.0);
        }
        engine->setValueNotifyingHost (live);
    }
    else
        check (false, "an Engine parameter");

    // mono in, stereo out
    p->releaseResources();
    juce::AudioProcessor::BusesLayout mono;
    mono.inputBuses.add (juce::AudioChannelSet::mono());
    mono.outputBuses.add (juce::AudioChannelSet::stereo());
    if (p->setBusesLayout (mono))
    {
        p->prepareToPlay (fs, 512);
        mix->setValueNotifyingHost (1.0f);
        auto m = render (*p, fs, 1.0, 1, [] (int i) { return i == 0 ? 1.0f : 0.0f; });
        double eL = 0, eR = 0;
        for (int i = 0; i < m.getNumSamples(); ++i) { eL += m.getSample (0, i) * m.getSample (0, i); eR += m.getSample (1, i) * m.getSample (1, i); }
        check (eL > 1e-6 && eR > 1e-6, "mono in, stereo out: both sides carry the tail");
    }
    else
        std::printf ("     (the host format offers no mono-in layout here; not checked)\n");

    // the panel, where there is a display (CI runs this under xvfb-run). Not for LV2: JUCE's LV2 *host* stops
    // with an X error (BadAtom in X_ChangeProperty) before the plugin's own UI code runs, on Xvfb at least. The
    // same LV2 panel opens in jalv, a real LV2 host (README, "The panel").
    const bool display = juce::SystemStats::getEnvironmentVariable ("DISPLAY", {}).isNotEmpty()
                         || ! juce::SystemStats::getOperatingSystemName().startsWithIgnoreCase ("Linux");
    if (desc.pluginFormatName == "LV2")
        std::printf ("     (LV2: the panel is not opened by JUCE's LV2 host; check it in jalv)\n");
    else if (display)
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditorAndMakeActive());
        const bool shown = ed != nullptr && ed->getWidth() >= 600 && ed->getHeight() >= 300;
        check (shown, "the panel opens (" + (ed ? juce::String (ed->getWidth()) + " x " + juce::String (ed->getHeight()) : juce::String ("none")) + ")");
        if (ed) p->editorBeingDeleted (ed.get());
    }
    else
        std::printf ("     (no display: the panel is not opened; run under xvfb-run to check it)\n");

    p->releaseResources();
    std::printf (fails ? "cushion-hostcheck: %d failures\n" : "cushion-hostcheck: ok\n", fails);
    return fails != 0;
}
