#pragma once
// Extra reed models: a build can add reed models of its own after MiniSax and WindCore, from a folder
// compiled in with -DVANE_EXTRA_MODELS_DIR=<folder> (see CMakeLists.txt). Each folder registers a pack: one
// or more named models, their parameters, the panel keys for those parameters, and the engine.
//
// A pack's models take control frames, not samples. The sounding voice posts its breath, gate, pitch and
// tone settings (minisax::VoiceInputs) every kControlStep samples, for itself and each of its unison or
// chord voices ("slots"), and the pack renders everything into the processor's output after the voices,
// in time order. So a pack can run one shared engine (a monophonic instrument the voices hand over) or one
// engine per voice. Pitch arrives as the note's target pitch with bend and modulation, without Vane's
// glide: such a model slurs by itself.
//
// Nothing here knows about any particular pack; a build without VANE_EXTRA_MODELS_DIR has none.
#include <juce_audio_processors/juce_audio_processors.h>
#include "MiniSaxVoice.h"
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace vane::reedpack
{
    static constexpr int kControlStep = 32;   // samples between frames

    struct Frame
    {
        minisax::VoiceInputs in;   // breath, gate, tone settings; in.pitchHz is unused (see below)
        float basePitchHz = 261.63f;   // the note's target pitch with bend and modulation
        float pitchMul = 1.0f;         // this slot's detune or chord interval, as a ratio (1 = none)
        int note = 60;                 // the sounding note (after Transpose), plus the slot's chord interval
        float panL = 1.0f, panR = 1.0f;
        // The note's own expression, for a model that answers keys as well as breath (Clair):
        float velocity = 1.0f;         // the note-on velocity, 0..1
        float pressure = 0.0f;         // per-note (MPE) or channel pressure, 0..1
        float slide = 0.0f;            // CC74, 0..1
        float breathMacro = 0.0f;      // the Breath macro alone (its CC, aftertouch or pressure), 0..1; in.params.breath
                                       // is the breath the reed blows (that, expression, pressure, velocity or synthetic)
    };

    struct BlockInfo
    {
        int numSamples = 0;
        bool offline = false;          // the host renders offline (no deadline)
        bool noteOnInBlock = false;
        int model = -1;                // this pack's model playing this block (0 = its first), or -1: none
        bool voiceActive = false;      // a voice is on the audio input (docs/voice-input.md)
        bool voiceOpen = false;        // and its mouth is open
        float voiceVowel = 0.5f;       // its vowel on the oo..ah..ee line (0..1)
        bool breathSeen = false;       // the Breath macro's own source has sent something on this instance
                                       // (a breath controller is there): latched, like synthetic breath's Auto
    };

    class Pack
    {
    public:
        virtual ~Pack() = default;
        // Message thread, once: take the raw parameter pointers.
        virtual void attach (juce::AudioProcessorValueTreeState&) {}
        virtual void prepare (double sampleRate, int maxBlockSize) = 0;
        // Audio thread, every block, before the voices render.
        virtual void beginBlock (const BlockInfo&) {}
        // Whether the voices may play this model now; false makes them fall back to MiniSax (a CPU guard, say).
        virtual bool playable (int /*model*/) const { return true; }
        // A voice starts a note on one of this pack's models.
        virtual void noteStart (const void* /*voice*/, int /*model*/, int /*note*/, bool /*legato*/) {}
        // Slot 0 is the voice itself and is always posted first in a step; 1.. are its unison or chord voices.
        virtual void post (const void* voice, int slot, int samplePos, const Frame&) = 0;
        // The voice now has fewer stacked voices than slots it posted before: let slots >= fromSlot go.
        virtual void releaseSlots (const void* /*voice*/, int /*fromSlot*/) {}
        virtual void release (const void* /*voice*/) {}
        // Audio thread, every block, after the voices: add this block's sound (R may be null).
        virtual void render (float* L, float* R, int numSamples) = 0;
        // How long the whole block took to process, for a CPU guard.
        virtual void endBlock (double /*seconds*/, int /*numSamples*/) {}
    };

    struct Registration
    {
        juce::StringArray models;   // added to the waveguideModel choices, in this order
        std::function<void (juce::AudioProcessorValueTreeState::ParameterLayout&)> addParameters;
        std::function<std::unique_ptr<Pack>()> create;
        std::vector<std::pair<juce::String, juce::String>> panelKeys;   // panel key, parameter id
        // A state saved with no model name by an older build of this pack: the waveguideModel index it
        // should load as in this build, or -1 when the state is not one of those.
        std::function<int (const juce::XmlElement&)> legacyModel;
        // The model a new instance starts on, by name (one of this build's models), or empty for WindCore.
        // A build made around a pack's own instrument names it here; saved states keep their own model.
        juce::String defaultModel;
    };

#if VANE_HAS_EXTRA_MODELS
    // Defined by the pack, in the source file that holds its Registrar. The plug-in formats link Vane's
    // shared code as a static library, and a linker keeps an object file from it only when something calls
    // into it: a file whose only job is a static Registrar would be left out, and the plug-in would load
    // without the pack's models (the self tests and renders, linked from the sources, would still have
    // them). registry() calls this, so the pack's file is always linked.
    extern "C" void vane_extra_models_link();
#endif

    inline std::vector<Registration>& registry()
    {
       #if VANE_HAS_EXTRA_MODELS
        vane_extra_models_link();
       #endif
        static std::vector<Registration> r;
        return r;
    }
    // A pack registers itself from a static object in its own source file, which also defines
    // extern "C" void vane_extra_models_link() {} (see above).
    struct Registrar { explicit Registrar (Registration r) { registry().push_back (std::move (r)); } };

    // The packs every build has (ReedPacks.h lists them), after the ones a build adds.
    std::vector<Registration> builtIns();

    // Every pack this build has, in the order of their waveguideModel choices: the extra packs as they
    // registered, then the built-in ones. Read it after static initialisation (it is built on first use).
    inline const std::vector<Registration>& packs()
    {
        static const std::vector<Registration> all = [] {
            auto v = registry();
            for (auto& r : builtIns()) v.push_back (std::move (r));
            return v;
        }();
        return all;
    }
}
