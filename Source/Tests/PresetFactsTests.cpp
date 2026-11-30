#include <juce_audio_processors/juce_audio_processors.h>
#include "Preset/PresetManager.h"

// The Sounds list sorts presets by facts read from their files, without loading them.
class PresetFactsTests : public juce::UnitTest
{
public:
    PresetFactsTests() : juce::UnitTest ("PresetFacts", "Vane") {}

    static juce::var facts (const juce::String& attrs, const juce::String& body)
    {
        auto xml = juce::parseXML ("<Vane " + attrs + ">" + body + "</Vane>");
        return PresetManager::factsFromState (*xml);
    }
    static juce::String p (const char* id, double v) { return "<PARAM id=\"" + juce::String (id) + "\" value=\"" + juce::String (v) + "\"/>"; }

    void runTest() override
    {
        beginTest ("an old poly preset with no controller");
        {
            auto f = facts ({}, p ("monoMode", 0.0));
            expect (! (bool) f["mono"]); expect (! (bool) f["reed"]); expect (! (bool) f["voice"]);
            expectEquals (f["ctrl"].toString(), juce::String());
            expectEquals (f["tuning"].toString(), juce::String ("mts"));
        }
        beginTest ("a mono reed Sound names its controller and model");
        {
            auto f = facts ("controllerName=\"Diosynth\" reedModel=\"WindCore\"", p ("monoMode", 1.0) + p ("waveguideOn", 1.0) + p ("waveguideModel", 0.0));
            expect ((bool) f["mono"]); expect ((bool) f["reed"]);
            expectEquals (f["ctrl"].toString(), juce::String ("Diosynth"));
            expectEquals (f["model"].toString(), juce::String ("WindCore"));
        }
        beginTest ("voice input");
        {
            expect ((bool) facts ({}, p ("voiceTongue", 1.0))["voice"]);
            expect ((bool) facts ({}, p ("voicePitch", 2.0))["voice"]);
            expect (! (bool) facts ({}, p ("voicePitch", 0.0))["voice"]);
        }
        beginTest ("a wavetable Sound names its table and tuning");
        {
            auto f = facts ("wavetableName=\"Glass\" tuningSource=\"internal\" internalTuningId=\"31edo\"", {});
            expectEquals (f["wavetable"].toString(), juce::String ("Glass"));
            expectEquals (f["tuning"].toString(), juce::String ("internal"));
            expectEquals (f["tuningId"].toString(), juce::String ("31edo"));
        }
    }
};

static PresetFactsTests presetFactsTests;
