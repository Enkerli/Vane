#pragma once
// The reed models ("waveguideModel" choices) and how a saved state names them.
//
// A saved state carries the model's NAME ("reedModel") beside its number, and the name wins when it is
// loaded: builds may offer more models after these two, and a number alone would not say which was meant.
// A name this build does not offer loads as WindCore, and the player is told. A state with no name (saved
// before this) keeps its number.
#include <juce_data_structures/juce_data_structures.h>
#include <juce_core/juce_core.h>

namespace vane::reedmodel
{
    enum Index { MiniSax = 0, WindCore = 1 };

    inline const juce::StringArray& names()
    {
        static const juce::StringArray n { "MiniSax", "WindCore" };
        return n;
    }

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
        if (name.isEmpty()) return {};
        int index = names().indexOf (name);
        juce::String message;
        if (index < 0)
        {
            index = WindCore;
            message = "This sound uses the reed model \"" + name + "\", which this build of Vane does not have. Playing it on WindCore.";
        }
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
