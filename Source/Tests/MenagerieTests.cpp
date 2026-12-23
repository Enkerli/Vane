#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "Synth/ReedModel.h"
#include "Synth/MenageriePack.h"

// Menagerie as a sound source (Synth/MenageriePack.h): it is offered with its parameters, every engine it
// offers sounds when a key is played and lets go when the key is up, its pitch follows Vane's (Transpose
// here), morphing and drift change the sound, a change of engine lets the old notes ring out, and a sound
// saved on it comes back on it by name.
class MenagerieTests : public juce::UnitTest
{
public:
    MenagerieTests() : juce::UnitTest ("Menagerie", "Vane") {}

    void runTest() override
    {
        offeredWithItsParameters();
        everyEngineSounds();
        followsVanesPitch();
        morphAndDriftChangeTheSound();
        aNewEngineLetsTheOldRingOut();
        savedOnMenagerieComesBack();
    }

private:
    static constexpr double sr = 48000.0;
    static constexpr int bs = 256;

    static int menagerieIndex() { return vane::reedmodel::names().indexOf ("Menagerie"); }
    static int engineChoice (const char* id)
    {
        const auto& es = vane::menageriepack::engines();
        for (size_t k = 0; k < es.size(); ++k) if (std::strcmp (menagerie::kEngines[es[k]].id, id) == 0) return (int) k;
        return -1;
    }

    static void set (VaneProcessor& p, const char* id, float plain)
    {
        auto* prm = p.apvts.getParameter (id);
        prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
    }

    static std::unique_ptr<VaneProcessor> make (const char* engine = "subtractive", int preset = 1)
    {
        auto p = std::make_unique<VaneProcessor>();
        p->setRateAndBufferSizeDetails (sr, bs);
        p->prepareToPlay (sr, bs);
        set (*p, "waveguideOn", 1.0f);
        set (*p, "waveguideModel", (float) menagerieIndex());
        set (*p, "menagerieEngine", (float) engineChoice (engine));
        set (*p, "menageriePreset", (float) (preset - 1));   // counted from 0
        return p;
    }

    struct Level { float peak = 0, rms = 0; };
    static Level run (VaneProcessor& p, juce::MidiBuffer first, int blocks, std::vector<float>* keep = nullptr)
    {
        juce::AudioBuffer<float> buf (2, bs);
        double sum = 0; float peak = 0; long n = 0;
        for (int b = 0; b < blocks; ++b) {
            buf.clear();
            juce::MidiBuffer m;
            if (b == 0) m.swapWith (first);
            p.processBlock (buf, m);
            for (int i = 0; i < bs; ++i) {
                const float x = buf.getSample (0, i);
                peak = std::max (peak, std::abs (x)); sum += (double) x * x; ++n;
                if (keep) keep->push_back (x);
            }
        }
        return { peak, (float) std::sqrt (sum / std::max (1L, n)) };
    }

    static juce::MidiBuffer one (juce::MidiMessage m) { juce::MidiBuffer b; b.addEvent (m, 0); return b; }

    static double pitchOf (const std::vector<float>& x, double guess)
    {
        double best = 0, bestHz = 0;
        for (double hz = guess * 0.8; hz < guess * 1.25; hz += 0.25) {
            double re = 0, im = 0;
            for (size_t i = 0; i < x.size(); ++i) { const double ph = 2 * juce::MathConstants<double>::pi * hz * (double) i / sr; re += x[i] * std::cos (ph); im += x[i] * std::sin (ph); }
            const double mag = re * re + im * im;
            if (mag > best) { best = mag; bestHz = hz; }
        }
        return bestHz;
    }

    void offeredWithItsParameters()
    {
        beginTest ("Menagerie is a sound source, with its engine, preset, morph and drift as parameters");
        expect (menagerieIndex() >= vane::reedmodel::kFirstExtra);
        expectEquals ((int) vane::menageriepack::engines().size(), 14);
        auto p = std::make_unique<VaneProcessor>();
        for (const char* id : { "menagerieEngine", "menageriePreset", "menagerieMorphTo", "menagerieMorph",
                                "menagerieDrift", "menagerieDriftRate", "menagerieLevel" })
            expect (p->apvts.getParameter (id) != nullptr, id);
        expectEquals (juce::roundToInt (p->apvts.getRawParameterValue ("menagerieEngine")->load()), engineChoice ("fm"));
        expectEquals (vane::reedmodel::defaultIndex(), (int) vane::reedmodel::WindCore);   // new instances still start on WindCore
    }

    void everyEngineSounds()
    {
        beginTest ("every engine offered sounds when a key is played and lets go when it is up");
        for (int e : vane::menageriepack::engines())
        {
            const char* id = menagerie::kEngines[e].id;
            auto p = make (id, 1);
            const auto on = run (*p, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110)), 60);
            expect (on.rms > 1.0e-4f && on.peak < 2.0f, juce::String (id) + " sounds: " + juce::String (on.rms) + ", peak " + juce::String (on.peak));
            run (*p, one (juce::MidiMessage::noteOff (1, 60)), 1);
            run (*p, {}, (int) (12.0 * sr) / bs);
            const auto after = run (*p, {}, 20);
            expect (after.peak < 1.0e-3f, juce::String (id) + " lets go: " + juce::String (after.peak));
        }
    }

    void followsVanesPitch()
    {
        beginTest ("Menagerie plays the pitch Vane asks for (Transpose)");
        for (const char* id : { "subtractive", "additive", "karplus" })
        {
            auto p = make (id, 1);
            set (*p, "transpose", 12.0f);
            std::vector<float> x;
            run (*p, one (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 100)), 4);
            run (*p, {}, 16, &x);
            expectWithinAbsoluteError (pitchOf (x, 440.0), 440.0, 2.0, id);
        }
    }

    void morphAndDriftChangeTheSound()
    {
        beginTest ("morphing toward a second preset, and drift, change the held sound");
        auto render = [this] (float morphTo, float morph, float drift) {
            auto p = make ("subtractive", 1);
            set (*p, "menagerieMorphTo", morphTo);
            set (*p, "menagerieMorph", morph);
            set (*p, "menagerieDrift", drift);
            set (*p, "menagerieDriftRate", 3.0f);
            std::vector<float> x;
            run (*p, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100)), 200, &x);
            return x;
        };
        auto diff = [] (const std::vector<float>& a, const std::vector<float>& b) {
            double d = 0, s = 0;
            for (size_t i = 0; i < a.size(); ++i) { d += (double) (a[i] - b[i]) * (a[i] - b[i]); s += (double) a[i] * a[i]; }
            return std::sqrt (d / std::max (1.0e-12, s));
        };
        const auto plain = render (0, 0, 0), again = render (0, 0, 0);
        expect (diff (plain, again) < 1.0e-6, "the same settings play the same");
        const auto morphed = render (2, 1, 0);
        expect (diff (plain, morphed) > 0.1, "a morph to the second preset changes it: " + juce::String (diff (plain, morphed)));
        const auto noTarget = render (0, 1, 0);
        expect (diff (plain, noTarget) < 1.0e-6, "a morph with no second preset changes nothing");
        const auto drifted = render (0, 0, 1);
        expect (diff (plain, drifted) > 0.01, "drift moves it: " + juce::String (diff (plain, drifted)));
    }

    void aNewEngineLetsTheOldRingOut()
    {
        beginTest ("a new engine takes new notes and lets the old engine's notes ring out");
        auto p = make ("karplus", 1);
        run (*p, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110)), 4);
        run (*p, one (juce::MidiMessage::noteOff (1, 60)), 1);
        set (*p, "menagerieEngine", (float) engineChoice ("subtractive"));
        const auto ring = run (*p, {}, 8);
        expect (ring.rms > 1.0e-4f, "the plucked note rings on: " + juce::String (ring.rms));
        const auto next = run (*p, one (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 110)), 40);
        expect (next.rms > ring.rms, "and the next key plays");
    }

    void savedOnMenagerieComesBack()
    {
        beginTest ("a sound saved on Menagerie comes back on Menagerie, by name");
        auto p = make ("modal", 3);
        set (*p, "menagerieDrift", 0.4f);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        auto q = std::make_unique<VaneProcessor>();
        q->setStateInformation (state.getData(), (int) state.getSize());
        expectEquals (juce::roundToInt (q->apvts.getRawParameterValue ("waveguideModel")->load()), menagerieIndex());
        expectEquals (juce::roundToInt (q->apvts.getRawParameterValue ("menagerieEngine")->load()), engineChoice ("modal"));
        expectEquals (juce::roundToInt (q->apvts.getRawParameterValue ("menageriePreset")->load()), 2);
        expectWithinAbsoluteError (q->apvts.getRawParameterValue ("menagerieDrift")->load(), 0.4f, 1.0e-4f);
    }
};

static MenagerieTests menagerieTests;
