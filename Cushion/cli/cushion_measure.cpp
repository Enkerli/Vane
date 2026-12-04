// cushion-measure: Cushion's impulse responses measured against two reference reverbs and a noise control.
//   cushion-measure [--wav DIR] [--fs 48000]     the candidates, measured (and written as impulse responses)
//   cushion-measure --sweep                      the steps that chose the voicing (docs/DESIGN.md)
// For each reverb: the decay time per octave band (T30) against the target, EDT in the mids, when the echo
// density reaches 0.3, 0.7 and 0.95 (Abel & Huang), ringing (spectral bins > 10 dB over their neighbourhood, per
// 10,000: noise 0.45), the tail's left/right correlation, and a 440 Hz sine's pitch spread. --wav writes each
// impulse response (stereo, 32-bit float) into DIR, to hear or load into a convolution reverb.
#include "Analysis.h"
#include "CushionReverb.h"
#include "../../Source/Synth/Room.h"   // Vane's Room (the first step, an 8-line FDN): a reference

#include <cstdio>
#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

using namespace cushion;

namespace
{
using Process = std::function<void (const float*, const float*, float*, float*, int)>;

struct Stereo { std::vector<float> L, R; };

Stereo render (const Process& proc, const std::vector<float>& in, double fs)
{
    (void) fs;
    Stereo out { std::vector<float> (in.size()), std::vector<float> (in.size()) };
    const int block = 256;
    for (size_t s = 0; s < in.size(); s += block)
    {
        const int n = (int) std::min ((size_t) block, in.size() - s);
        proc (in.data() + s, in.data() + s, out.L.data() + s, out.R.data() + s, n);
    }
    return out;
}

void writeWav (const std::string& path, const Stereo& s, int fs)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (! f) { std::fprintf (stderr, "cushion-measure: cannot write %s (does the folder exist?)\n", path.c_str()); return; }
    const uint32_t n = (uint32_t) s.L.size(), data = n * 2 * 4;
    auto u32 = [&] (uint32_t v) { std::fwrite (&v, 4, 1, f); };
    auto u16 = [&] (uint16_t v) { std::fwrite (&v, 2, 1, f); };
    std::fwrite ("RIFF", 1, 4, f); u32 (36 + data); std::fwrite ("WAVEfmt ", 1, 8, f);
    u32 (16); u16 (3); u16 (2); u32 ((uint32_t) fs); u32 ((uint32_t) fs * 8); u16 (8); u16 (32);
    std::fwrite ("data", 1, 4, f); u32 (data);
    for (uint32_t i = 0; i < n; ++i) { std::fwrite (&s.L[i], 4, 1, f); std::fwrite (&s.R[i], 4, 1, f); }
    std::fclose (f);
}

// Schroeder's 1962 reverberator: four parallel combs, two allpasses in series (the classic metallic one)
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

struct Candidate { std::string name; Process proc; Params target; bool hasTarget; };

void report (const Candidate& c, double fs, const std::string& wavDir)
{
    const size_t n = (size_t) (3.5 * fs);
    std::vector<float> imp (n, 0.0f);
    imp[0] = 1.0f;
    const Stereo h = render (c.proc, imp, fs);
    if (! wavDir.empty()) writeWav (wavDir + "/" + c.name + ".wav", h, (int) fs);

    std::printf ("\n%s\n", c.name.c_str());
    const double bands[] = { 125, 250, 500, 1000, 2000, 4000, 8000 };
    std::printf ("  T30 (s)   ");
    for (double b : bands) std::printf (" %6.0f", b);
    std::printf ("\n  measured  ");
    for (double b : bands) std::printf (" %6.2f", analysis::decayOf (analysis::octaveBand (h.L, b, fs), fs).t30);
    if (c.hasTarget)
    {
        Reverb r; r.prepare (fs); r.setParams (c.target);
        float tl, tm, th, ta; r.decayTimes (tl, tm, th, ta);
        std::printf ("\n  aimed at   %6.2f %6s %6.2f %6.2f %6s %6.2f %6.2f   (lows, mids, ~3 kHz, air)", tl, "", tm, tm, "", th, ta);
    }
    const auto mid = analysis::octaveBand (h.L, 707, fs);
    std::printf ("\n  EDT (500 Hz-1 kHz) %.2f s\n", analysis::decayOf (mid, fs).edt);

    // echo density: from the first arrival
    size_t first = 0;
    while (first < h.L.size() && std::fabs (h.L[first]) < 1e-6f) ++first;
    std::vector<float> tail (h.L.begin() + (long) first, h.L.end());
    const auto ned = analysis::echoDensity (tail, fs);
    std::printf ("  echo density 0.3 / 0.7 / 0.95 at %.0f / %.0f / %.0f ms after the first arrival\n",
                 analysis::densityTime (ned, 0.3), analysis::densityTime (ned, 0.7), analysis::densityTime (ned, 0.95));
    const auto r1 = analysis::ringing (h.L, fs, 0.15, 0.65), r2 = analysis::ringing (h.L, fs, 0.65, 1.15);
    std::printf ("  ringing, bins > 10 dB per 10,000 (noise 0.45): %.1f at 0.15-0.65 s, %.1f at 0.65-1.15 s (worst %.1f, %.1f dB)\n",
                 r1.per10k, r2.per10k, r1.worstDb, r2.worstDb);
    std::printf ("  tail L/R correlation (0.1-0.6 s): %.2f\n",
                 analysis::correlation (h.L, h.R, (size_t) (0.1 * fs), (size_t) (0.6 * fs)));

    if (c.name == "noise") return;
    // a 440 Hz sine, four seconds; its spread measured over the last 2.5 s (steady)
    std::vector<float> sine ((size_t) (4.0 * fs));
    for (size_t i = 0; i < sine.size(); ++i) sine[i] = 0.3f * (float) std::sin (2 * 3.14159265358979 * 440.0 * (double) i / fs);
    const Stereo s = render (c.proc, sine, fs);
    std::vector<float> steady (s.L.begin() + (long) (1.5 * fs), s.L.end());
    std::printf ("  a 440 Hz sine: %.4f%% of the energy more than 2 Hz away\n", 100.0 * analysis::pitchSpread (steady, fs, 440.0));
}
// the voicing as first built (before the sweeps), kept to compare against
Design firstBuilt()
{
    Design d;
    d.lines = 16; d.lineMinMs = 11; d.lineMaxMs = 41;
    d.erTaps = 32; d.erEndMs = 70;
    d.erToLate = 0.55f; d.directToLate = 0.35f;
    d.lateLevel = 0.9f; d.earlyLevel = 0.8f;
    return d;
}

// one line a design, averaged over six seeds (six rooms of the kind): for the sweeps that chose the voicing
struct Sum { double t30 = 0, edt = 0, d7 = 0, d95 = 0, r1 = 0, r2 = 0, lr = 0, spread = 0; };
Sum measureOnce (Params p, const Design& d, double fs, bool sine)
{
    Reverb r;
    r.setDesign (d);
    r.prepare (fs);
    p.mix = 1;
    r.setParams (p); r.reset();
    const size_t n = (size_t) (3.0 * fs);
    std::vector<float> in (n, 0.0f), L (n), R (n);
    in[0] = 1;
    for (size_t s = 0; s < n; s += 256) r.process (in.data() + s, in.data() + s, L.data() + s, R.data() + s, (int) std::min ((size_t) 256, n - s));
    const auto dm = analysis::decayOf (analysis::octaveBand (L, 707, fs), fs);
    size_t first = 0;
    while (first < L.size() && std::fabs (L[first]) < 1e-6f) ++first;
    const auto ned = analysis::echoDensity (std::vector<float> (L.begin() + (long) first, L.end()), fs);
    Sum m;
    m.t30 = dm.t30; m.edt = dm.edt;
    m.d7 = analysis::densityTime (ned, 0.7); m.d95 = analysis::densityTime (ned, 0.95);
    m.r1 = analysis::ringing (L, fs, 0.15, 0.65).per10k; m.r2 = analysis::ringing (L, fs, 0.65, 1.15).per10k;
    m.lr = analysis::correlation (L, R, (size_t) (0.1 * fs), (size_t) (0.6 * fs));
    if (sine)
    {
        const size_t ns = (size_t) (4.0 * fs);
        std::vector<float> x (ns), yl (ns), yr (ns);
        for (size_t i = 0; i < ns; ++i) x[i] = 0.3f * (float) std::sin (2 * 3.14159265358979 * 440.0 * (double) i / fs);
        r.reset();
        for (size_t s = 0; s < ns; s += 256) r.process (x.data() + s, x.data() + s, yl.data() + s, yr.data() + s, (int) std::min ((size_t) 256, ns - s));
        m.spread = analysis::pitchSpread (std::vector<float> (yl.begin() + (long) (1.5 * fs), yl.end()), fs, 440.0);
    }
    return m;
}
void summary (const std::string& name, Params p, const Design& d, double fs, bool sine = false)
{
    Sum a;
    const int seeds = 6;
    for (int s = 1; s <= seeds; ++s)
    {
        p.seed = (uint32_t) s;
        const Sum m = measureOnce (p, d, fs, sine && s == 1);
        a.t30 += m.t30 / seeds; a.edt += m.edt / seeds; a.d7 += m.d7 / seeds; a.d95 += m.d95 / seeds;
        a.r1 += m.r1 / seeds; a.r2 += m.r2 / seeds; a.lr += m.lr / seeds; a.spread += m.spread;
    }
    std::printf ("%-34s T30 %.2f EDT %.2f  density .7/.95 %3.0f/%3.0f ms  ringing %5.1f %5.1f  L/R %5.2f",
                 name.c_str(), a.t30, a.edt, a.d7, a.d95, a.r1, a.r2, a.lr);
    if (sine) std::printf ("  sine spread %.4f%%", 100 * a.spread);
    std::printf ("\n");
}
} // namespace

int main (int argc, char** argv)
{
#if defined(__SSE__) || defined(__x86_64__)
    _mm_setcsr (_mm_getcsr() | 0x8040);   // flush denormals to zero, as a host does
#endif
    double fs = 48000;
    std::string wavDir;
    bool sweep = false;
    for (int i = 1; i < argc; ++i)
    {
        if (! std::strcmp (argv[i], "--sweep")) sweep = true;
        if (! std::strcmp (argv[i], "--wav") && i + 1 < argc) wavDir = argv[++i];
        else if (! std::strcmp (argv[i], "--fs") && i + 1 < argc) fs = std::atof (argv[++i]);
    }

    // --sweep: the steps that chose the voicing, in order (docs/DESIGN.md, "How the voicing was chosen").
    // Each line is averaged over six seeds: six rooms of the kind.
    if (sweep)
    {
        const Params p;
        const Design first = firstBuilt(), now;
        std::printf ("1. As first built, and the voicing now\n");
        summary ("first: 16 lines 11-41, er->late", p, first, fs);
        summary ("now: 64 lines 20-65, input->late", p, now, fs);

        std::printf ("\n2. What feeds the tail (16 lines, the first levels)\n");
        for (auto lh : { std::pair<float, float> { 11, 41 }, { 25, 80 }, { 40, 130 } })
            for (bool er : { true, false })
            {
                Design d = first; d.lineMinMs = lh.first; d.lineMaxMs = lh.second;
                d.erToLate = er ? 0.55f : 0.0f; d.directToLate = er ? 0.35f : 1.0f;
                d.lateLevel = 1.6f; d.earlyLevel = 0.5f;
                char nm[64];
                std::snprintf (nm, sizeof nm, "%.0f-%.0f ms, %s", lh.first, lh.second, er ? "reflections->late" : "input->late");
                summary (nm, p, d, fs);
            }

        std::printf ("\n3. How many lines, how long (input->late)\n");
        for (int lines : { 16, 32, 64 })
            for (auto lh : { std::pair<float, float> { 15, 50 }, { 20, 65 }, { 25, 80 }, { 40, 130 } })
            {
                Design d = now; d.lines = lines; d.lineMinMs = lh.first; d.lineMaxMs = lh.second;
                char nm[64];
                std::snprintf (nm, sizeof nm, "%d lines %.0f-%.0f ms", lines, lh.first, lh.second);
                summary (nm, p, d, fs);
            }

        std::printf ("\n4. The tail against the reflections (EDT against T30)\n");
        for (float late : { 1.6f, 2.4f, 3.2f, 4.0f })
            for (float early : { 0.5f, 0.35f })
            {
                Design d = now; d.lateLevel = late; d.earlyLevel = early;
                char nm[64];
                std::snprintf (nm, sizeof nm, "late %.1f, early %.2f", late, early);
                summary (nm, p, d, fs);
            }

        std::printf ("\n5. MOTION: its rates and depth, against a 440 Hz sine's spread\n");
        for (auto m : { std::array<float, 3> { 0.06f, 0.35f, 0.9f }, { 0.5f, 2.0f, 1.2f }, { 1.0f, 3.0f, 1.5f } })
            for (float amt : { 0.0f, 1.0f })
            {
                Design d = now; d.motionMinHz = m[0]; d.motionMaxHz = m[1]; d.motionDepth = m[2];
                Params q = p; q.motion = amt;
                char nm[64];
                std::snprintf (nm, sizeof nm, "motion %.0f (%.2g-%.2g Hz, %.1f rad)", amt, m[0], m[1], m[2]);
                summary (nm, q, d, fs, true);
            }

        std::printf ("\n6. The voicing over SIZE and DECAY\n");
        for (float sz : { 0.0f, 0.5f, 1.0f })
            for (float dec : { 0.4f, 1.1f, 2.5f })
            {
                Params q = p; q.size = sz; q.decay = dec;
                char nm[64];
                std::snprintf (nm, sizeof nm, "size %.1f, decay %.1f s", sz, dec);
                summary (nm, q, now, fs);
            }
        return 0;
    }

    auto cushion = [fs] (Params p, Design d = {}) {
        auto r = std::make_shared<Reverb>();
        p.mix = 1.0f;
        r->setDesign (d);
        r->prepare (fs); r->setParams (p); r->reset();
        return Process ([r] (const float* a, const float* b, float* l, float* rr, int n) { r->process (a, b, l, rr, n); });
    };
    Params def;
    Params still = def; still.motion = 0;
    Params plain = def; plain.motion = 0; plain.diffusion = 0;

    auto room = std::make_shared<Room>();
    room->prepare (fs); room->setParams (1.0f, 0.5f, 0.5f);
    for (int i = 0; i < 4000; ++i) { float a = 0, b = 0; room->process (&a, &b, 1); }   // (its mix glides in)
    room->reset();
    Process roomP = [room] (const float* a, const float* b, float* l, float* r, int n) {
        for (int i = 0; i < n; ++i) { l[i] = a[i]; r[i] = b[i]; }
        room->process (l, r, n);
    };
    auto sch = std::make_shared<Schroeder>();
    sch->prepare (fs, 1.1f);
    Process schP = [sch] (const float* a, const float*, float* l, float* r, int n) {
        for (int i = 0; i < n; ++i) l[i] = r[i] = sch->process (a[i]);
    };
    // the control: Gaussian noise decaying at 1.1 s (what a perfectly mixed, colourless tail would measure)
    auto noise = std::make_shared<std::mt19937> (7);
    auto t = std::make_shared<size_t> (0);
    Process noiseP = [noise, t, fs] (const float*, const float*, float* l, float* r, int n) {
        std::normal_distribution<float> g;
        for (int i = 0; i < n; ++i, ++*t)
        {
            const float env = std::pow (10.0f, -3.0f * (float) ((double) *t / fs) / 1.1f);
            l[i] = 0.05f * env * g (*noise); r[i] = 0.05f * env * g (*noise);
        }
    };

    std::printf ("cushion-measure, %.0f Hz. Cushion's defaults: decay %.2f s, low %.2f, warmth %.2f, size %.2f, motion %.2f, diffusion %.2f\n",
                 fs, def.decay, def.low, def.warmth, def.size, def.motion, def.diffusion);
    Design erFed; erFed.erToLate = 0.55f; erFed.directToLate = 0.35f;
    const Candidate all[] = {
        { "cushion", cushion (def), def, true },
        { "cushion-first", cushion (def, firstBuilt()), def, true },
        { "cushion-erfed", cushion (def, erFed), def, true },
        { "cushion-still", cushion (still), still, true },
        { "cushion-plain", cushion (plain), plain, true },
        { "vane-room", roomP, {}, false },
        { "schroeder", schP, {}, false },
        { "noise", noiseP, {}, false },
    };
    for (const auto& c : all) report (c, fs, wavDir);

    // the cost: ten seconds of noise through the defaults, in 256-sample blocks
    {
        Reverb r; r.prepare (fs); Params q = def; q.mix = 0.5f; r.setParams (q); r.reset();
        std::mt19937 g (3); std::normal_distribution<float> nd;
        std::vector<float> x (256), y (256), z (256);
        const int blocks = (int) (10.0 * fs / 256);
        const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < blocks; ++b)
        {
            for (auto& v : x) v = 0.1f * nd (g);
            r.process (x.data(), x.data(), y.data(), z.data(), 256);
        }
        const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("\ncost: 10 s of stereo audio in %.3f s on this machine (%.1f%% of one core)\n", sec, 10.0 * sec);
    }
    return 0;
}
