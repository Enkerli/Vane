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

// A new plug-in instance starts on the latest preset: the one last loaded or saved, else the
// newest of the user's own, else none (the defaults).
class LatestPresetTests : public juce::UnitTest
{
public:
    LatestPresetTests() : juce::UnitTest ("LatestPreset", "Vane") {}

    void runTest() override
    {
        using PF = PresetManager::PresetFile;
        auto list = [] (std::initializer_list<PF> l) { juce::Array<PF> a; for (const auto& f : l) a.add (f); return a; };
        const auto t0 = juce::Time (2026, 11, 1, 12, 0);
        const auto day = juce::RelativeTime::days (1.0);
        const auto files = list ({ { "Breathy", t0 }, { "Reedy", t0 + day }, { "Factory Sax", t0 + day + day } });
        const juce::StringArray factory { "Factory Sax" };

        beginTest ("the noted preset wins over a newer file");
        expectEquals (PresetManager::chooseLatest ("Breathy", files, factory), juce::String ("Breathy"));

        beginTest ("a noted factory preset still wins");
        expectEquals (PresetManager::chooseLatest ("Factory Sax", files, factory), juce::String ("Factory Sax"));

        beginTest ("with no note, the newest of the user's own, not a factory file");
        expectEquals (PresetManager::chooseLatest ({}, files, factory), juce::String ("Reedy"));

        beginTest ("a noted preset that was deleted falls back to the newest");
        expectEquals (PresetManager::chooseLatest ("Gone", files, factory), juce::String ("Reedy"));

        beginTest ("only factory presets, or none: the defaults");
        expectEquals (PresetManager::chooseLatest ({}, list ({ { "Factory Sax", t0 } }), factory), juce::String());
        expectEquals (PresetManager::chooseLatest ({}, list ({}), factory), juce::String());

        beginTest ("a tie picks the same preset every time");
        expectEquals (PresetManager::chooseLatest ({}, list ({ { "B", t0 }, { "A", t0 } }), {}), juce::String ("A"));
    }
};

static LatestPresetTests latestPresetTests;
