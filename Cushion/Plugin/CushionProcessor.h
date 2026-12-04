#pragma once
// Cushion, the plugin: the reverb in Source/CushionReverb.h behind an AudioProcessorValueTreeState, with its own
// panel (CushionEditor.h). Every parameter's name and label is plain ASCII (Vane's
// rule, CLAUDE.md: a DAW shows these in automation lanes, and JUCE asserts on non-ASCII literals).
#include "CushionReverb.h"

#include <juce_audio_processors/juce_audio_processors.h>

class CushionProcessor final : public juce::AudioProcessor
{
public:
    CushionProcessor();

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

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState state;

    // the parameters as the core takes them (the panel's displays read them too)
    cushion::Params readParams() const;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout();

    cushion::Reverb reverb;
    cushion::Params last;        // what the reverb was last given (setParams only on a change: SIZE, PRE-DELAY
    bool first = true;           // and SEED rebuild the room)
    juce::AudioBuffer<float> scratch;   // the right channel when the input is mono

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

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionProcessor)
};
