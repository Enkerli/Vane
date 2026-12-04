#pragma once
// Cushion's panel. Four groups of knobs (ROOM, DECAY, REFLECTIONS, SPACE) and MIX, two displays that show what
// the knobs did to the room (the decay time across frequency; the early reflections and when the tail
// starts), and a line at the bottom that says what the control under the pointer does.
//
// The displays read a second Reverb, built from the same parameters on the message thread (never the one
// the audio thread runs), so drawing never touches what is playing. The colours are the suite's tokens
// (@enkerli/ui, tokens.css): paper and ink by default, the warm dark when the system is dark or LOOK says so.
// LOOK is a preference, not part of a session: one choice for every Cushion, kept in a small settings file.
// All text is plain ASCII (Vane's CLAUDE.md).
#include "CushionProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace cushionui
{
// the suite's tokens, light and dark (tokens.css: --es-bg, --es-bg-raised, ... --es-dim-pressure)
struct Palette
{
    juce::Colour bg, raised, sunken;      // the page, a panel, a well
    juce::Colour fg, fg2, muted;          // ink, secondary ink, captions and scales
    juce::Colour border, track;           // separations; a knob's unfilled track
    juce::Colour borderStrong;            // a boundary that identifies a control
    juce::Colour accent;                  // the breath blue: values
    juce::Colour warm;                    // the pressure amber: what WARMTH shapes
};
inline const Palette paper { juce::Colour (0xfff5f2eb), juce::Colour (0xfffcfbf7), juce::Colour (0xffefebe2),
                             juce::Colour (0xff2d2b27), juce::Colour (0xff4b463e), juce::Colour (0xff6b665b),
                             juce::Colour (0xffddd6ca), juce::Colour (0xffd9d0c0), juce::Colour (0xff9d8967),
                             juce::Colour (0xff2f66a5), juce::Colour (0xffd28330) };
inline const Palette warmDark { juce::Colour (0xff1a1814), juce::Colour (0xff221f1a), juce::Colour (0xff14130f),
                                juce::Colour (0xffe8e1d2), juce::Colour (0xffcfc7b5), juce::Colour (0xff908672),
                                juce::Colour (0xff38332b), juce::Colour (0xff38332b), juce::Colour (0xff736958),
                                juce::Colour (0xff6da3df), juce::Colour (0xffd28330) };

// LOOK: follow the system's light or dark setting (as the suite's pages do), or always one of them
enum class Theme { system, light, dark };

class Look final : public juce::LookAndFeel_V4
{
public:
    Look() { use (paper); }
    void use (const Palette&);
    const Palette& palette() const { return *p; }
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end,
                           juce::Slider&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
private:
    const Palette* p = &paper;
};

// the decay time across frequency: what DECAY, LOW DECAY and WARMTH made
class DecayView final : public juce::Component
{
public:
    void use (const Palette& q) { p = &q; repaint(); }
    void update (const cushion::Reverb& r);
    void paint (juce::Graphics&) override;
private:
    const Palette* p = &paper;
    std::vector<float> t60;           // at log-spaced frequencies, 60 Hz .. 16 kHz
    float tLow = 1, tMid = 1, tHigh = 1, tAir = 1;
};

// the early reflections (left above the line, right below; darker later groups) and the tail's first echo
class ReflectionsView final : public juce::Component
{
public:
    void use (const Palette& q) { p = &q; repaint(); }
    void update (const cushion::Reverb& r);
    void paint (juce::Graphics&) override;
private:
    const Palette* p = &paper;
    struct Tap { float ms, gain; int group; };
    std::vector<Tap> left, right;
    float tailMs = 0, predelayMs = 0;
};
} // namespace cushionui

class CushionEditor final : public juce::AudioProcessorEditor, private juce::Timer,
                            private juce::DarkModeSettingListener
{
public:
    explicit CushionEditor (CushionProcessor&);
    ~CushionEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // LOOK, as the button sets it; remember = false shows it without touching the saved preference
    // (cushion-snapshot draws both looks this way)
    void setTheme (cushionui::Theme, bool remember);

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
    void darkModeSettingChanged() override;
    void applyTheme();

    CushionProcessor& proc;
    cushionui::Look look;
    std::vector<std::unique_ptr<Knob>> knobs;
    std::vector<Group> groups;
    Knob* mix = nullptr;
    cushionui::DecayView decayView;
    cushionui::ReflectionsView reflectionsView;
    juce::Label hint;
    juce::String idleHint;
    juce::TextButton lookButton;
    cushionui::Theme theme = cushionui::Theme::system;

    cushion::Reverb preview;          // the displays' copy of the room (message thread only)
    cushion::Params shown;
    bool first = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionEditor)
};
