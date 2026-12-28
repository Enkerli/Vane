#pragma once
// Cushion's panel. Four groups of knobs (ROOM, DECAY, REFLECTIONS, SPACE), MIX and OUTPUT, two displays that show what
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
    // the PRESET and ENGINE menus. On iPadOS they open inside the panel: a JUCE PopupMenu is otherwise a window of
    // its own on the desktop, which an AUv3 (in AUM, say) does not have, so the menu never showed or took a tap.
    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu (juce::ComboBox&, juce::Label&) override;
private:
    const Palette* p = &paper;
};

// the decay time across frequency: what DECAY, LOW DECAY, WARMTH and AIR DECAY made. Its four amber points are
// handles: drag one up or down to set that band's decay time (the knobs follow, and the host records it as
// their automation); double-click one for its default. In IR mode: the impulse response's decay per octave,
// measured (T30), and nothing to drag.
class DecayView final : public juce::Component
{
public:
    enum Band { lows, mids, highs, air, none = -1 };
    std::function<void (Band)> onGrab, onRelease, onReset;   // a drag's start and end; a double-click
    std::function<void (Band, float seconds)> onDrag;

    void use (const Palette& q) { p = &q; repaint(); }
    void update (const cushion::Reverb& r);
    void showIr (std::vector<float> hz, std::vector<float> t30, const juce::String& name);
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
private:
    juce::Rectangle<float> plotArea() const;
    float topSeconds() const;
    juce::Point<float> markAt (Band) const;
    Band bandNear (juce::Point<float>) const;

    const Palette* p = &paper;
    std::vector<float> t60;           // at log-spaced frequencies, 60 Hz .. 16 kHz
    float tLow = 1, tMid = 1, tHigh = 1, tAir = 1;
    bool irMode = false;
    std::vector<float> irHz, irT30;
    juce::String irName;
    Band hover = none, dragging = none;
    float frozenTop = 0;              // the scale, held still while a point is dragged
};

// the early reflections (left above the line, right below; darker later groups) and the tail's first echo; in
// IR mode, the impulse response's first 150 ms
class ReflectionsView final : public juce::Component
{
public:
    void use (const Palette& q) { p = &q; repaint(); }
    void update (const cushion::Reverb& r);
    void showIr (std::vector<float> left, double sampleRate);
    void paint (juce::Graphics&) override;
private:
    bool irMode = false;
    std::vector<float> ir;
    double irRate = 48000;
    const Palette* p = &paper;
    struct Tap { float ms, gain; int group; };
    std::vector<Tap> left, right;
    float tailMs = 0, predelayMs = 0;
};
} // namespace cushionui

namespace cushionui
{
// A question over the panel (SAVE AS's name, "save over?", "delete?"): the panel dimmed behind it, a raised card
// with a title, a line, an optional name field, and two buttons. A child of the panel, not a window of its own,
// so it shows the same in every host and on the iPad. Return answers yes, Escape no.
class Dialog final : public juce::Component
{
public:
    Dialog (const Palette&, const juce::String& title, const juce::String& message, const juce::String& yes,
            bool withName, const juce::String& name);
    std::function<void (bool yes, juce::String name)> onDone;   // (called once; the dialog may be deleted in it)
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override {}         // (the panel behind takes no clicks)
    void focus();
private:
    void finish (bool yes);
    const Palette& p;
    juce::String title, message;
    juce::TextEditor name;
    bool withName;
    juce::TextButton yesButton, noButton;
    juce::Rectangle<int> card;
};

// the PRESET menu: its items are made again each time it opens (the user's presets may have changed on disk)
class PresetBox final : public juce::ComboBox
{
public:
    std::function<void()> beforeOpening;
    void showPopup() override
    {
        if (beforeOpening) beforeOpening();
        juce::ComboBox::showPopup();
    }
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
    // (cushion-snapshot) the SAVE AS dialog, open over the panel
    void openSaveDialog() { askName(); }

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
    void refreshDisplays();
    void dragBand (cushionui::DecayView::Band, float seconds);
    juce::RangedAudioParameter* bandParam (cushionui::DecayView::Band) const;

    CushionProcessor& proc;
    cushionui::Look look;
    std::vector<std::unique_ptr<Knob>> knobs;
    std::vector<Group> groups;
    Knob* mix = nullptr;
    Knob* output = nullptr;
    cushionui::DecayView decayView;
    cushionui::ReflectionsView reflectionsView;
    juce::Label hint;
    juce::String idleHint;
    juce::TextButton lookButton;
    juce::ComboBox engineBox;
    cushionui::PresetBox presetBox;   // the factory presets (Source/Presets.h), the user's, and save / delete
    juce::TextEditor groupBox;        // GROUP: the takes this Cushion adds its sound to (CushionKeep.h)
    juce::TextButton keepButton;      // KEEP: the last phrase heard, as a take (the group's, with a Group set)
    juce::String shownKeep;           // the keep status last shown in the hint bar
    void showPreset();                // its text: the preset, and "(edited)" once a knob has moved
    void fillPresetMenu();
    void presetChosen (int id);
    void askName();                   // SAVE AS: a name, then (if it is taken) whether to overwrite
    void confirm (const juce::String& title, const juce::String& message, const juce::String& yes,
                  std::function<void()> then);
    void saveAs (const juce::String& name);
    void ask (const juce::String& title, const juce::String& message, const juce::String& yes, bool withName,
              const juce::String& name, std::function<void (juce::String)> then);   // then: on yes, the name
    std::unique_ptr<cushionui::Dialog> dialog;
    juce::StringArray userNames;      // the menu's user presets, as it was last filled
    enum { kUserBase = 1000, kSaveAs = 2001, kSaveOver, kDelete, kShowFolder };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> engineAttachment;
    int shownEngine = -2;             // the engine the displays show (-1 live, else the IR; -2 not yet)
    bool shownIrReady = false;
    cushionui::Theme theme = cushionui::Theme::system;

    cushion::Reverb preview;          // the displays' copy of the room (message thread only)
    cushion::Params shown;
    bool first = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CushionEditor)
};
