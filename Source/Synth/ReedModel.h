#pragma once
// The reed models ("waveguideModel" choices) and how a saved state names them.
//
// A saved state carries the model's NAME ("reedModel") beside its number, and the name wins when it is
// loaded: builds may offer more models after these two, and a number alone would not say which was meant.
// A name this build does not offer loads as WindCore, and the player is told. A state with no name (saved
// before this) keeps its number, unless a pack recognises it as one of its own older saves.
//
// The models after these two come from the reed-model packs (ReedModelPack.h packs()): the extra ones a
// build adds, in the order they registered, then the built-in ones (Clair).
#include <juce_data_structures/juce_data_structures.h>
#include <juce_core/juce_core.h>
#include "Synth/ReedModelPack.h"

namespace vane::reedmodel
{
    enum Index { MiniSax = 0, WindCore = 1 };

    inline const juce::StringArray& names()
    {
        static const juce::StringArray n = [] {
            juce::StringArray all { "MiniSax", "WindCore" };
            for (const auto& r : reedpack::packs()) all.addArray (r.models);
            return all;
        }();
        return n;
    }
    static constexpr int kFirstExtra = 2;   // the first pack's first model

    // The model a new instance starts on: WindCore, unless a pack built in names one of the models
    // (Registration::defaultModel). The last pack that names one wins.
    inline int defaultIndex()
    {
        int index = WindCore;
        for (const auto& r : reedpack::packs())
            if (r.defaultModel.isNotEmpty() && names().contains (r.defaultModel)) index = names().indexOf (r.defaultModel);
        return index;
    }

    // `raw` is the parameter's raw value (the choice index as a float).
    inline bool is (float raw, Index m) noexcept { return juce::roundToInt (raw) == m; }

    // Where upgrade() leaves its message in the loaded state, for the editor to show once.
    static constexpr const char* noticeProperty = "reedModelNotice";

    // Write the model's name into a state copy that is about to be saved.
    inline void stampName (juce::ValueTree& state)
    {
        state.removeProperty (noticeProperty, nullptr);
        const auto p = state.getChildWithProperty ("id", "waveguideModel");
        if (p.isValid())
            state.setProperty ("reedModel", names()[juce::jlimit (0, names().size() - 1, juce::roundToInt ((float) p.getProperty ("value")))], nullptr);
    }

    // Make a loaded state's model number match its name; call it on the XML before it replaces the state.
    // Returns (and leaves in the state) a message for the player when the state asks for a model this
    // build does not offer, otherwise an empty string.
    inline juce::String upgrade (juce::XmlElement& state)
    {
        state.removeAttribute (noticeProperty);
        const auto name = state.getStringAttribute ("reedModel");
        int index = -1;
        juce::String message;
        if (name.isNotEmpty())
        {
            index = names().indexOf (name);
            if (index < 0)
            {
                index = WindCore;
                message = "This sound uses the reed model \"" + name + "\", which this build of Vane does not have. Playing it on WindCore.";
            }
        }
        else
            for (const auto& r : reedpack::packs())
                if (r.legacyModel && (index = r.legacyModel (state)) >= 0) break;
        if (index < 0) return {};
        auto* param = state.getChildByAttribute ("id", "waveguideModel");
        if (param == nullptr)
        {
            param = state.createNewChildElement ("PARAM");
            param->setAttribute ("id", "waveguideModel");
        }
        param->setAttribute ("value", (double) index);
        state.setAttribute ("reedModel", names()[index]);
        if (message.isNotEmpty()) state.setAttribute (noticeProperty, message);
        return message;
    }
}
