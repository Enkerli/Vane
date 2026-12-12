#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "Synth/ReedModel.h"

// What a host or a MIDI tool tells Vane once, and what a saved state must bring back:
//
// - A section, as Consort sends it (music-suite packages/arrange/src/perform.ts, setupMessages "section"):
//   MPE off (the MPE Configuration Message with 0 member channels on channel 1), then a 2-semitone bend
//   range (RPN 0) on each part's channel. Notes on channels 2..16 must still sound (JUCE's zone with 0
//   members would only use channel 1), and each channel bends by the range it was given.
// - The rig's channel routing (Played by, channel) comes back with the state, so an instance set to one
//   channel filters at once, before its panel has ever been opened.
class HostSetupTests : public juce::UnitTest
{
public:
    HostSetupTests() : juce::UnitTest ("HostSetup", "Vane") {}

    void runTest() override
    {
        sectionSetupKeepsEveryChannel();
        rpnBendRangePerChannel();
        mpeSetupStillMpe();
        routingComesBackWithTheState();
        routingFromAnOlderStatesRig();
        defaultModelWithoutPacks();
        tuningComesBackAsItWas();
    }

private:
    static constexpr double sr = 48000.0;
    static constexpr int bs = 256;

    static void rpn (juce::MidiBuffer& m, int ch, int msb, int lsb, int value, int pos = 0)
    {
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 101, msb), pos);
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 100, lsb), pos);
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 6, value), pos);
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 38, 0), pos);
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 101, 127), pos);
        m.addEvent (juce::MidiMessage::controllerEvent (ch, 100, 127), pos);
    }

    static void run (VaneProcessor& p, juce::MidiBuffer& first, int blocks)
    {
        juce::AudioBuffer<float> buf (2, bs);
        for (int b = 0; b < blocks; ++b) {
            buf.clear();
            juce::MidiBuffer m;
            if (b == 0) m.swapWith (first);
            p.processBlock (buf, m);
        }
    }

    // The sounding voice's meter on `ch`, or nullptr.
    static const VaneProcessor::VoiceMeter* sounding (const VaneProcessor& p, float hz)
    {
        for (auto& m : p.voiceMeters)
            if (m.level.load() > 0.0f && std::abs (m.noteHz.load() - hz) < 1.0f) return &m;
        return nullptr;
    }

    static std::unique_ptr<VaneProcessor> make()
    {
        auto p = std::make_unique<VaneProcessor>();
        p->setRateAndBufferSizeDetails (sr, bs);
        p->prepareToPlay (sr, bs);
        return p;
    }

    void sectionSetupKeepsEveryChannel()
    {
        beginTest ("section setup (MPE off) keeps notes on channels 2..5");
        auto p = make();
        juce::MidiBuffer m;
        rpn (m, 1, 0, 6, 0);                                   // MPE off
        for (int ch = 1; ch <= 5; ++ch) rpn (m, ch, 0, 0, 2);  // 2-semitone bend on each part's channel
        for (int ch = 1; ch <= 5; ++ch)
            m.addEvent (juce::MidiMessage::noteOn (ch, 50 + 4 * ch, (juce::uint8) 100), 10);
        run (*p, m, 8);
        int heard = 0;
        for (int ch = 1; ch <= 5; ++ch)
            if (sounding (*p, (float) juce::MidiMessage::getMidiNoteInHertz (50 + 4 * ch)) != nullptr) ++heard;
        expectEquals (heard, 5, "every part's note sounds");
    }

    void rpnBendRangePerChannel()
    {
        beginTest ("RPN 0 sets the bend range of its channel");
        auto p = make();
        juce::MidiBuffer m;
        rpn (m, 1, 0, 6, 0);
        rpn (m, 3, 0, 0, 2);
        m.addEvent (juce::MidiMessage::pitchWheel (3, 8192 + 819), 5);   // +0.2 semitones at a 2-semitone range
        m.addEvent (juce::MidiMessage::noteOn (3, 62, (juce::uint8) 100), 10);
        run (*p, m, 8);
        const auto* v = sounding (*p, (float) juce::MidiMessage::getMidiNoteInHertz (62));
        expect (v != nullptr, "the note on channel 3 sounds");
        if (v != nullptr) expectWithinAbsoluteError (v->bendSemis.load(), 0.2f, 0.01f);
    }

    void mpeSetupStillMpe()
    {
        beginTest ("MPE setup: member channels bend at the range sent");
        auto p = make();
        juce::MidiBuffer m;
        rpn (m, 1, 0, 6, 14);
        rpn (m, 4, 0, 0, 48);
        m.addEvent (juce::MidiMessage::pitchWheel (4, 8192 + 1024), 5);   // +6 semitones at 48
        m.addEvent (juce::MidiMessage::noteOn (4, 60, (juce::uint8) 100), 10);
        run (*p, m, 8);
        const auto* v = sounding (*p, (float) juce::MidiMessage::getMidiNoteInHertz (60));
        expect (v != nullptr, "the MPE note sounds");
        if (v != nullptr) expectWithinAbsoluteError (v->bendSemis.load(), 6.0f, 0.05f);
    }

    void routingComesBackWithTheState()
    {
        beginTest ("the rig's channel routing comes back with the state");
        juce::MemoryBlock saved;
        {
            auto p = make();
            p->setMidiRouting (1 << 2, 1 << 2, (1 << 2) | 1);   // channel 3, a standard controller
            p->getStateInformation (saved);
        }
        auto q = make();
        q->setStateInformation (saved.getData(), (int) saved.getSize());
        expectEquals ((int) q->routeNotesMask.load(), 1 << 2);
        expectEquals ((int) q->routeModMask.load(), 1 << 2);
        expectEquals ((int) q->routeStdMask.load(), (1 << 2) | 1);

        // a state without routing (any channel) opens everything again
        auto r = make();
        r->setMidiRouting (1 << 4, 1 << 4);
        juce::MemoryBlock plain;
        { auto fresh = make(); fresh->getStateInformation (plain); }
        r->setStateInformation (plain.getData(), (int) plain.getSize());
        expectEquals ((int) r->routeNotesMask.load(), 0xFFFF);
    }

    void routingFromAnOlderStatesRig()
    {
        beginTest ("an older state's rig gives its channel at load");
        auto p = make();
        juce::MemoryBlock saved;
        p->getStateInformation (saved);
        auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
        expect (xml != nullptr);
        if (xml == nullptr) return;
        xml->removeAttribute ("routeNotes"); xml->removeAttribute ("routeMod"); xml->removeAttribute ("routeStd");
        xml->setAttribute ("rig", R"({"instances":[{"ctrl":"Generic MPE","mode":"","notes":true,"mod":true,"ch":"2-3"}]})");
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        auto q = make();
        q->setStateInformation (old.getData(), (int) old.getSize());
        expectEquals ((int) q->routeNotesMask.load(), 0b110);
        expectEquals ((int) q->routeModMask.load(), 0b110);
    }

    void defaultModelWithoutPacks()
    {
        beginTest ("a new instance starts on WindCore unless a pack names its own");
        bool named = false;
        for (const auto& r : vane::reedpack::registry()) named = named || r.defaultModel.isNotEmpty();
        if (! named) expectEquals (vane::reedmodel::defaultIndex(), (int) vane::reedmodel::WindCore);
        auto p = make();
        if (auto* m = dynamic_cast<juce::AudioParameterChoice*> (p->apvts.getParameter ("waveguideModel")))
            expectEquals (m->getIndex(), vane::reedmodel::defaultIndex());
    }

    // A project saved before anyone picked a tuning has no internalTuningId. With no MTS-ESP master,
    // Vane plays its internal table, so a reopened project must come back on the same 12-EDO a new
    // instance starts on, not on 5-limit just intonation. A tuning someone did pick comes back as picked.
    void tuningComesBackAsItWas()
    {
        beginTest ("a reopened project keeps the tuning it was heard in");
        const int e4 = 64;   // a major third above C: 400 cents in 12-EDO, 386.3 in just intonation
        const float etHz = TuningClient::equalTemperamentHz (e4);

        juce::MemoryBlock untouched;
        {
            auto p = make();
            expectEquals (p->tuning.getInternalTuningId(), juce::String ("edo12"));
            p->getStateInformation (untouched);
        }
        auto q = make();
        q->tuning.setInternalTuning ("pyth");   // whatever it held before, the state decides
        q->setStateInformation (untouched.getData(), (int) untouched.getSize());
        expectEquals (q->tuning.getInternalTuningId(), juce::String ("edo12"));
        q->tuning.setTuningSource (TuningSource::Internal);
        expectWithinAbsoluteError (q->tuning.noteToHz (e4, 1), etHz, etHz * 0.0005f);

        juce::MemoryBlock picked;
        {
            auto p = make();
            p->tuning.setInternalTuning ("just");
            p->apvts.state.setProperty ("internalTuningId", "just", nullptr);   // as the panel does
            p->getStateInformation (picked);
        }
        auto r = make();
        r->setStateInformation (picked.getData(), (int) picked.getSize());
        expectEquals (r->tuning.getInternalTuningId(), juce::String ("just"));
    }
};

static HostSetupTests hostSetupTests;
