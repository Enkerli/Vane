#pragma once
// Cushion's panel. Four groups of knobs (ROOM, DECAY, REFLECTIONS, SPACE) and MIX, two displays that show what
// the knobs did to the room (the decay time across frequency; the early reflections and when the tail
// starts), and a line at the bottom that says what the control under the pointer does.
//
// The displays read a second Reverb, built from the same parameters on the message thread (never the one
// the audio thread runs), so drawing never touches what is playing. The colours are the suite's warm dark
// tokens (@enkerli/ui, tokens.css). All text is plain ASCII (Vane's CLAUDE.md).
#include "CushionProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace cushionui
{
// the suite's warm dark tokens
namespace colour
{
inline const juce::Colour bg { 0xff1a1814 }, raised { 0xff221f1a }, sunken { 0xff14130f };
inline const juce::Colour fg { 0xffe8e1d2 }, fg2 { 0xffcfc7b5 }, muted { 0xff908672 };
inline const juce::Colour border { 0xff38332b }, borderStrong { 0xff736958 };
inline const juce::Colour accent { 0xff6da3df };     // the breath blue: values
inline const juce::Colour warm { 0xffd28330 };       // the pressure amber: what WARMTH shapes
}

class Look final : public juce::LookAndFeel_V4
{
public:
    Look();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end,
                           juce::Slider&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
};

// the decay time across frequency: what DECAY, LOW DECAY and WARMTH made
class DecayView final : public juce::Component
{
public:
    void update (const cushion::Reverb& r);
    void paint (juce::Graphics&) override;
private:
    std::vector<float> t60;           // at log-spaced frequencies, 60 Hz .. 16 kHz
    float tLow = 1, tMid = 1, tHigh = 1, tAir = 1;
};

// the early reflections (left above the line, right below; darker later groups) and the tail's first echo
class ReflectionsView final : public juce::Component
{
public:
    void update (const cushion::Reverb& r);
    void paint (juce::Graphics&) override;
private:
    struct Tap { float ms, gain; int group; };
    std::vector<Tap> left, right;
    float tailMs = 0, predelayMs = 0;
};
} // namespace cushionui

class CushionEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit CushionEditor (CushionProcessor&);
    ~CushionEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Knob
    {
        juce::Slider slider;
        juce::Label name;
        juce::String hint;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };
    struct Group { juce::String title; std::vector<Knob*> knobs; juce::Rectangle<int> area; };

    Knob& add (const juce::String& id, const juce::String& name, const juce::String& hint, bool big = false);
    void timerCallback() override;
    void mouseEnter (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void showHint (juce::Component* over);

    CushionProcessor& proc;
    cushionui::Look look;
    std::vector<std::unique_ptr<Knob>> knobs;
    std::vector<Group> groups;
    Knob* mix = nullptr;
    cushionui::DecayView decayView;
    cushionui::ReflectionsView reflectionsView;
    juce::Label hint;
    juce::String idleHint;

    cushion::Reverb preview;          // the displays' copy of the room (message thread only)
    cushion::Params shown;
    bool first = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionEditor)
};
