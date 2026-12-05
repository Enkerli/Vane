#pragma once
// Cushion, the plugin: the reverb in Source/CushionReverb.h behind an AudioProcessorValueTreeState, with its own
// panel (CushionEditor.h). Every parameter's name and label is plain ASCII (Vane's
// rule, CLAUDE.md: a DAW shows these in automation lanes, and JUCE asserts on non-ASCII literals).
#include "CushionReverb.h"
#include "Presets.h"
#include "References.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

// ENGINE: the live reverb, or one of the impulse responses cushion-measure compares (References.h), played by
// convolution so they can be heard side by side. In IR mode MIX, PRE-DELAY, WIDTH and TONE act as on the live
// reverb; the room's own knobs (SIZE, ROOM, the decay times, the reflections, MOTION) do not, since an impulse
// response is a fixed room. The IRs are rendered at the session's sample rate on a background thread when first
// asked for (none is stored on disk), each brought to the energy of Cushion's own, so a switch compares rooms, not
// levels. A switch crossfades (60 ms between live and IR; JUCE's convolution crossfades from one IR to the next).
class CushionProcessor final : public juce::AudioProcessor, private juce::Thread
{
public:
    CushionProcessor();
    ~CushionProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Cushion"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    // the factory presets (Source/Presets.h), as a host's preset menu lists them
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int) override;
    const juce::String getProgramName (int) override;
    void changeProgramName (int, const juce::String&) override {}
    // whether the knobs still hold preset i's values (the panel says "edited" when they don't)
    bool matchesPreset (int i) const;

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState state;

    // the parameters as the core takes them (the panel's displays read them too)
    cushion::Params readParams() const;
    // ENGINE: -1 the live reverb, else the impulse response (refs::Kind) it plays
    int engineIr() const;
    // (the panel) the impulse response the IR mode plays now, as rendered (empty until it is): its left side
    // and sample rate, for the displays; not real-time
    bool irForDisplay (int kind, std::vector<float>& left, double& sampleRate);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout();
    void run() override;          // the IR renderer (a background thread)
    void processChunk (float* L, float* R, const float* inR, int n);

    cushion::Reverb reverb;
    cushion::Params last;        // what the reverb was last given (setParams only on a change)
    bool first = true;
    juce::AudioBuffer<float> scratch;   // the right channel when the input is mono

    // IR mode
    juce::dsp::Convolution conv { juce::dsp::Convolution::NonUniform { 512 } };   // (zero latency)
    cushion::PreDelay irPre;
    cushion::Colour irColour;
    juce::AudioBuffer<float> liveWet, irWet, liveIn;
    float liveFeed = 1, irFeed = 1;   // an engine that starts hears its input come in (30 ms): no onset click
    int maxBlock = 512;
    float liveGain = 1, irGain = 0, fadeStep = 0.001f, mixNow = 0.3f;
    int playingIr = -1;          // the IR the convolution was last asked for on the audio thread
    std::atomic<int> requestedIr { -1 }, loadedIr { -1 };
    std::atomic<double> renderRate { 0 };
    std::atomic<int> expectedSize { 0 };  // the loaded IR's length (each kind's differs by a sample or two: the
                                          // convolution reports which one it has installed by its size)
    juce::CriticalSection cacheLock;
    struct Cached { std::vector<float> L, R; double rate = 0; };
    Cached cache[cushion::refs::kKinds];
    double refEnergy = 0, refEnergyRate = 0;
    static int irLength (double rate, int kind) { return (int) std::lround (3.5 * rate) + 1 + kind; }

    // the parameters, read on the audio thread
    std::atomic<float>* pMix = nullptr;
    std::atomic<float>* pSize = nullptr;
    std::atomic<float>* pDecay = nullptr;
    std::atomic<float>* pLow = nullptr;
    std::atomic<float>* pWarmth = nullptr;
    std::atomic<float>* pEarly = nullptr;
    std::atomic<float>* pDiffusion = nullptr;
    std::atomic<float>* pPredelay = nullptr;
    std::atomic<float>* pMotion = nullptr;
    std::atomic<float>* pWidth = nullptr;
    std::atomic<float>* pTone = nullptr;
    std::atomic<float>* pSeed = nullptr;
    std::atomic<float>* pAir = nullptr;
    std::atomic<float>* pEngine = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionProcessor)
};
