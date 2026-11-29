#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include "Synth/ReedModel.h"

// A saved state opens on the model it names.
class ReedModelTests : public juce::UnitTest
{
public:
    ReedModelTests() : juce::UnitTest ("ReedModel", "Vane") {}

    static int load (const juce::String& body, const juce::String& attrs, juce::String* message = nullptr)
    {
        auto xml = juce::parseXML ("<Vane " + attrs + ">" + body + "</Vane>");
        const auto m = vane::reedmodel::upgrade (*xml);
        if (message != nullptr) *message = m;
        auto* p = xml->getChildByAttribute ("id", "waveguideModel");
        return p != nullptr ? juce::roundToInt (p->getDoubleAttribute ("value")) : -1;
    }
    static juce::String model (int v) { return "<PARAM id=\"waveguideModel\" value=\"" + juce::String (v) + ".0\"/>"; }

    void runTest() override
    {
        using namespace vane::reedmodel;
        juce::String message;
        beginTest ("a state with no name keeps its number");
        expectEquals (load (model (0), {}, &message), 0);
        expect (message.isEmpty());
        expectEquals (load ({}, {}), -1);
        beginTest ("the name wins over the number");
        expectEquals (load (model (0), "reedModel=\"WindCore\"", &message), (int) WindCore);
        expect (message.isEmpty());
        expectEquals (load ({}, "reedModel=\"MiniSax\""), (int) MiniSax);
        beginTest ("an unknown name loads as WindCore and says so");
        expectEquals (load (model (3), "reedModel=\"Someday\"", &message), (int) WindCore);
        expect (message.contains ("Someday"));
        beginTest ("the message rides in the loaded state and is not saved back");
        {
            auto xml = juce::parseXML ("<Vane reedModel=\"Someday\"/>");
            upgrade (*xml);
            auto t = juce::ValueTree::fromXml (*xml);
            expect (t.getProperty (noticeProperty).toString().contains ("Someday"));
            stampName (t);
            expect (! t.hasProperty (noticeProperty));
        }
        beginTest ("saving stamps the name");
        {
            auto t = juce::ValueTree::fromXml ("<Vane><PARAM id=\"waveguideModel\" value=\"1.0\"/></Vane>");
            stampName (t);
            expectEquals (t.getProperty ("reedModel").toString(), juce::String ("WindCore"));
        }
    }
};

static ReedModelTests reedModelTests;
