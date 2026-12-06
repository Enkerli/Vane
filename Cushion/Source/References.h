#pragma once
// The impulse responses cushion-measure compares (and writes with --wav), made here so that the measuring tool and
// the plugin's IR mode play exactly the same ones: Cushion as it is, four of its earlier or reduced voicings, Vane's
// Room (an 8-line network: the first step), Schroeder's 1962 reverberator (the classic metallic one), and noise
// decaying at 1.1 s (what a perfectly mixed, colourless tail would be). Rendered, not stored: at any sample rate,
// and nothing to find on disk. Not real-time (allocates); the plugin renders on a background thread.
#include "CushionReverb.h"
#if defined(__clang__)
 #pragma clang diagnostic push
 #pragma clang diagnostic ignored "-Wsign-conversion"
 #pragma clang diagnostic ignored "-Wshadow"
 #pragma clang diagnostic ignored "-Wimplicit-int-float-conversion"
#endif
#include "../../Source/Synth/Room.h"   // Vane's Room (its own warnings are Vane's: not shown here)
#if defined(__clang__)
 #pragma clang diagnostic pop
#endif

#include <functional>
#include <memory>
#include <random>

namespace cushion::refs
{

// Schroeder's 1962 reverberator: four parallel combs, two allpasses in series
struct Schroeder
{
    std::vector<float> c[4], a[2];
    int ci[4] {}, ai[2] {};
    float g[4] {};
    void prepare (double fs, float t60)
    {
        const float ms[4] = { 29.7f, 37.1f, 41.1f, 43.7f }, ams[2] = { 5.0f, 1.7f };
        for (int k = 0; k < 4; ++k)
        {
            c[k].assign ((size_t) std::lround (ms[k] * 0.001 * fs), 0.0f);
            g[k] = std::pow (10.0f, -3.0f * ms[k] * 0.001f / t60);
        }
        for (int k = 0; k < 2; ++k) a[k].assign ((size_t) std::lround (ams[k] * 0.001 * fs), 0.0f);
    }
    float process (float x)
    {
        float y = 0;
        for (int k = 0; k < 4; ++k)
        {
            float& d = c[k][(size_t) ci[k]];
            const float o = d;
            d = x + g[k] * o;
            ci[k] = (ci[k] + 1) % (int) c[k].size();
            y += 0.25f * o;
        }
        for (int k = 0; k < 2; ++k)
        {
            float& d = a[k][(size_t) ai[k]];
            const float wm = d, wn = y + 0.7f * wm;
            d = wn;
            ai[k] = (ai[k] + 1) % (int) a[k].size();
            y = wm - 0.7f * wn;
        }
        return y;
    }
};

// Cushion's first voicing (docs/DESIGN.md, "How the voicing was chosen", step 1)
inline Design firstBuilt()
{
    Design d;
    d.lines = 16; d.lineMinMs = 11; d.lineMaxMs = 41;
    d.erTaps = 32; d.erEndMs = 70;
    d.erToLate = 0.55f; d.directToLate = 0.35f;
    d.lateLevel = 0.9f; d.earlyLevel = 0.8f;
    return d;
}
// fed by the reflections, as the first voicing was, in today's network (step 2)
inline Design erFed() { Design d; d.erToLate = 0.55f; d.directToLate = 0.35f; return d; }

enum Kind { cushionNow, cushionFirst, cushionErFed, cushionStill, cushionPlain, vaneRoom, schroeder, noise, kKinds };

// the file names cushion-measure writes (cushion.wav, ...), and the names the plugin shows (plain ASCII)
inline const char* fileName (int k)
{
    static const char* n[kKinds] = { "cushion", "cushion-first", "cushion-erfed", "cushion-still", "cushion-plain",
                                     "vane-room", "schroeder", "noise" };
    return n[std::clamp (k, 0, kKinds - 1)];
}
inline const char* displayName (int k)
{
    static const char* n[kKinds] = { "Cushion (as a fixed IR)", "Cushion, first voicing", "Cushion, fed by reflections",
                                     "Cushion, no motion", "Cushion, no motion or diffusion", "Vane's Room",
                                     "Schroeder 1962", "Decaying noise" };
    return n[std::clamp (k, 0, kKinds - 1)];
}

using Process = std::function<void (const float*, const float*, float*, float*, int)>;

// The reference as a processor (stereo in, stereo out). Cushion's variants take `base` (the defaults, as measured);
// the others ignore it.
inline Process make (int kind, double fs, Params base = {})
{
    auto cushion = [fs] (Params p, Design d = {}) {
        auto r = std::make_shared<Reverb>();
        p.mix = 1.0f;
        p.output = 0.0f;   // (measured at unity: the room's own level)
        r->setDesign (d);
        r->prepare (fs); r->setParams (p); r->reset();
        return Process ([r] (const float* a, const float* b, float* l, float* rr, int n) { r->process (a, b, l, rr, n); });
    };
    Params still = base; still.motion = 0;
    Params plain = still; plain.diffusion = 0;
    switch (kind)
    {
        case cushionFirst: return cushion (base, firstBuilt());
        case cushionErFed: return cushion (base, erFed());
        case cushionStill: return cushion (still);
        case cushionPlain: return cushion (plain);
        case vaneRoom:
        {
            auto room = std::make_shared<Room>();
            room->prepare (fs); room->setParams (1.0f, 0.5f, 0.5f);
            for (int i = 0; i < 4000; ++i) { float a = 0, b = 0; room->process (&a, &b, 1); }   // (its mix glides in)
            room->reset();
            return [room] (const float* a, const float* b, float* l, float* r, int n) {
                for (int i = 0; i < n; ++i) { l[i] = a[i]; r[i] = b[i]; }
                room->process (l, r, n);
            };
        }
        case schroeder:
        {
            auto sch = std::make_shared<Schroeder>();
            sch->prepare (fs, 1.1f);
            return [sch] (const float* a, const float*, float* l, float* r, int n) {
                for (int i = 0; i < n; ++i) l[i] = r[i] = sch->process (a[i]);
            };
        }
        case noise:
        {
            auto gen = std::make_shared<std::mt19937> (7);
            auto t = std::make_shared<size_t> (0);
            return [gen, t, fs] (const float*, const float*, float* l, float* r, int n) {
                std::normal_distribution<float> g;
                for (int i = 0; i < n; ++i, ++*t)
                {
                    const float env = std::pow (10.0f, -3.0f * (float) ((double) *t / fs) / 1.1f);
                    l[i] = 0.05f * env * g (*gen); r[i] = 0.05f * env * g (*gen);
                }
            };
        }
        default: return cushion (base);
    }
}

// An impulse response: n samples a side, the input an impulse on both sides (as cushion-measure renders them).
// stop, if given, is asked every block: true abandons the render (false is returned; L and R are incomplete).
inline bool render (int kind, double fs, size_t n, std::vector<float>& L, std::vector<float>& R, Params base = {},
                    const std::function<bool()>& stop = {})
{
    auto proc = make (kind, fs, base);
    std::vector<float> in (n, 0.0f);
    if (n) in[0] = 1.0f;
    L.assign (n, 0.0f); R.assign (n, 0.0f);
    for (size_t s = 0; s < n; s += 256)
    {
        if (stop && (s & 16383) == 0 && stop()) return false;
        const int k = (int) std::min ((size_t) 256, n - s);
        proc (in.data() + s, in.data() + s, L.data() + s, R.data() + s, k);
    }
    return true;
}

// For the plugin's IR mode: the plugin adds PRE-DELAY, WIDTH and TONE itself, so Cushion's variants are
// rendered with none (pre-delay 0, full width, flat), and its knobs then act on every IR as on the live reverb
inline Params forIrMode() { Params p; p.predelay = 0; p.width = 1; p.tone = 0.5f; p.output = 0; return p; }

} // namespace cushion::refs
