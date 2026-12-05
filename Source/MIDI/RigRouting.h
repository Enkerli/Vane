#pragma once
// The rig's channel routing read from its saved JSON (the "rig" state property the panel writes), as the
// panel compiles it (music-suite apps/vane/index.html, chSet and applyRouting): a channel's notes sound
// when an instance claims it with Notes on, its controllers count when one claims it with Mod on. A rig
// that claims nothing, or none at all, accepts every channel.
#include <juce_core/juce_core.h>

namespace vane
{
    // "any" | "1" | "2-16" | "1,10" -> a 16-bit channel mask (bit 0 = channel 1); nothing valid = all.
    inline int channelSet (juce::String s)
    {
        s = s.trim().toLowerCase();
        if (s.isEmpty() || s == "any" || s == "omni") return 0xFFFF;
        int m = 0;
        for (auto tok : juce::StringArray::fromTokens (s, ",", ""))
        {
            tok = tok.trim();
            if (tok.containsChar ('-'))
            {
                int a = tok.upToFirstOccurrenceOf ("-", false, false).trim().getIntValue();
                int b = tok.fromFirstOccurrenceOf ("-", false, false).trim().getIntValue();
                if (a > b) std::swap (a, b);
                for (int c = a; c <= b; ++c) if (c >= 1 && c <= 16) m |= 1 << (c - 1);
            }
            else if (const int n = tok.getIntValue(); n >= 1 && n <= 16) m |= 1 << (n - 1);
        }
        return m != 0 ? m : 0xFFFF;
    }

    struct RigMasks { int notes = 0xFFFF, mod = 0xFFFF; };

    inline RigMasks rigMasks (const juce::String& rigJson)
    {
        RigMasks r;
        const auto rig = juce::JSON::parse (rigJson);
        const auto* inst = rig.getProperty ("instances", {}).getArray();
        if (inst == nullptr) return r;
        int nm = 0, mm = 0;
        for (const auto& it : *inst)
        {
            const int cs = channelSet (it.getProperty ("ch", "any").toString());
            if ((bool) it.getProperty ("notes", false)) nm |= cs;
            if ((bool) it.getProperty ("mod", false)) mm |= cs;
        }
        r.notes = nm != 0 ? nm : 0xFFFF;
        r.mod = mm != 0 ? mm : 0xFFFF;
        return r;
    }
}
