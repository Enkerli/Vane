#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "Synth/ReedModel.h"
#include "Synth/ClairPack.h"

// Clair as a sound source (Synth/ClairPack.h): it is offered, its numbers are parameters, a key strikes it
// at the velocity played, it rings on after the key is up and dies away, its pitch follows Vane's (Transpose
// here), mono legato slurs without a second strike, and a sound saved on it comes back on it by name.
class ClairTests : public juce::UnitTest
{
public:
    ClairTests() : juce::UnitTest ("Clair", "Vane") {}

    void runTest() override
    {
        offeredWithItsParameters();
        strikesAtTheVelocityPlayed();
        followsVanesPitch();
        monoLegatoSlurs();
        savedOnClairComesBackOnClair();
    }

private:
    static constexpr double sr = 48000.0;
    static constexpr int bs = 256;

    static int clairIndex() { return vane::reedmodel::names().indexOf ("Clair"); }

    static void set (VaneProcessor& p, const char* id, float plain)
    {
        auto* prm = p.apvts.getParameter (id);
        prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
    }

    static std::unique_ptr<VaneProcessor> make()
    {
        auto p = std::make_unique<VaneProcessor>();
        p->setRateAndBufferSizeDetails (sr, bs);
        p->prepareToPlay (sr, bs);
        set (*p, "waveguideOn", 1.0f);
        set (*p, "waveguideModel", (float) clairIndex());
        return p;
    }

    // Peak and RMS of `blocks` blocks, with `first` sent in the first.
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

    // The strongest frequency near `guess` (Hz) by a sweep of single-bin DFTs.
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
        beginTest ("Clair is a sound source, with its seventeen numbers as parameters");
        expect (clairIndex() >= vane::reedmodel::kFirstExtra);
        auto p = std::make_unique<VaneProcessor>();
        for (const auto& k : vane::clairpack::kParams) expect (p->apvts.getParameter (k.id) != nullptr, k.id);
        expectWithinAbsoluteError (p->apvts.getRawParameterValue ("clairRatio")->load(), 14.0f, 1.0e-4f);   // Clearwater
        expectEquals (vane::reedmodel::defaultIndex(), (int) vane::reedmodel::WindCore);   // new instances still start on WindCore
    }

    void strikesAtTheVelocityPlayed()
    {
        beginTest ("a key strikes Clair at its velocity, rings on, then dies away");
        auto p = make();
        const auto loud = run (*p, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 120)), 40);
        expect (loud.peak > 0.02f, "a struck note sounds: " + juce::String (loud.peak));
        run (*p, one (juce::MidiMessage::noteOff (1, 60)), 1);
        const auto ring = run (*p, {}, 20);
        expect (ring.rms > 1.0e-4f, "it rings on after the key is up");
        const auto gone = run (*p, {}, (int) (6.0 * sr) / bs);
        const auto after = run (*p, {}, 20);
        expect (after.peak < 1.0e-4f, "and dies away: " + juce::String (after.peak) + " (" + juce::String (gone.rms) + ")");

        auto q = make();
        const auto soft = run (*q, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 25)), 40);
        expect (soft.rms < 0.7f * loud.rms, "a softer key plays softer: " + juce::String (soft.rms) + " vs " + juce::String (loud.rms));
    }

    void followsVanesPitch()
    {
        beginTest ("Clair plays the pitch Vane asks for (Transpose)");
        auto p = make();
        set (*p, "transpose", 12.0f);
        std::vector<float> x;
        run (*p, one (juce::MidiMessage::noteOn (1, 57, (juce::uint8) 100)), 4);   // let the attack pass
        run (*p, {}, 16, &x);
        const double hz = pitchOf (x, 440.0);
        expectWithinAbsoluteError (hz, 440.0, 2.0);
    }

    void monoLegatoSlurs()
    {
        beginTest ("mono legato slurs to the next note without striking it again");
        auto p = make();
        set (*p, "monoMode", 1.0f);
        set (*p, "glideTime", 0.0f);
        run (*p, one (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110)), 60);   // the strike has faded a little
        std::vector<float> x;
        run (*p, one (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 110)), 2, &x);   // legato: 60 still held
        float early = 0, late = 0;
        for (int i = 0; i < 128; ++i) early = std::max (early, std::abs (x[(size_t) i]));
        // A second strike would jump well above the ringing note; a slur carries on at its level.
        std::vector<float> y;
        run (*p, {}, 30, &y);
        for (float v : y) late = std::max (late, std::abs (v));
        auto fresh = make();
        const auto struck = run (*fresh, one (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 110)), 2);
        expect (early < 0.8f * struck.peak, "no second strike: " + juce::String (early) + " vs a fresh strike " + juce::String (struck.peak));
        std::vector<float> z;
        run (*p, {}, 16, &z);
        expectWithinAbsoluteError (pitchOf (z, 392.0), 392.0, 2.5);   // it moved to G
        juce::ignoreUnused (late);
    }

    void savedOnClairComesBackOnClair()
    {
        beginTest ("a sound saved on Clair comes back on Clair, by name");
        auto p = make();
        set (*p, "clairBell", 0.84f);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        auto q = std::make_unique<VaneProcessor>();
        q->setStateInformation (state.getData(), (int) state.getSize());
        expectEquals (juce::roundToInt (q->apvts.getRawParameterValue ("waveguideModel")->load()), clairIndex());
        expectWithinAbsoluteError (q->apvts.getRawParameterValue ("clairBell")->load(), 0.84f, 1.0e-4f);
    }
};

static ClairTests clairTests;
