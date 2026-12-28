#include "CushionEditor.h"
#include "Analysis.h"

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
    setColour (juce::ComboBox::backgroundColourId, p->sunken);
    setColour (juce::ComboBox::textColourId, p->fg);
    setColour (juce::ComboBox::arrowColourId, p->fg2);
    setColour (juce::ComboBox::focusedOutlineColourId, p->accent);
    setColour (juce::PopupMenu::backgroundColourId, p->raised);
    setColour (juce::PopupMenu::textColourId, p->fg);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, p->accent.withAlpha (0.2f));
    setColour (juce::PopupMenu::highlightedTextColourId, p->fg);
    setColour (juce::PopupMenu::headerTextColourId, p->muted);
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

juce::PopupMenu::Options Look::getOptionsForComboBoxPopupMenu (juce::ComboBox& box, juce::Label& label)
{
    auto options = LookAndFeel_V4::getOptionsForComboBoxPopupMenu (box, label);
   #if JUCE_IOS
    // (DrawnQurve met the same thing, 2026-03, and swapped its menu for buttons; Cushion's PRESET menu is too
    // long for that, so the menu is drawn as a child of the panel instead of in a window of its own)
    if (auto* panel = box.getTopLevelComponent())
        options = options.withParentComponent (panel);
   #endif
    return options;
}

// ---------------------------------------------------------------------------------------------- decay display

void DecayView::update (const cushion::Reverb& r)
{
    irMode = false;
    t60.resize (160);
    for (size_t i = 0; i < t60.size(); ++i)
    {
        const float f = kLoHz * std::pow (kHiHz / kLoHz, (float) i / (float) (t60.size() - 1));
        t60[i] = r.decayAt (f);
    }
    r.decayTimes (tLow, tMid, tHigh, tAir);
    repaint();
}

void DecayView::showIr (std::vector<float> hz, std::vector<float> t30, const juce::String& name)
{
    irMode = true;
    irHz = std::move (hz); irT30 = std::move (t30); irName = name;
    hover = dragging = none;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    repaint();
}

juce::Rectangle<float> DecayView::plotArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop (20);
    return area.reduced (12).withTrimmedLeft (34).withTrimmedBottom (18).toFloat();
}

float DecayView::topSeconds() const
{
    if (dragging != none && frozenTop > 0) return frozenTop;
    float top = 0.5f;
    if (irMode) for (float t : irT30) top = juce::jmax (top, t);
    else for (float t : t60) top = juce::jmax (top, t);
    if (! irMode) top = std::max ({ top, tLow, tMid, tHigh, tAir });
    return std::ceil (top * 1.2f * 2.0f) / 2.0f;                       // (to the next half second)
}

namespace
{
constexpr float kBandHz[4] = { 90.0f, 707.0f, 3000.0f, 10000.0f };
const char* const kBandName[4] = { "LOWS", "MIDS", "HIGHS", "AIR" };
}

juce::Point<float> DecayView::markAt (Band b) const
{
    const auto plot = plotArea();
    const float t[4] = { tLow, tMid, tHigh, tAir };
    const float x = plot.getX() + plot.getWidth() * std::log (kBandHz[b] / kLoHz) / std::log (kHiHz / kLoHz);
    const float y = plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, t[b] / topSeconds());
    return { x, y };
}

DecayView::Band DecayView::bandNear (juce::Point<float> pt) const
{
    if (irMode || t60.empty()) return none;
    Band best = none;
    float bestD = 14.0f;                                                 // (a finger's width, about)
    for (int b = 0; b < 4; ++b)
    {
        const float d = markAt ((Band) b).getDistanceFrom (pt);
        if (d < bestD) { bestD = d; best = (Band) b; }
    }
    return best;
}

void DecayView::mouseMove (const juce::MouseEvent& e)
{
    const auto b = bandNear (e.position);
    if (b != hover) { hover = b; repaint(); }
    setMouseCursor (b != none ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void DecayView::mouseExit (const juce::MouseEvent&)
{
    if (hover != none && dragging == none) { hover = none; repaint(); }
}

void DecayView::mouseDown (const juce::MouseEvent& e)
{
    dragging = bandNear (e.position);
    if (dragging == none) return;
    frozenTop = topSeconds();
    frozenTop = juce::jmax (frozenTop, 2.0f);                           // (room to drag upwards)
    if (onGrab) onGrab (dragging);
    mouseDrag (e);
}

void DecayView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging == none) return;
    const auto plot = plotArea();
    const float seconds = frozenTop * juce::jlimit (0.0f, 1.0f, (plot.getBottom() - e.position.y) / plot.getHeight());
    if (onDrag) onDrag (dragging, juce::jmax (0.05f, seconds));
}

void DecayView::mouseUp (const juce::MouseEvent&)
{
    if (dragging == none) return;
    if (onRelease) onRelease (dragging);
    dragging = none;
    frozenTop = 0;
    repaint();
}

void DecayView::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto b = bandNear (e.position);
    if (b != none && onReset) onReset (b);
}

void DecayView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    auto head = area.removeFromTop (20);
    caption (g, *p, head, irMode ? "DECAY, THE IR" : "DECAY ACROSS FREQUENCY");
    // the legend: the line is what the room does, the dots where the knobs aim (and what to drag)
    g.setFont (font (11.0f));
    auto legend = head.removeFromRight (190).toFloat();
    g.setColour (p->accent);
    g.fillRect (legend.getX(), legend.getCentreY() - 1, 14.0f, 2.0f);
    g.setColour (p->muted);
    if (irMode)
    {
        g.drawText ("T30 measured per octave", legend.withTrimmedLeft (18), juce::Justification::centredLeft);
    }
    else
    {
        g.drawText ("the room", legend.withTrimmedLeft (18).withWidth (60), juce::Justification::centredLeft);
        g.setColour (p->warm);
        g.fillEllipse (legend.getX() + 82, legend.getCentreY() - 3.5f, 7, 7);
        g.setColour (p->muted);
        g.drawText ("drag to set", legend.withTrimmedLeft (94), juce::Justification::centredLeft);
    }
    panel (g, *p, area.toFloat(), p->raised);
    const auto plot = plotArea();
    if (irMode ? irT30.empty() : t60.empty())
    {
        if (irMode)
        {
            g.setColour (p->muted);
            g.drawText ("rendering the impulse response...", plot, juce::Justification::centred);
        }
        return;
    }

    const float top = topSeconds();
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

    // the curve: what the lines actually lose, per pass, at each frequency (or the IR's octaves, joined)
    juce::Path curve, fill;
    const size_t count = irMode ? irT30.size() : t60.size();
    for (size_t i = 0; i < count; ++i)
    {
        const float x = irMode ? xOf (irHz[i]) : plot.getX() + plot.getWidth() * (float) i / (float) (t60.size() - 1);
        const float y = yOf (irMode ? irT30[i] : t60[i]);
        if (i == 0) { curve.startNewSubPath (x, y); fill.startNewSubPath (x, plot.getBottom()); }
        else curve.lineTo (x, y);
        fill.lineTo (x, y);
    }
    fill.lineTo (curve.getCurrentPosition().x, plot.getBottom());
    fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (p->accent.withAlpha (0.28f), 0, plot.getY(),
                                            p->accent.withAlpha (0.02f), 0, plot.getBottom(), false));
    g.fillPath (fill);
    g.setColour (p->accent);
    g.strokePath (curve, juce::PathStrokeType (2.0f));

    if (irMode)
    {
        for (size_t i = 0; i < irT30.size(); ++i)
        {
            g.setColour (p->accent);
            g.fillEllipse (xOf (irHz[i]) - 3, yOf (irT30[i]) - 3, 6, 6);
        }
        g.setColour (p->fg2);
        g.setFont (font (11.0f, true));
        g.drawText (irName, plot.reduced (6, 2), juce::Justification::topRight);
        return;
    }

    // the four targets: where DECAY, LOW DECAY, WARMTH and AIR DECAY aim; handles to drag
    const float t[4] = { tLow, tMid, tHigh, tAir };
    for (int b = 0; b < 4; ++b)
    {
        const auto m = markAt ((Band) b);
        const bool lit = b == hover || b == dragging;
        const float r = lit ? 6.0f : 4.5f;
        if (lit)
        {
            g.setColour (p->warm.withAlpha (0.25f));
            g.fillEllipse (m.x - 11, m.y - 11, 22, 22);
        }
        g.setColour (p->warm);
        g.fillEllipse (m.x - r, m.y - r, 2 * r, 2 * r);
        g.setColour (p->raised);
        g.drawEllipse (m.x - r, m.y - r, 2 * r, 2 * r, 1.2f);
        g.setColour (p->fg2);
        g.setFont (font (11.0f, true));
        g.drawText (juce::String (kBandName[b]) + " " + juce::String (t[b], 2),
                    juce::Rectangle<float> (m.x - 45, m.y - 22, 90, 14), juce::Justification::centred);
    }
}

// ---------------------------------------------------------------------------------------- reflections display

void ReflectionsView::update (const cushion::Reverb& r)
{
    irMode = false;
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

void ReflectionsView::showIr (std::vector<float> l, double sampleRate)
{
    irMode = true;
    ir = std::move (l);
    irRate = sampleRate;
    repaint();
}

void ReflectionsView::paint (juce::Graphics& g)
{
    auto area = getLocalBounds();
    caption (g, *p, area.removeFromTop (20), irMode ? "THE IMPULSE RESPONSE: ITS FIRST 150 MS (LEFT)"
                                                    : "EARLY REFLECTIONS (L ABOVE, R BELOW), AND THE TAIL");
    panel (g, *p, area.toFloat(), p->raised);
    auto plot = area.reduced (12).withTrimmedBottom (18).toFloat();
    if (irMode)
    {
        // each pixel column: the loudest sample in it, up and down (sqrt: the small ones show)
        const float range = 150.0f;
        const float mid = plot.getCentreY(), half = plot.getHeight() / 2.0f - 2.0f;
        g.setColour (p->border);
        g.drawHorizontalLine ((int) mid, plot.getX(), plot.getRight());
        g.setFont (font (11.0f));
        for (float ms = 0; ms <= range + 1e-3f; ms += 50.0f)
        {
            const float x = plot.getX() + plot.getWidth() * ms / range;
            g.setColour (p->muted);
            g.drawText (juce::String ((int) ms) + " ms", juce::Rectangle<float> (ms < 1 ? x : x - 48, plot.getBottom() + 3, 48, 14),
                        ms < 1 ? juce::Justification::centredLeft : juce::Justification::centredRight);
        }
        if (ir.empty()) return;
        const size_t n = std::min (ir.size(), (size_t) (range * 0.001 * irRate));
        float peak = 1e-9f;
        for (size_t i = 0; i < n; ++i) peak = juce::jmax (peak, std::fabs (ir[i]));
        const int cols = juce::jmax (1, (int) plot.getWidth());
        g.setColour (p->accent);
        for (int c = 0; c < cols; ++c)
        {
            const size_t i0 = n * (size_t) c / (size_t) cols, i1 = juce::jmax (i0 + 1, n * (size_t) (c + 1) / (size_t) cols);
            float hi = 0, lo = 0;
            for (size_t i = i0; i < i1 && i < n; ++i) { hi = juce::jmax (hi, ir[i]); lo = juce::jmin (lo, ir[i]); }
            const float x = plot.getX() + (float) c + 0.5f;
            g.drawLine (x, mid - half * std::sqrt (hi / peak), x, mid + half * std::sqrt (-lo / peak), 1.0f);
        }
        return;
    }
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

// -------------------------------------------------------------------------------------------------- a question

Dialog::Dialog (const Palette& pal, const juce::String& t, const juce::String& m, const juce::String& yes, bool wn,
                const juce::String& initial)
    : p (pal), title (t), message (m), withName (wn)
{
    setWantsKeyboardFocus (true);
    yesButton.setButtonText (yes);
    noButton.setButtonText ("Cancel");
    yesButton.onClick = [this] { finish (true); };
    noButton.onClick = [this] { finish (false); };
    yesButton.setColour (juce::TextButton::buttonColourId, p.accent);
    yesButton.setColour (juce::TextButton::textColourOffId, p.raised);
    addAndMakeVisible (yesButton);
    addAndMakeVisible (noButton);
    if (withName)
    {
        name.setText (initial, false);
        name.setFont (font (15.0f));
        name.setJustification (juce::Justification::centredLeft);
        name.setIndents (8, 0);
        name.onReturnKey = [this] { finish (true); };
        name.onEscapeKey = [this] { finish (false); };
        addAndMakeVisible (name);
    }
}

void Dialog::focus()
{
    if (withName) { name.grabKeyboardFocus(); name.selectAll(); }
    else grabKeyboardFocus();
}

void Dialog::finish (bool yes)
{
    if (auto done = std::move (onDone)) { onDone = nullptr; done (yes, name.getText()); }
}

bool Dialog::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::returnKey) { finish (true); return true; }
    if (k == juce::KeyPress::escapeKey) { finish (false); return true; }
    return false;
}

void Dialog::resized()
{
    const float s = (float) getWidth() / (float) kW;
    auto px = [s] (int v) { return juce::roundToInt ((float) v * s); };
    card = getLocalBounds().withSizeKeepingCentre (px (420), px (withName ? 176 : 140));
    auto r = card.reduced (px (20), px (16));
    r.removeFromTop (px (56));                          // the title and the line
    if (withName) name.setBounds (r.removeFromTop (px (32)));
    auto buttons = r.removeFromBottom (px (30));
    yesButton.setBounds (buttons.removeFromRight (px (110)));
    buttons.removeFromRight (px (10));
    noButton.setBounds (buttons.removeFromRight (px (96)));
}

void Dialog::paint (juce::Graphics& g)
{
    const float s = (float) getWidth() / (float) kW;
    g.fillAll (p.bg.withAlpha (0.6f));
    auto c = card.toFloat();
    g.setColour (juce::Colours::black.withAlpha (0.12f));
    g.fillRoundedRectangle (c.translated (0, 3 * s).expanded (2 * s), 8.0f);
    g.setColour (p.raised);
    g.fillRoundedRectangle (c, 8.0f);
    g.setColour (p.borderStrong);
    g.drawRoundedRectangle (c.reduced (0.5f), 8.0f, 1.0f);
    auto r = card.reduced ((int) (20 * s), (int) (16 * s));
    g.setColour (p.fg);
    g.setFont (font (16.0f * s, true));
    g.drawText (title, r.removeFromTop ((int) (24 * s)), juce::Justification::centredLeft);
    g.setColour (p.fg2);
    g.setFont (font (13.5f * s));
    g.drawFittedText (message, r.removeFromTop ((int) (28 * s)), juce::Justification::centredLeft, 2);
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
    k->slider.getProperties().set ("id", id);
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
    auto& air = add ("air", "Air Decay", "the air's decay (around 10 kHz) against what WARMTH gives it: under 1 "
                                         "it dies sooner still, over 1 it lingers.");
    auto& early = add ("early", "Early", "the early reflections' level: the near walls. They go to the output "
                                         "only, never into the tail (their pattern would colour it).");
    auto& diff = add ("diffusion", "Diffusion", "smears each group of reflections: 0 distinct taps, 100 soft bursts.");
    auto& motion = add ("motion", "Motion", "the tail's mixing turns slowly, so no resonance stays put. No delay "
                                            "changes length: a held chord keeps its pitch.");
    auto& width = add ("width", "Width", "the wet's stereo width: 0 mono, 100 as the room made it, up to 200 wider "
                                         "still (its sides raised). The mono sum stays the same at any width.");
    auto& tone = add ("tone", "Tone", "tilts the wet, darker to brighter: up to 3 dB at 250 Hz and 6 dB at 2.5 kHz.");
    tone.slider.getProperties().set ("bipolar", true);
    auto& m = add ("mix", "Mix", "the wet against the dry, at equal power. The right amount is often one you "
                                 "barely notice.", true);
    mix = &m;
    output = &add ("output", "Output", "the whole output's level, after MIX. Mixing at equal power, Cushion would "
                                       "sound a little softer than the dry sound: the default (+1.5 dB) makes up for it.");
    output->slider.getProperties().set ("bipolar", true);

    groups = { { "ROOM", { &size, &room, &pre }, {} },
               { "DECAY", { &decay, &low, &warmth, &air }, {} },
               { "REFLECTIONS", { &early, &diff }, {} },
               { "SPACE", { &motion, &width, &tone }, {} } };

    decayView.getProperties().set ("hint", juce::String ("The decay time at each frequency, read back from what each "
        "delay line loses on each pass. Drag a dot up or down: LOWS sets LOW DECAY, MIDS sets DECAY, HIGHS sets "
        "WARMTH, AIR sets AIR DECAY. Double-click a dot for its default."));
    decayView.onGrab = [this] (DecayView::Band b) { if (auto* prm = bandParam (b)) prm->beginChangeGesture(); };
    decayView.onRelease = [this] (DecayView::Band b) { if (auto* prm = bandParam (b)) prm->endChangeGesture(); };
    decayView.onDrag = [this] (DecayView::Band b, float seconds) { dragBand (b, seconds); };
    decayView.onReset = [this] (DecayView::Band b)
    {
        if (auto* prm = bandParam (b))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost (prm->getDefaultValue());
            prm->endChangeGesture();
            refreshDisplays();
        }
    };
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

    // ENGINE: the live reverb, or an impulse response to compare it with
    if (auto* prm = dynamic_cast<juce::AudioParameterChoice*> (proc.state.getParameter ("engine")))
        engineBox.addItemList (prm->choices, 1);
    engineBox.getProperties().set ("hint", juce::String ("Engine: Cushion as it plays live, or an impulse response "
        "to compare it with (Cushion's earlier voicings, Vane's Room, Schroeder's 1962 reverberator, decaying noise), "
        "each at Cushion's level. With an IR, only MIX, PRE-DELAY, WIDTH, TONE and OUTPUT act."));
    engineAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (proc.state, "engine", engineBox);
    addAndMakeVisible (engineBox);

    // PRESET: the factory presets, then the user's own; choosing one sets every knob (MIX and OUTPUT too). Below
    // them: save the knobs as a new preset, over the current one, or delete it
    presetBox.getProperties().set ("hint", juce::String ("Preset: rooms of the same kind, from a practice booth to "
        "a softened chapel, a few uses, and your own. Each sets every knob, MIX and OUTPUT too. Save yours from "
        "this menu."));
    presetBox.beforeOpening = [this] { fillPresetMenu(); };
    presetBox.onChange = [this]
    {
        const int id = presetBox.getSelectedId();
        if (id != 0) presetChosen (id);
    };
    fillPresetMenu();
    addAndMakeVisible (presetBox);

    // GROUP: a name shared with the pieces this Cushion plays with (Horns, RND...). Cushion adds its sound only to
    // that group's takes, and to takes with no group whose sound it heard. Empty: every take whose sound it heard.
    groupBox.setTextToShowWhenEmpty ("Group: none", juce::Colours::grey);
    groupBox.setText (proc.group(), juce::dontSendNotification);
    groupBox.setInputRestrictions (40);
    groupBox.setJustification (juce::Justification::centredLeft);
    groupBox.getProperties().set ("hint", juce::String ("Group: a name you give the pieces that play together, "
        "such as Horns. A Keep in that group gets this Cushion's sound; so does a Keep with no group, when Cushion "
        "heard that take. Empty: no group."));
    groupBox.onTextChange = [this] { proc.setGroup (groupBox.getText()); };
    addAndMakeVisible (groupBox);

    // KEEP: the last phrase Cushion heard (since a sound or note after two seconds of quiet), as a take of its own,
    // with its room's tail and the MIDI it was sent; with a Group, the group's take, and its members add their parts.
    keepButton.setButtonText ("Keep");
    keepButton.getProperties().set ("hint", juce::String ("Keep: the last phrase Cushion heard, as a take: the sound "
        "that came in, the room, and the MIDI and chords it was sent. With a Group, the whole group's take: each "
        "member adds its part."));
    keepButton.onClick = [this]
    {
        const auto t = proc.keepNow();
        if (t.isNotEmpty()) { shownKeep = t; idleHint = t; hint.setText (t, juce::dontSendNotification); }
    };
    addAndMakeVisible (keepButton);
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
    refreshDisplays();
    showPreset();
    // what Keep is doing (the tail, the members' parts, the library): in the hint bar until the pointer asks for another
    if (const auto k = proc.keepStatus(); k.isNotEmpty() && k != shownKeep)
    {
        shownKeep = k;
        idleHint = k;
        if (! isMouseOverOrDragging (true) || keepButton.isMouseOver()) hint.setText (k, juce::dontSendNotification);
    }
}

void CushionEditor::showPreset()
{
    const auto user = proc.currentUserPreset();
    const int i = proc.getCurrentProgram();
    juce::String text;
    if (user.isNotEmpty()) text = proc.matchesUserPreset() ? user : user + " (edited)";
    else
    {
        const juce::String name (cushion::presets::kAll[i].name);
        text = proc.matchesPreset (i) ? name : name + " (edited)";
    }
    if (presetBox.getText() != text)
    {
        presetBox.setSelectedId (0, juce::dontSendNotification);
        presetBox.setText (text, juce::dontSendNotification);
    }
}

void CushionEditor::fillPresetMenu()
{
    presetBox.clear (juce::dontSendNotification);
    for (int i = 0; i < cushion::presets::kCount; ++i)
        presetBox.addItem (cushion::presets::kAll[i].name, i + 1);
    presetBox.addSeparator();
    presetBox.addSectionHeading ("Your presets");
    userNames = CushionProcessor::userPresetNames();
    for (int i = 0; i < userNames.size(); ++i)
        presetBox.addItem (userNames[i], kUserBase + i);
    if (userNames.isEmpty())
    {
        presetBox.addItem ("(none yet: save one below)", kUserBase - 1);
        presetBox.setItemEnabled (kUserBase - 1, false);
    }
    presetBox.addSeparator();
    const auto user = proc.currentUserPreset();
    const bool userThere = user.isNotEmpty() && CushionProcessor::userPresetExists (user);
    presetBox.addItem ("Save as...", kSaveAs);
    presetBox.addItem (userThere ? "Save over \"" + user + "\"" : juce::String ("Save over (a preset of yours)"), kSaveOver);
    presetBox.setItemEnabled (kSaveOver, userThere);
    presetBox.addItem (userThere ? "Delete \"" + user + "\"..." : juce::String ("Delete (a preset of yours)"), kDelete);
    presetBox.setItemEnabled (kDelete, userThere);
   #if ! JUCE_IOS
    presetBox.addItem ("Show the presets' folder", kShowFolder);
   #endif
    presetBox.setSelectedId (0, juce::dontSendNotification);
    showPreset();
}

void CushionEditor::presetChosen (int id)
{
    const auto user = proc.currentUserPreset();
    if (id >= 1 && id <= cushion::presets::kCount)
    {
        const int i = id - 1;
        proc.setCurrentProgram (i);
        hint.setText (juce::String (cushion::presets::kAll[i].name) + ": " + cushion::presets::kAll[i].what,
                      juce::dontSendNotification);
    }
    else if (id >= kUserBase && id < kUserBase + userNames.size())
    {
        const auto name = userNames[id - kUserBase];
        hint.setText (proc.loadUserPreset (name) ? name + ": your preset."
                                                 : name + ": this preset could not be read (its file has gone, or is damaged).",
                      juce::dontSendNotification);
    }
    else if (id == kSaveAs)
        askName();
    else if (id == kSaveOver && user.isNotEmpty())
        confirm ("Save over \"" + user + "\"?", "Its settings will be replaced by the knobs as they are now.", "Save over",
                 [this, user] { saveAs (user); });
    else if (id == kDelete && user.isNotEmpty())
        confirm ("Delete \"" + user + "\"?", "Its file will be deleted. The knobs stay as they are.", "Delete", [this, user]
        {
            const bool ok = proc.deleteUserPreset (user);
            hint.setText (ok ? user + ": deleted." : user + ": could not be deleted.", juce::dontSendNotification);
            fillPresetMenu();
        });
    else if (id == kShowFolder)
    {
        const auto folder = CushionProcessor::userPresetFolder();
        folder.createDirectory();
        folder.revealToUser();
    }
    presetBox.setSelectedId (0, juce::dontSendNotification);
    showPreset();
}

void CushionEditor::ask (const juce::String& title, const juce::String& message, const juce::String& yes,
                         bool withName, const juce::String& name, std::function<void (juce::String)> then)
{
    dialog = std::make_unique<cushionui::Dialog> (look.palette(), title, message, yes, withName, name);
    // Made here, not in the inner lambda's capture: MSVC reads `this` there as the outer lambda.
    dialog->onDone = [safe = juce::Component::SafePointer<CushionEditor> (this), then] (bool ok, juce::String typed)
    {
        // (the dialog goes on the next message: this runs inside its button's click)
        juce::MessageManager::callAsync ([safe, ok, typed, then]
        {
            if (safe == nullptr) return;
            safe->dialog.reset();
            if (ok && then) then (typed);
        });
    };
    addAndMakeVisible (*dialog);
    dialog->setBounds (getLocalBounds());
    dialog->focus();
}

void CushionEditor::askName()
{
    const auto user = proc.currentUserPreset();
    ask ("Save as a preset of yours", "A name for the knobs as they are now:", "Save", true,
         user.isNotEmpty() ? user : juce::String ("My room"), [this] (juce::String typed)
    {
        const auto name = CushionProcessor::legalPresetName (typed);
        if (name.isEmpty())
            hint.setText ("A preset needs a name (letters, digits, spaces).", juce::dontSendNotification);
        else if (CushionProcessor::userPresetExists (name))
            confirm ("\"" + name + "\" exists", "Save over it? Its settings will be replaced by the knobs as they "
                     "are now.", "Save over", [this, name] { saveAs (name); });
        else
            saveAs (name);
    });
}

void CushionEditor::confirm (const juce::String& title, const juce::String& message, const juce::String& yes,
                             std::function<void()> then)
{
    ask (title, message, yes, false, {}, [then] (juce::String) { if (then) then(); });
}

void CushionEditor::saveAs (const juce::String& name)
{
    const bool ok = proc.saveUserPreset (name);
    hint.setText (ok ? CushionProcessor::legalPresetName (name) + ": saved, in " + CushionProcessor::userPresetFolder().getFullPathName()
                     : name + ": could not be saved in " + CushionProcessor::userPresetFolder().getFullPathName(),
                  juce::dontSendNotification);
    fillPresetMenu();
}

void CushionEditor::refreshDisplays()
{
    const int ir = proc.engineIr();
    if (ir >= 0)
    {
        // IR mode: the impulse response, once rendered (the renderer takes a moment the first time)
        if (ir == shownEngine && shownIrReady) return;
        std::vector<float> left;
        double rate = 0;
        const bool ready = proc.irForDisplay (ir, left, rate);
        std::vector<float> hz, t30;
        if (ready)
            for (float f : { 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f })
            {
                hz.push_back (f);
                t30.push_back ((float) cushion::analysis::decayOf (cushion::analysis::octaveBand (left, f, rate), rate).t30);
            }
        decayView.showIr (std::move (hz), std::move (t30), cushion::refs::displayName (ir));
        reflectionsView.showIr (std::move (left), rate);
        shownEngine = ir;
        shownIrReady = ready;
    }
    else
    {
        const auto p = proc.readParams();
        if (! first && shownEngine == -1 && ! cushion::Reverb::differs (p, shown)) return;
        first = false;
        shown = p;
        shownEngine = -1;
        preview.setParams (p);
        preview.settle();
        decayView.update (preview);
        reflectionsView.update (preview);
    }
    // in IR mode, the knobs that shape the room do nothing: shown faint (they still set the live room)
    for (auto& k : knobs)
    {
        const auto id = k->attachment != nullptr ? k->slider.getProperties()["id"].toString() : juce::String();
        const bool acts = ir < 0 || id == "mix" || id == "predelay" || id == "width" || id == "tone" || id == "output";
        k->slider.setAlpha (acts ? 1.0f : 0.35f);
        k->name.setAlpha (acts ? 1.0f : 0.35f);
    }
}

juce::RangedAudioParameter* CushionEditor::bandParam (DecayView::Band b) const
{
    const char* id = b == DecayView::lows ? "low" : b == DecayView::mids ? "decay" : b == DecayView::highs ? "warmth"
                   : b == DecayView::air ? "air" : nullptr;
    return id != nullptr ? proc.state.getParameter (id) : nullptr;
}

// a decay display's point dragged: the time it is set to, as the parameter its band answers to
void CushionEditor::dragBand (DecayView::Band b, float seconds)
{
    auto p = proc.readParams();
    float value = 0;
    switch (b)
    {
        case DecayView::lows:  cushion::setLowsDecay (p, seconds);  value = p.low; break;
        case DecayView::mids:  cushion::setMidsDecay (p, seconds);  value = p.decay; break;
        case DecayView::highs: cushion::setHighsDecay (p, seconds); value = p.warmth; break;
        case DecayView::air:   cushion::setAirDecay (p, seconds);   value = p.air; break;
        case DecayView::none:  return;
    }
    if (auto* prm = bandParam (b)) prm->setValueNotifyingHost (prm->convertTo0to1 (value));
    refreshDisplays();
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
    g.drawFittedText ("a warm room for wind and voice sections",
                      juce::Rectangle<float> (150 * s, 16 * s, juce::jmax (0.0f, (float) presetBox.getX() - 160 * s), 28 * s).toNearestInt(),
                      juce::Justification::centredLeft, 1);
    // the groups
    for (const auto& gr : groups)
    {
        panel (g, pal, gr.area.toFloat(), pal.raised);
        caption (g, pal, gr.area.withHeight ((int) (24 * s)).withTrimmedLeft ((int) (12 * s)), gr.title);
    }
    // the mix's own well
    if (mix != nullptr)
    {
        auto r = mix->slider.getBounds().getUnion (mix->name.getBounds()).getUnion (output->slider.getBounds())
                     .expanded ((int) (10 * s)).toFloat();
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
    if (dialog != nullptr) dialog->setBounds (getLocalBounds());
    lookButton.setBounds (juce::Rectangle<int> (getWidth() - px (24) - px (112), px (15), px (112), px (26)));
    engineBox.setBounds (juce::Rectangle<int> (lookButton.getX() - px (12) - px (230), px (15), px (230), px (26)));
    presetBox.setBounds (juce::Rectangle<int> (engineBox.getX() - px (12) - px (230), px (15), px (230), px (26)));
    {
        auto row = area.removeFromBottom (px (44)).reduced (px (28), px (10));
        groupBox.setBounds (row.removeFromRight (px (170)));
        row.removeFromRight (px (8));
        keepButton.setBounds (row.removeFromRight (px (72)));
        row.removeFromRight (px (12));
        hint.setBounds (row);
    }
    area.reduce (px (24), 0);
    area.removeFromBottom (px (6));

    // the displays, left
    auto left = area.removeFromLeft (px (370));
    decayView.setBounds (left.removeFromTop (left.getHeight() * 55 / 100));
    left.removeFromTop (px (12));
    reflectionsView.setBounds (left);
    area.removeFromLeft (px (24));

    // MIX, right, and OUTPUT under it
    auto mixArea = area.removeFromRight (px (140)).reduced (px (10), 0);
    area.removeFromRight (px (16));
    {
        auto r = mixArea.withSizeKeepingCentre (mixArea.getWidth(), px (330));
        auto top = r.removeFromTop (px (190));
        mix->name.setBounds (top.removeFromTop (px (22)));
        mix->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, px (90), px (20));
        mix->slider.setBounds (top);
        r.removeFromTop (px (14));
        auto o = r.withSizeKeepingCentre (px (96), r.getHeight());
        output->name.setBounds (o.removeFromTop (px (20)));
        output->slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, px (80), px (20));
        output->slider.setBounds (o);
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
        const int slots = juce::jmax (3, (int) gr.knobs.size()), w = inner.getWidth() / slots;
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
