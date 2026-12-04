// cushion-snapshot: draws the panel to a PNG, at a scale, with some parameters set.
//   cushion-snapshot out.png [scale] [param=value ...]     e.g. cushion-snapshot panel.png 2 decay=2.2 warmth=0.9
// (Values are in the parameter's own units: decay in s, predelay in ms, the percentages 0..1, tone -1..1.)
// Needs a display (on Linux: xvfb-run).
#include "CushionProcessor.h"

#include <cstdio>

int main (int argc, char** argv)
{
    if (argc < 2) { std::printf ("usage: cushion-snapshot out.png [scale] [param=value ...]\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI gui;
    CushionProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000, 512);
    proc.prepareToPlay (48000, 512);
    float scale = 1.0f;
    for (int i = 2; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        if (! a.contains ("=")) { scale = a.getFloatValue(); continue; }
        if (auto* p = proc.state.getParameter (a.upToFirstOccurrenceOf ("=", false, false)))
            p->setValueNotifyingHost (p->convertTo0to1 (a.fromFirstOccurrenceOf ("=", false, false).getFloatValue()));
        else std::printf ("no parameter %s\n", a.toRawUTF8());
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    ed->setSize (ed->getWidth(), ed->getHeight());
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
