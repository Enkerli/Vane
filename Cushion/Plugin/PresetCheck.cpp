// cushion-presetcheck: the user's presets, the plugin's own code driven directly (no host), in a folder of its own
// (a temporary one: the user's presets are never touched).
//   cushion-presetcheck
// Checks: save, list, recall, "(edited)", save over, a name a file can't hold, an older file without a parameter,
// a session that remembers its preset, delete; and the parameters this version added (OUTPUT, WIDTH to 200%).
#include "CushionProcessor.h"

#include <cstdio>
#include <cstdlib>

namespace
{
int fails = 0;
void check (bool ok, const juce::String& what)
{
    std::printf ("%s %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok) ++fails;
}

void set (CushionProcessor& p, const char* id, float v)
{
    auto* prm = p.state.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

float get (CushionProcessor& p, const char* id)
{
    auto* prm = p.state.getParameter (id);
    return prm->convertFrom0to1 (prm->getValue());
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("cushion-presetcheck-" + juce::String (juce::Time::currentTimeMillis()));
   #if JUCE_WINDOWS
    _putenv_s ("CUSHION_PRESET_DIR", dir.getFullPathName().toRawUTF8());
   #else
    setenv ("CUSHION_PRESET_DIR", dir.getFullPathName().toRawUTF8(), 1);
   #endif
    check (CushionProcessor::userPresetFolder() == dir, "the folder: " + dir.getFullPathName());

    CushionProcessor p;
    check (std::abs (get (p, "output") - 1.5f) < 0.01f, "OUTPUT starts at +1.5 dB");
    check (std::abs (p.state.getParameter ("width")->convertFrom0to1 (1.0f) - 2.0f) < 1e-4f, "WIDTH goes to 200%");
    check (CushionProcessor::userPresetNames().isEmpty(), "no presets of the user's yet (the folder isn't there)");

    // save
    set (p, "decay", 2.2f); set (p, "width", 1.6f); set (p, "output", -3.0f); set (p, "seed", 7);
    check (p.saveUserPreset ("Big hall"), "save \"Big hall\"");
    check (dir.getChildFile ("Big hall.cushionpreset").existsAsFile(), "its file is there");
    check (p.currentUserPreset() == "Big hall" && p.matchesUserPreset(), "it is the current preset, not edited");
    set (p, "mix", 0.9f);
    check (! p.matchesUserPreset(), "a knob moves: edited");

    // recall
    p.setCurrentProgram (1);
    check (p.currentUserPreset().isEmpty(), "a factory preset: no preset of the user's is current");
    check (p.loadUserPreset ("Big hall"), "recall \"Big hall\"");
    check (std::abs (get (p, "decay") - 2.2f) < 0.01f && std::abs (get (p, "width") - 1.6f) < 0.002f
               && std::abs (get (p, "output") + 3.0f) < 0.05f && juce::roundToInt (get (p, "seed")) == 7
               && std::abs (get (p, "mix") - 0.3f) < 0.002f,
           "its knobs come back (DECAY 2.2, WIDTH 160%, OUTPUT -3 dB, ROOM 7, MIX 30%)");
    check (p.matchesUserPreset(), "not edited after recall");

    // save over
    set (p, "decay", 0.8f);
    check (p.saveUserPreset ("Big hall"), "save over \"Big hall\"");
    set (p, "decay", 3.0f);
    p.loadUserPreset ("Big hall");
    check (std::abs (get (p, "decay") - 0.8f) < 0.01f, "the file holds the new DECAY");
    check (CushionProcessor::userPresetNames() == juce::StringArray ("Big hall"), "still one preset");

    // names
    check (CushionProcessor::legalPresetName ("  a/b:c?  ") .isNotEmpty() && ! CushionProcessor::legalPresetName ("a/b:c").containsAnyOf ("/:"),
           "a name a file can't hold is made legal: " + CushionProcessor::legalPresetName ("a/b:c"));
    check (CushionProcessor::legalPresetName ("   ").isEmpty() && ! p.saveUserPreset ("  "), "an empty name is refused");
    const auto accented = juce::String::fromUTF8 ("Salle \xc3\xa0 manger");
    check (p.saveUserPreset (accented) && CushionProcessor::userPresetNames().contains (accented), "a name with an accent: " + accented);
    check (CushionProcessor::userPresetNames()[0] == "Big hall", "sorted by name");

    // an older file, without OUTPUT: OUTPUT takes its default
    dir.getChildFile ("Old.cushionpreset").replaceWithText (
        "<CushionPreset name=\"Old\"><PARAM id=\"decay\" value=\"1.7\"/><PARAM id=\"mix\" value=\"0.4\"/></CushionPreset>");
    set (p, "output", 6.0f);
    check (p.loadUserPreset ("Old") && std::abs (get (p, "output") - 1.5f) < 0.05f && std::abs (get (p, "decay") - 1.7f) < 0.01f,
           "an older file: its DECAY, and OUTPUT at its default");
    check (! p.loadUserPreset ("Nothing here"), "a preset that isn't there: refused, nothing changes");

    // a session remembers its preset
    p.loadUserPreset ("Big hall");
    juce::MemoryBlock session;
    p.getStateInformation (session);
    CushionProcessor q;
    q.setStateInformation (session.getData(), (int) session.getSize());
    check (q.currentUserPreset() == "Big hall" && q.matchesUserPreset(), "a session reopens on \"Big hall\", not edited");

    // a session saved before OUTPUT existed opens at 0 dB (as loud as it was)
    {
        auto st = q.state.copyState();
        st.removeChild (st.getChildWithProperty ("id", "output"), nullptr);
        juce::MemoryBlock old;
        q.copyXmlToBinary (*st.createXml(), old);
        CushionProcessor r;
        r.setStateInformation (old.getData(), (int) old.getSize());
        check (std::abs (get (r, "output")) < 0.05f, "a session from before OUTPUT: OUTPUT 0 dB");
    }

    // delete
    check (p.deleteUserPreset ("Big hall") && ! CushionProcessor::userPresetExists ("Big hall"), "delete \"Big hall\"");
    check (p.currentUserPreset().isEmpty(), "it is no longer the current preset");
    check (! p.deleteUserPreset ("Big hall"), "deleting it again: refused");

    dir.deleteRecursively();
    std::printf (fails ? "cushion-presetcheck: %d failures\n" : "cushion-presetcheck: ok\n", fails);
    return fails != 0;
}
