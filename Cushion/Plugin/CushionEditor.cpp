#include "CushionEditor.h"

using namespace cushionui;

namespace
{
constexpr int kW = 1060, kH = 480;             // the panel's size at 100%
constexpr float kLoHz = 60.0f, kHiHz = 16000.0f;

juce::Font font (float size, bool bold = false)
{
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
}

// a caption over a display or a group, small capitals in the muted ink
void caption (juce::Graphics& g, const Palette& p, juce::Rectangle<int> r, const juce::String& text)
{
    g.setColour (p.muted);
    g.setFont (font (11.5f, true));
    g.drawText (text, r, juce::Justification::centredLeft);
}

void panel (juce::Graphics& g, const Palette& p, juce::Rectangle<float> r, juce::Colour fill)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (p.border);
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
}
// LOOK is kept per user, not per session (Application Support/Enkerli/Cushion.settings on macOS, ~/.config on
// Linux): one choice for every Cushion, in every host
juce::PropertiesFile::Options settingsFile()
{
    juce::PropertiesFile::Options o;
    o.applicationName = "Cushion";
    o.filenameSuffix = ".settings";
    o.folderName = "Enkerli";
    o.osxLibrarySubFolder = "Application Support";
    return o;
}

juce::String themeName (Theme t) { return t == Theme::light ? "light" : t == Theme::dark ? "dark" : "system"; }

Theme themeFrom (const juce::String& s)
{
    return s == "light" ? Theme::light : s == "dark" ? Theme::dark : Theme::system;
}
} // namespace

// ---------------------------------------------------------------------------------------------------- the look

void Look::use (const Palette& q)
{
    p = &q;
    setColour (juce::ResizableWindow::backgroundColourId, p->bg);
    setColour (juce::Slider::textBoxTextColourId, p->fg);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, p->accent.withAlpha (0.35f));
    setColour (juce::Label::textColourId, p->fg2);
    setColour (juce::Label::textWhenEditingColourId, p->fg);
    setColour (juce::TextEditor::backgroundColourId, p->sunken);
    setColour (juce::TextEditor::outlineColourId, p->borderStrong);
    setColour (juce::TextEditor::focusedOutlineColourId, p->accent);
    setColour (juce::TextButton::buttonColourId, p->sunken);
    setColour (juce::TextButton::textColourOffId, p->fg2);
    setColour (juce::Slider::trackColourId, p->accent);
    setColour (juce::ComboBox::outlineColourId, p->borderStrong);    // (a TextButton's outline, in LookAndFeel_V4)
    setColour (juce::TextButton::textColourOnId, p->fg);
}

void Look::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end,
                             juce::Slider& s)
{
    const auto bounds = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) / 2.0f;
    const auto centre = bounds.getCentre();
    const float track = radius * (s.getProperties().contains ("big") ? 0.13f : 0.15f);
    const float angle = start + pos * (end - start);
    const bool over = s.isMouseOverOrDragging();

    // the face: a sunken well
    g.setColour (p->sunken);
    g.fillEllipse (juce::Rectangle<float> (radius * 2, radius * 2).withCentre (centre).reduced (track * 1.4f));
    // the track, then the value along it
    juce::Path arc;
    arc.addCentredArc (centre.x, centre.y, radius - track / 2, radius - track / 2, 0.0f, start, end, true);
    g.setColour (p->track);
    g.strokePath (arc, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // bipolar knobs (TONE) fill from the middle; the rest from the start
    const bool bipolar = s.getProperties().contains ("bipolar");
    const float from = bipolar ? (start + end) / 2.0f : start;
    juce::Path value;
    value.addCentredArc (centre.x, centre.y, radius - track / 2, radius - track / 2, 0.0f,
                         juce::jmin (from, angle), juce::jmax (from, angle), true);
    g.setColour (over ? p->accent.brighter (0.2f) : p->accent);
    g.strokePath (value, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // the pointer
    const float inner = radius - track * 2.4f;
    const juce::Point<float> tip (centre.x + inner * std::sin (angle), centre.y - inner * std::cos (angle));
    const juce::Point<float> base (centre.x + inner * 0.35f * std::sin (angle), centre.y - inner * 0.35f * std::cos (angle));
    g.setColour (p->fg);
    g.drawLine ({ base, tip }, juce::jmax (2.0f, track * 0.45f));
}

juce::Label* Look::createSliderTextBox (juce::Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (font (13.0f));
    l->setJustificationType (juce::Justification::centred);
    l->setColour (juce::Label::textColourId, p->fg);
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    return l;
}

// ---------------------------------------------------------------------------------------------- decay display

void DecayView::update (const cushion::Reverb& r)
{
    t60.resize (160);
    for (size_t i = 0; i < t60.size(); ++i)
    {
        const float f = kLoHz * std::pow (kHiHz / kLoHz, (float) i / (float) (t60.size() - 1));
        t60[i] = r.decayAt (f);
    }
    r.decayTimes (tLow, tMid, tHigh, tAir);
    repaint();
}

void DecayView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    auto head = area.removeFromTop (20);
    caption (g, *p, head, "DECAY ACROSS FREQUENCY");
    // the legend: the line is what the room does, the dots where the knobs aim
    g.setFont (font (11.0f));
    auto legend = head.removeFromRight (190).toFloat();
    g.setColour (p->accent);
    g.fillRect (legend.getX(), legend.getCentreY() - 1, 14.0f, 2.0f);
    g.setColour (p->muted);
    g.drawText ("the room", legend.withTrimmedLeft (18).withWidth (60), juce::Justification::centredLeft);
    g.setColour (p->warm);
    g.fillEllipse (legend.getX() + 82, legend.getCentreY() - 3.5f, 7, 7);
    g.setColour (p->muted);
    g.drawText ("the knobs' aims", legend.withTrimmedLeft (94), juce::Justification::centredLeft);
    panel (g, *p, area.toFloat(), p->raised);
    auto plot = area.reduced (12).withTrimmedLeft (34).withTrimmedBottom (18).toFloat();
    if (t60.empty()) return;

    float top = 0.5f;
    for (float t : t60) top = juce::jmax (top, t);
    top = std::ceil (top * 1.2f * 2.0f) / 2.0f;                         // (to the next half second)
    auto xOf = [&] (float hz) { return plot.getX() + plot.getWidth() * std::log (hz / kLoHz) / std::log (kHiHz / kLoHz); };
    auto yOf = [&] (float s) { return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, s / top); };

    // grid: seconds across, frequencies down
    g.setFont (font (11.0f));
    const float step = top > 3.0f ? 1.0f : 0.5f;
    for (float s = 0; s <= top + 1e-3f; s += step)
    {
        g.setColour (p->border);
        g.drawHorizontalLine ((int) yOf (s), plot.getX(), plot.getRight());
        g.setColour (p->muted);
        g.drawText (juce::String (s, 1) + " s", juce::Rectangle<float> (plot.getX() - 40, yOf (s) - 7, 36, 14),
                    juce::Justification::centredRight);
    }
    for (float hz : { 100.0f, 1000.0f, 10000.0f })
    {
        g.setColour (p->border);
        g.drawVerticalLine ((int) xOf (hz), plot.getY(), plot.getBottom());
        g.setColour (p->muted);
        g.drawText (hz >= 1000 ? juce::String ((int) (hz / 1000)) + " kHz" : juce::String ((int) hz) + " Hz",
                    juce::Rectangle<float> (xOf (hz) - 30, plot.getBottom() + 3, 60, 14), juce::Justification::centred);
    }

    // the curve: what the lines actually lose, per pass, at each frequency
    juce::Path curve, fill;
    for (size_t i = 0; i < t60.size(); ++i)
    {
        const float x = plot.getX() + plot.getWidth() * (float) i / (float) (t60.size() - 1), y = yOf (t60[i]);
        if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, plot.getBottom()); }
        else curve.lineTo (x, y);
        fill.lineTo (x, y);
    }
    fill.lineTo (plot.getRight(), plot.getBottom());
    fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (p->accent.withAlpha (0.28f), 0, plot.getY(),
                                            p->accent.withAlpha (0.02f), 0, plot.getBottom(), false));
    g.fillPath (fill);
    g.setColour (p->accent);
    g.strokePath (curve, juce::PathStrokeType (2.0f));

    // the four targets: where DECAY, LOW DECAY and WARMTH aim
    struct Mark { float hz, t; const char* name; };
    const Mark marks[] = { { 90, tLow, "LOWS" }, { 707, tMid, "MIDS" }, { 3000, tHigh, "HIGHS" }, { 10000, tAir, "AIR" } };
    for (const auto& m : marks)
    {
        const float x = xOf (m.hz), y = yOf (m.t);
        g.setColour (p->warm);
        g.fillEllipse (x - 3.5f, y - 3.5f, 7, 7);
        g.setColour (p->fg2);
        g.setFont (font (11.0f, true));
        g.drawText (juce::String (m.name) + " " + juce::String (m.t, 2),
                    juce::Rectangle<float> (x - 45, y - 20, 90, 14), juce::Justification::centred);
    }
}

// ---------------------------------------------------------------------------------------- reflections display

void ReflectionsView::update (const cushion::Reverb& r)
{
    left.clear(); right.clear();
    for (int side = 0; side < 2; ++side)
        for (int t = 0; t < r.earlyCount(); ++t)
        {
            Tap tp {};
            r.earlyTap (side, t, tp.ms, tp.gain, tp.group);
            (side == 0 ? left : right).push_back (tp);
        }
    tailMs = r.tailStartMs();
    predelayMs = r.params().predelay;
    repaint();
}

void ReflectionsView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    caption (g, *p, area.removeFromTop (20), "EARLY REFLECTIONS (L ABOVE, R BELOW), AND THE TAIL");
    panel (g, *p, area.toFloat(), p->raised);
    auto plot = area.reduced (12).withTrimmedBottom (18).toFloat();
    if (left.empty()) return;

    float last = tailMs;
    float peak = 1e-6f;
    for (const auto* v : { &left, &right })
        for (const auto& t : *v) { last = juce::jmax (last, t.ms); peak = juce::jmax (peak, std::fabs (t.gain)); }
    const float range = std::ceil (last * 1.15f / 20.0f) * 20.0f;
    auto xOf = [&] (float ms) { return plot.getX() + plot.getWidth() * ms / range; };
    const float mid = plot.getCentreY(), half = plot.getHeight() / 2.0f - 2.0f;

    // the tail, from its first echo on: a soft wash that grows (its density rises with each pass)
    const float xt = xOf (tailMs);
    g.setGradientFill (juce::ColourGradient (p->accent.withAlpha (0.05f), xt, 0,
                                            p->accent.withAlpha (0.22f), plot.getRight(), 0, false));
    g.fillRect (juce::Rectangle<float> (xt, plot.getY(), plot.getRight() - xt, plot.getHeight()));
    g.setColour (p->accent);
    const float dash[] = { 4.0f, 3.0f };
    g.drawDashedLine ({ xt, plot.getY(), xt, plot.getBottom() }, dash, 2, 1.2f);
    g.setFont (font (11.0f, true));
    g.drawText ("tail", juce::Rectangle<float> (xt + 4, plot.getY(), 60, 14), juce::Justification::centredLeft);

    // the axis, and the time scale
    g.setColour (p->border);
    g.drawHorizontalLine ((int) mid, plot.getX(), plot.getRight());
    g.setFont (font (11.0f));
    for (float ms = 0; ms <= range + 1e-3f; ms += (range > 120 ? 40.0f : 20.0f))
    {
        // (the first and last labels kept inside the frame)
        const bool firstTick = ms < 1e-3f, lastTick = ms > range - 1e-3f;
        auto r = juce::Rectangle<float> (xOf (ms) - 24, plot.getBottom() + 3, 48, 14);
        if (firstTick) r.setX (xOf (ms));
        if (lastTick) r.setX (xOf (ms) - 48);
        g.setColour (p->muted);
        g.drawText (juce::String ((int) ms) + " ms", r, firstTick ? juce::Justification::centredLeft
                                                     : lastTick ? juce::Justification::centredRight : juce::Justification::centred);
    }

    // the reflections: each a stem, its height its level; the later groups darker (more bounces on fabric)
    const juce::Colour groupColour[3] = { p->fg, p->fg2.interpolatedWith (p->warm, 0.45f),
                                          p->warm.darker (0.25f) };
    for (int side = 0; side < 2; ++side)
        for (const auto& t : side == 0 ? left : right)
        {
            const float x = xOf (t.ms), len = half * std::sqrt (std::fabs (t.gain) / peak);   // (sqrt: the small ones show)
            g.setColour (groupColour[juce::jlimit (0, 2, t.group)].withAlpha (0.9f));
            g.drawLine (x, mid, x, side == 0 ? mid - len : mid + len, 1.6f);
        }
    // the pre-delay: a bracket on the axis, from the input to the room's first answer
    if (predelayMs > 0.5f)
    {
        const float xp = xOf (predelayMs);
        g.setColour (p->muted);
        g.drawLine (plot.getX(), mid, xp, mid, 3.0f);
        g.drawLine (xp, mid - 5, xp, mid + 5, 1.2f);
        g.setFont (font (11.0f));
        g.drawText ("pre-delay", juce::Rectangle<float> (plot.getX(), mid + 4, 80, 14), juce::Justification::centredLeft);
    }
}

// -------------------------------------------------------------------------------------------------- the editor

CushionEditor::Knob& CushionEditor::add (const juce::String& id, const juce::String& name, const juce::String& hintText, bool big)
{
    auto k = std::make_unique<Knob>();
    k->slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    k->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, big ? 90 : 76, 18);
    k->slider.setPopupDisplayEnabled (false, false, nullptr);
    // Shift while dragging: fine steps (velocity mode, slowed), as most plugins do; JUCE's default is Ctrl/Alt/Cmd
    k->slider.setVelocityModeParameters (0.35, 1, 0.0, true, juce::ModifierKeys::shiftModifier);
    k->slider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    if (big) k->slider.getProperties().set ("big", true);
    k->name.setText (name, juce::dontSendNotification);
    k->name.setFont (font (big ? 14.0f : 12.5f, true));
    k->name.setJustificationType (juce::Justification::centred);
    k->hint = name + ": " + hintText;
    k->slider.getProperties().set ("hint", k->hint);
    k->name.getProperties().set ("hint", k->hint);
    k->name.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (k->slider);
    addAndMakeVisible (k->name);
    k->attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.state, id, k->slider);
    if (auto* prm = proc.state.getParameter (id))      // the unit after the value: 1.10 s, 6.0 ms, 60%, 0.90x
    {
        const auto unit = prm->getLabel();
        k->slider.setTextValueSuffix (unit.isEmpty() || unit == "%" || unit == "x" ? unit : " " + unit);
    }
    knobs.push_back (std::move (k));
    return *knobs.back();
}

CushionEditor::CushionEditor (CushionProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);

    auto& size = add ("size", "Size", "a booth to a large rehearsal room. Scales every delay, 0.6x to 1.5x: the "
                                      "reflections spread out, and the tail's grain gets finer.");
    auto& room = add ("seed", "Room", "another room of the same kind: new reflection times, delay lengths and "
                                      "signs. The same character, other details.");
    auto& pre = add ("predelay", "Pre-delay", "silence before the room answers. A little keeps the attack clear "
                                              "of the reflections.");
    auto& decay = add ("decay", "Decay", "how long the mids (500 Hz to 1 kHz) take to fall by 60 dB.");
    auto& low = add ("low", "Low Decay", "the lows' decay against the mids'. Under 1, the wood panels take some "
                                         "bass, so a small room doesn't boom.");
    auto& warmth = add ("warmth", "Warmth", "carpet and fabric: how much sooner the highs and the air die than "
                                            "the mids. It also darkens the later reflections.");
    auto& early = add ("early", "Early", "the early reflections' level: the near walls. They go to the output "
                                         "only, never into the tail (their pattern would colour it).");
    auto& diff = add ("diffusion", "Diffusion", "smears each group of reflections: 0 distinct taps, 100 soft bursts.");
    auto& motion = add ("motion", "Motion", "the tail's mixing turns slowly, so no resonance stays put. No delay "
                                            "changes length: a held chord keeps its pitch.");
    auto& width = add ("width", "Width", "the wet's stereo width. 0 is mono.");
    auto& tone = add ("tone", "Tone", "tilts the wet, darker to brighter: up to 3 dB at 250 Hz and 6 dB at 2.5 kHz.");
    tone.slider.getProperties().set ("bipolar", true);
    auto& m = add ("mix", "Mix", "the wet against the dry, at equal power. The right amount is often one you "
                                 "barely notice.", true);
    mix = &m;

    groups = { { "ROOM", { &size, &room, &pre }, {} },
               { "DECAY", { &decay, &low, &warmth }, {} },
               { "REFLECTIONS", { &early, &diff }, {} },
               { "SPACE", { &motion, &width, &tone }, {} } };

    decayView.getProperties().set ("hint", juce::String ("The decay time at each frequency, as the room now stands: "
        "read back from what each delay line loses on each pass. The dots are where LOW DECAY, DECAY and WARMTH aim."));
    reflectionsView.getProperties().set ("hint", juce::String ("The early reflections, each one a stem (its height, "
        "its level; the later ones darker, after more fabric). The shaded part is the tail, from its first echo."));
    addAndMakeVisible (decayView);
    addAndMakeVisible (reflectionsView);

    idleHint = "Point at a control to see what it does. Double-click a knob for its default; drag with Shift for fine steps.";
    hint.setText (idleHint, juce::dontSendNotification);
    hint.setFont (font (13.0f));
    hint.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (hint);

    // LOOK: Auto (the system's setting), Light, Dark; a click moves to the next
    lookButton.getProperties().set ("hint", juce::String ("Look: Auto follows the system's light or dark setting; "
        "Light and Dark stay as they are. One choice for every Cushion, remembered."));
    lookButton.onClick = [this]
    {
        setTheme (theme == cushionui::Theme::system ? cushionui::Theme::light
                  : theme == cushionui::Theme::light ? cushionui::Theme::dark : cushionui::Theme::system, true);
    };
    addAndMakeVisible (lookButton);
    {
        juce::PropertiesFile settings (settingsFile());
        theme = themeFrom (settings.getValue ("look", "system"));
    }
    juce::Desktop::getInstance().addDarkModeSettingListener (this);
    applyTheme();

    // double-click: the parameter's default
    for (auto& k : knobs)
        for (auto* prm : proc.getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
                if (rp->getName (64) == k->name.getText())
                    k->slider.setDoubleClickReturnValue (true, rp->convertFrom0to1 (rp->getDefaultValue()));

    addMouseListener (this, true);
    preview.prepare (48000.0);
    setResizable (true, true);
    setResizeLimits (kW * 3 / 4, kH * 3 / 4, kW * 3 / 2, kH * 3 / 2);
    if (auto* c = getConstrainer()) c->setFixedAspectRatio ((double) kW / (double) kH);
    setSize (kW, kH);
    timerCallback();
    startTimerHz (15);
}

CushionEditor::~CushionEditor()
{
    juce::Desktop::getInstance().removeDarkModeSettingListener (this);
    removeMouseListener (this);
    setLookAndFeel (nullptr);
}

void CushionEditor::timerCallback()
{
    const auto p = proc.readParams();
    if (! first && ! cushion::Reverb::differs (p, shown)) return;
    first = false;
    shown = p;
    preview.setParams (p);
    decayView.update (preview);
    reflectionsView.update (preview);
}

void CushionEditor::showHint (juce::Component* over)
{
    for (auto* c = over; c != nullptr && c != this; c = c->getParentComponent())
        if (c->getProperties().contains ("hint"))
        {
            hint.setText (c->getProperties()["hint"].toString(), juce::dontSendNotification);
            return;
        }
    hint.setText (idleHint, juce::dontSendNotification);
}

void CushionEditor::setTheme (cushionui::Theme t, bool remember)
{
    theme = t;
    if (remember)
    {
        juce::PropertiesFile settings (settingsFile());
        settings.setValue ("look", themeName (t));
        settings.saveIfNeeded();
    }
    applyTheme();
}

void CushionEditor::darkModeSettingChanged()
{
    if (theme == cushionui::Theme::system) applyTheme();
}

void CushionEditor::applyTheme()
{
    const bool dark = theme == cushionui::Theme::dark
                      || (theme == cushionui::Theme::system && juce::Desktop::getInstance().isDarkModeActive());
    const auto& pal = dark ? cushionui::warmDark : cushionui::paper;
    look.use (pal);
    decayView.use (pal);
    reflectionsView.use (pal);
    for (auto& k : knobs) k->name.setColour (juce::Label::textColourId, pal.fg2);
    hint.setColour (juce::Label::textColourId, pal.fg2);
    lookButton.setButtonText (theme == cushionui::Theme::light ? "Look: Light"
                              : theme == cushionui::Theme::dark ? "Look: Dark" : "Look: Auto");
    sendLookAndFeelChange();          // (the knobs' value boxes take the new ink)
    repaint();
}

void CushionEditor::mouseEnter (const juce::MouseEvent& e) { showHint (e.eventComponent); }
void CushionEditor::mouseExit (const juce::MouseEvent&) { showHint (getComponentAt (getMouseXYRelative())); }

void CushionEditor::paint (juce::Graphics& g)
{
    const auto& pal = look.palette();
    g.fillAll (pal.bg);
    const float s = (float) getWidth() / (float) kW;
    // the title
    g.setColour (pal.fg);
    g.setFont (font (26.0f * s, true));
    g.drawText ("Cushion", juce::Rectangle<float> (24 * s, 12 * s, 200 * s, 34 * s), juce::Justification::centredLeft);
    g.setColour (pal.muted);
    g.setFont (font (13.5f * s));
    g.drawText ("a warm room for wind and voice sections: carpet, fabric, wood",
                juce::Rectangle<float> (150 * s, 16 * s, 600 * s, 28 * s), juce::Justification::centredLeft);
    // the groups
    for (const auto& gr : groups)
    {
        panel (g, pal, gr.area.toFloat(), pal.raised);
        caption (g, pal, gr.area.withHeight ((int) (24 * s)).withTrimmedLeft ((int) (12 * s)), gr.title);
    }
    // the mix's own well
    if (mix != nullptr)
    {
        auto r = mix->slider.getBounds().getUnion (mix->name.getBounds()).expanded ((int) (10 * s)).toFloat();
        panel (g, pal, r, pal.raised);
    }
    // the hint bar
    panel (g, pal, hint.getBounds().toFloat().expanded (4 * s, 2 * s), pal.sunken);
}

void CushionEditor::resized()
{
    const float s = (float) getWidth() / (float) kW;
    auto px = [s] (int v) { return juce::roundToInt ((float) v * s); };
    auto area = getLocalBounds();
    area.removeFromTop (px (56));
    lookButton.setBounds (juce::Rectangle<int> (getWidth() - px (24) - px (112), px (15), px (112), px (26)));
    hint.setBounds (area.removeFromBottom (px (44)).reduced (px (28), px (10)));
    area.reduce (px (24), 0);
    area.removeFromBottom (px (6));

    // the displays, left
    auto left = area.removeFromLeft (px (370));
    decayView.setBounds (left.removeFromTop (left.getHeight() * 55 / 100));
    left.removeFromTop (px (12));
    reflectionsView.setBounds (left);
    area.removeFromLeft (px (24));

    // MIX, right
    auto mixArea = area.removeFromRight (px (140)).reduced (px (10), 0);
    area.removeFromRight (px (16));
    {
        auto r = mixArea.withSizeKeepingCentre (mixArea.getWidth(), px (190));
        mix->name.setBounds (r.removeFromTop (px (22)));
        mix->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, px (90), px (20));
        mix->slider.setBounds (r);
    }

    // the four groups, two by two
    const int gap = px (14);
    const int colW = (area.getWidth() - gap) / 2, rowH = (area.getHeight() - gap) / 2;
    for (size_t i = 0; i < groups.size(); ++i)
    {
        const int col = (int) (i % 2), row = (int) (i / 2);
        auto& gr = groups[i];
        gr.area = juce::Rectangle<int> (area.getX() + col * (colW + gap), area.getY() + row * (rowH + gap), colW, rowH);
        auto inner = gr.area.reduced (px (8), px (8)).withTrimmedTop (px (18));
        const int slots = 3, w = inner.getWidth() / slots;
        int x = inner.getX() + (slots - (int) gr.knobs.size()) * w / 2;    // (two knobs: centred)
        // each knob a block (its name, the dial, its value), the blocks centred in the group
        const int dial = juce::jmin (w - px (10), inner.getHeight() - px (52)), nameH = px (20), valueH = px (20);
        const int blockH = nameH + dial + valueH;
        for (auto* k : gr.knobs)
        {
            auto cell = juce::Rectangle<int> (x, inner.getY(), w, inner.getHeight()).withSizeKeepingCentre (w, blockH);
            x += w;
            k->name.setBounds (cell.removeFromTop (nameH));
            k->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, w - px (4), valueH);
            k->slider.setBounds (cell);
        }
    }
    repaint();
}
