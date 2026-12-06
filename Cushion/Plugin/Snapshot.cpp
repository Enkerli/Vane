// cushion-snapshot: draws the panel to a PNG, at a scale, with some parameters set.
//   cushion-snapshot out.png [scale] [look=light|dark] [preset=N] [dialog=save] [param=value ...]
//   e.g. cushion-snapshot panel.png 2 decay=2.2 warmth=0.9
// (Values are in the parameter's own units: decay in s, predelay in ms, the percentages 0..1, tone -1..1.
// look= draws that look without changing the saved LOOK preference; light is the default here.)
// Needs a display (on Linux: xvfb-run).
#include "CushionEditor.h"

#include <cstdio>

int main (int argc, char** argv)
{
    if (argc < 2) { std::printf ("usage: cushion-snapshot out.png [scale] [look=dark] [preset=N] [param=value ...]\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI gui;
    CushionProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000, 512);
    proc.prepareToPlay (48000, 512);
    float scale = 1.0f;
    auto look = cushionui::Theme::light;
    bool saveDialog = false;
    for (int i = 2; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        if (! a.contains ("=")) { scale = a.getFloatValue(); continue; }
        if (a.startsWith ("look=")) { look = a.endsWith ("dark") ? cushionui::Theme::dark : cushionui::Theme::light; continue; }
        if (a == "dialog=save") { saveDialog = true; continue; }
        if (a.startsWith ("preset=")) { proc.setCurrentProgram (a.fromFirstOccurrenceOf ("=", false, false).getIntValue()); continue; }
        if (auto* p = proc.state.getParameter (a.upToFirstOccurrenceOf ("=", false, false)))
            p->setValueNotifyingHost (p->convertTo0to1 (a.fromFirstOccurrenceOf ("=", false, false).getFloatValue()));
        else std::printf ("no parameter %s\n", a.toRawUTF8());
    }
    // in IR mode, the panel shows the impulse response once it is rendered: play a little, wait for it
    if (proc.engineIr() >= 0)
    {
        juce::AudioBuffer<float> b (2, 512);
        juce::MidiBuffer m;
        std::vector<float> l;
        double r = 0;
        for (int i = 0; i < 400 && ! proc.irForDisplay (proc.engineIr(), l, r); ++i)
        {
            b.clear();
            proc.processBlock (b, m);
            juce::Thread::sleep (25);
        }
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    if (auto* ce = dynamic_cast<CushionEditor*> (ed.get())) ce->setTheme (look, false);
    ed->setSize (ed->getWidth(), ed->getHeight());
    if (auto* ce = dynamic_cast<CushionEditor*> (ed.get()); ce != nullptr && saveDialog) ce->openSaveDialog();
    // (the editor reads the parameters once as it opens, so the displays are already up to date)
    const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, scale);
    juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    out.deleteFile();
    juce::FileOutputStream os (out);
    juce::PNGImageFormat png;
    const bool ok = os.openedOk() && png.writeImageToStream (img, os);
    std::printf ("%s %s (%d x %d)\n", ok ? "wrote" : "could not write", out.getFullPathName().toRawUTF8(), img.getWidth(), img.getHeight());
    return ok ? 0 : 1;
}
