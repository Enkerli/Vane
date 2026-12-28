#pragma once
// Cushion, the plugin: the reverb in Source/CushionReverb.h behind an AudioProcessorValueTreeState, with its own
// panel (CushionEditor.h). Every parameter's name and label is plain ASCII (Vane's
// rule, CLAUDE.md: a DAW shows these in automation lanes, and JUCE asserts on non-ASCII literals).
#include "CushionReverb.h"
#include "Presets.h"
#include "References.h"
#include "CushionKeep.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <map>
#include "../../Source/StateNotifier.h"

// OUTPUT: the whole output's level (dB), after MIX and either engine: makeup for the equal-power mix.
//
// ENGINE: the live reverb, or one of the impulse responses cushion-measure compares (References.h), played by
// convolution so they can be heard side by side. In IR mode MIX, PRE-DELAY, WIDTH, TONE and OUTPUT act as on the live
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
    bool acceptsMidi() const override { return true; }   // kept for takes (CushionKeep.h); the sound ignores it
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

    // The user's own presets: files in userPresetFolder(), one a preset (message thread only). Saving under a
    // name that exists overwrites it (the panel asks first). The one chosen last is kept in the session.
    static constexpr const char* kUserPresetExtension = ".cushionpreset";
    static juce::File userPresetFolder();     // macOS ~/Library/Application Support/Cushion/Presets; iPadOS the
                                              // same inside the app's container; Linux $XDG_DATA_HOME/Cushion/Presets
                                              // (~/.local/share); Windows %APPDATA%\Cushion\Presets.
                                              // $CUSHION_PRESET_DIR overrides it (the checks)
    static juce::String legalPresetName (const juce::String&);   // as a file name allows; empty if nothing is left
    static juce::StringArray userPresetNames();
    static bool userPresetExists (const juce::String& name);
    bool saveUserPreset (const juce::String& name);
    bool loadUserPreset (const juce::String& name);
    bool deleteUserPreset (const juce::String& name);
    juce::String currentUserPreset() const;   // empty when the last chosen is a factory preset
    bool matchesUserPreset();                 // whether the knobs still hold it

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
    // GROUP (CushionKeep.h): the takes this Cushion adds its sound to; saved with the session. Message thread.
    juce::String group() const { return state.state.getProperty ("group").toString(); }
    void setGroup (const juce::String& name) { state.state.setProperty ("group", name.trim().substring (0, 40), nullptr); }
    // The host's name and colour for the track Cushion is on, when it says (the add-on's member label)
    void updateTrackProperties (const TrackProperties&) override;
    // (the checks) the answer to other pieces' Keep: look for calls now, and hear what each answer came to
    cushion::KeepAnswer* keepAnswerForChecks() { return keepAnswer.get(); }
    // KEEP (CushionKeep.h): keep the last phrase heard as a take of Cushion's own (the group's, with a Group set);
    // what it did, in words for the panel. Message thread.
    juce::String keepNow (const juce::String& title = {}) { return keepAnswer != nullptr ? keepAnswer->keep (title) : juce::String(); }
    juce::String keepStatus() const { return keepAnswer != nullptr ? keepAnswer->status() : juce::String(); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout();
    static juce::File userPresetFile (const juce::String& name);
    std::map<juce::String, float> currentValues() const;
    bool readUserPreset (const juce::String& name, std::map<juce::String, float>& values);
    std::map<juce::String, float> userValues;   // the current user preset's values ("(edited)" compares to them)
    juce::String userValuesFor;
    void applyOutput (float* L, float* R, int n);
    float outNow = 1, outGlide = 0.001f;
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
    std::atomic<float>* pOutput = nullptr;

    // Keep (CushionKeep.h): the last two minutes of the input and the output, and the answer to other pieces' Keep
    cushion::TakeRing takeRing;
    cushion::MidiRing midiRing;   // the MIDI it was sent, for the same takes
    std::atomic<double> hostBpm { 0.0 };   // the host's tempo and time signature (num * 100 + den), 0: none
    std::atomic<int> hostMeter { 0 };
    std::unique_ptr<cushion::KeepAnswer> keepAnswer;
    cushion::KeepAnswer::Sound soundForTakes();
    juce::String trackName, trackColour;   // message thread

    // Last, so it stops first: tells the host when state outside the parameters changes.
    enkerli::StateNotifier stateNotifier { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionProcessor)
};
