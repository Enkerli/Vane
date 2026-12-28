// Cushion's checks: what must hold whatever the ear decides (bypass, stability, determinism, decay times
// on target, a single slope, dense soon, no ringing beyond noise's, a tuned note left in tune, a wide tail).
// The thresholds and what they stand for: docs/DESIGN.md, "What is measured".
#include "Analysis.h"
#include "CushionReverb.h"
#include "Presets.h"
#include "TakeRing.h"
#include "MidiRing.h"
#include "Follows.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

using namespace cushion;

static int fails = 0;
#define CHECK(c, ...) do { if (! (c)) { ++fails; std::printf ("FAIL %s:%d: ", __FILE__, __LINE__); std::printf (__VA_ARGS__); std::printf ("\n"); } } while (0)

static constexpr double kFs = 48000;

static std::vector<float> impulse (const Params& p, double seconds, std::vector<float>* right = nullptr)
{
    Reverb r;
    r.prepare (kFs);
    Params q = p; q.mix = 1;
    r.setParams (q); r.reset();
    const size_t n = (size_t) (seconds * kFs);
    std::vector<float> in (n, 0.0f), L (n), R (n);
    in[0] = 1;
    for (size_t s = 0; s < n; s += 512)
    {
        const int k = (int) std::min ((size_t) 512, n - s);
        r.process (in.data() + s, in.data() + s, L.data() + s, R.data() + s, k);
    }
    if (right) *right = R;
    return L;
}

static void bypass()
{
    Reverb r; r.prepare (kFs);
    Params p; p.mix = 0; p.output = 0; r.setParams (p); r.reset();
    std::vector<float> in (1000), L (1000), R (1000);
    for (size_t i = 0; i < in.size(); ++i) in[i] = (float) ((i * 7919) % 101) / 50.0f - 1.0f;
    r.process (in.data(), in.data(), L.data(), R.data(), 1000);
    bool same = true;
    for (size_t i = 0; i < in.size(); ++i) same = same && L[i] == in[i] && R[i] == in[i];
    CHECK (same, "mix 0 at OUTPUT 0 dB passes the input untouched");

    // MIX 0 at another OUTPUT: the input, at that level (once the 15 ms glide is over)
    Reverb g; g.prepare (kFs);
    p.output = -6; g.setParams (p); g.reset();
    g.process (in.data(), in.data(), L.data(), R.data(), 1000);
    const float want = std::pow (10.0f, -6.0f / 20.0f);
    CHECK (std::fabs (L[999] - want * in[999]) < 1e-5f && std::fabs (R[999] - want * in[999]) < 1e-5f,
           "mix 0 at OUTPUT -6 dB: the input at -6 dB");

    // OUTPUT back to 0 dB from +1.5 (its glide lands: the input exactly, not a hair over)
    p.output = 1.5f; g.setParams (p);
    std::vector<float> big (48000), bl (48000), br (48000);
    g.process (big.data(), big.data(), bl.data(), br.data(), 48000);
    p.output = 0; g.setParams (p);
    g.process (big.data(), big.data(), bl.data(), br.data(), 48000);
    g.process (in.data(), in.data(), L.data(), R.data(), 1000);
    same = true;
    for (size_t i = 0; i < in.size(); ++i) same = same && L[i] == in[i] && R[i] == in[i];
    CHECK (same, "mix 0, OUTPUT moved from +1.5 dB back to 0 dB: the input untouched");
}

// Makeup: at the defaults (MIX 30%, OUTPUT +1.5 dB), Cushion is no quieter than the dry sound, on each of the
// loudness signals (BS.1770 integrated loudness; cushion-measure --loudness has every preset)
static void notQuieter()
{
    for (int k = 0; k < 3; ++k)
    {
        const auto x = analysis::loudnessSignal (k, kFs, 6.0);
        Reverb r; r.prepare (kFs); r.setParams (Params {}); r.reset();
        std::vector<float> L (x.size()), R (x.size());
        for (size_t s = 0; s < x.size(); s += 256)
            r.process (x.data() + s, x.data() + s, L.data() + s, R.data() + s, (int) std::min ((size_t) 256, x.size() - s));
        const double lu = analysis::lufs (L, R, kFs) - analysis::lufs (x, x, kFs);
        CHECK (lu >= 0.0, "the defaults, loudness signal %d: %.2f LU against the dry", k, lu);
    }
}

// WIDTH over 100% widens the wet (mid/side): its side grows, its mid, and so the mono sum, stays as it is
static void widthMonoSafe()
{
    std::vector<float> R1, R2, R0;
    Params p; p.width = 1;
    const auto L1 = impulse (p, 1.0, &R1);
    p.width = 2;
    const auto L2 = impulse (p, 1.0, &R2);
    p.width = 0;
    const auto L0 = impulse (p, 1.0, &R0);
    double mid = 0, diff = 0, side1 = 0, side2 = 0, side0 = 0;
    for (size_t i = 0; i < L1.size(); ++i)
    {
        const double m1 = L1[i] + R1[i], m2 = L2[i] + R2[i];
        mid += m1 * m1;
        diff += (m2 - m1) * (m2 - m1);
        side1 += (double) (L1[i] - R1[i]) * (L1[i] - R1[i]);
        side2 += (double) (L2[i] - R2[i]) * (L2[i] - R2[i]);
        side0 += (double) (L0[i] - R0[i]) * (L0[i] - R0[i]);
    }
    const double monoDb = 10 * std::log10 ((diff + 1e-30) / mid);
    CHECK (monoDb < -100, "WIDTH 200%%: the mono sum differs from 100%%'s by %.1f dB", monoDb);
    const double sideDb = 10 * std::log10 (side2 / side1);
    CHECK (std::fabs (sideDb - 6.02) < 0.1, "WIDTH 200%%: the side %.2f dB over 100%%'s (6.02 expected)", sideDb);
    CHECK (side0 < 1e-12 * side1, "WIDTH 0: mono");
}

static void stable()
{
    for (float decay : { 0.2f, 1.1f, 4.0f })
        for (float motion : { 0.0f, 1.0f })
        {
            Params p; p.decay = decay; p.motion = motion; p.low = 1.5f; p.warmth = 0.0f;
            const auto h = impulse (p, decay * 2.5 + 1.0);
            double head = 0, end = 0;
            bool finite = true;
            for (size_t i = 0; i < h.size(); ++i)
            {
                finite = finite && std::isfinite (h[i]);
                if (i < (size_t) (0.2 * kFs)) head += (double) h[i] * h[i];
                if (i >= h.size() - (size_t) (0.2 * kFs)) end += (double) h[i] * h[i];
            }
            const double db = 10 * std::log10 (std::max (end, 1e-30) / head);
            CHECK (finite && db < -40, "decay %.1f s, motion %.0f: the last 0.2 s at %.1f dB of the first", decay, motion, db);
        }
}

static void deterministic()
{
    Params a; a.seed = 3;
    const auto h1 = impulse (a, 0.5), h2 = impulse (a, 0.5);
    CHECK (h1 == h2, "the same seed, the same room");
    Params b = a; b.seed = 4;
    const auto h3 = impulse (b, 0.5);
    CHECK (h1 != h3, "another seed, another room");
}

static void decayOnTarget()
{
    Params p;   // the defaults
    const auto h = impulse (p, 3.5);
    Reverb r; r.prepare (kFs); r.setParams (p);
    float tl, tm, th, ta; r.decayTimes (tl, tm, th, ta);
    const double m = analysis::decayOf (analysis::octaveBand (h, 707, kFs), kFs).t30;
    const double lo = analysis::decayOf (analysis::octaveBand (h, 125, kFs), kFs).t30;
    const double hi4 = analysis::decayOf (analysis::octaveBand (h, 4000, kFs), kFs).t30;
    CHECK (std::fabs (m / tm - 1) < 0.15, "mids: %.2f s, aimed at %.2f", m, tm);
    CHECK (std::fabs (lo / tl - 1) < 0.2, "lows: %.2f s, aimed at %.2f", lo, tl);
    CHECK (hi4 < 0.8 * m, "the highs die sooner (warmth): 4 kHz %.2f s, mids %.2f", hi4, m);
}

static void oneSlope()   // "the sound doesn't die that quickly": the early decay no faster than the late one
{
    Params p;
    const auto h = impulse (p, 3.5);
    const auto d = analysis::decayOf (analysis::octaveBand (h, 707, kFs), kFs);
    CHECK (d.edt > 0.8 * d.t30 && d.edt < 1.2 * d.t30, "EDT %.2f s against T30 %.2f s", d.edt, d.t30);
}

static void denseSoon()   // a small room's reflections fuse quickly: no sputter
{
    Params p;
    auto h = impulse (p, 1.0);
    size_t first = 0;
    while (first < h.size() && std::fabs (h[first]) < 1e-6f) ++first;
    const auto ned = analysis::echoDensity (std::vector<float> (h.begin() + (long) first, h.end()), kFs);
    const double t = analysis::densityTime (ned, 0.7);
    CHECK (t >= 0 && t < 80, "echo density 0.7 at %.0f ms after the first arrival", t);
}

static void notRinging()   // over four rooms (seeds) and two windows of the tail
{
    double a = 0, b = 0;
    for (uint32_t seed = 1; seed <= 4; ++seed)
    {
        Params p; p.seed = seed;
        const auto h = impulse (p, 2.0);
        a += analysis::ringing (h, kFs, 0.15, 0.65).per10k / 4;
        b += analysis::ringing (h, kFs, 0.65, 1.15).per10k / 4;
    }
    CHECK (a < 5.0 && b < 5.0, "the tail: %.1f and %.1f bins in 10,000 more than 10 dB over their neighbourhood (noise: 0.45)", a, b);
}

static void inTune()
{
    Reverb r; r.prepare (kFs);
    Params p; p.mix = 1; p.motion = 1; r.setParams (p); r.reset();
    const size_t n = (size_t) (4 * kFs);
    std::vector<float> in (n), L (n), R (n);
    for (size_t i = 0; i < n; ++i) in[i] = 0.3f * (float) std::sin (2 * 3.14159265358979 * 440.0 * (double) i / kFs);
    for (size_t s = 0; s < n; s += 512)
        r.process (in.data() + s, in.data() + s, L.data() + s, R.data() + s, (int) std::min ((size_t) 512, n - s));
    std::vector<float> steady (L.begin() + (long) (1.5 * kFs), L.end());
    const double spread = analysis::pitchSpread (steady, kFs, 440.0);
    CHECK (spread < 0.01, "a 440 Hz sine at full motion: %.3f%% of its energy more than 2 Hz away", 100 * spread);
}

static void decorrelated()
{
    // at full WIDTH (at 0.8, the default, the side is scaled and the correlation is (1 - 0.64) / (1 + 0.64),
    // 0.22, by design), over four rooms
    double worst = 0;
    for (uint32_t seed = 1; seed <= 4; ++seed)
    {
        Params p; p.width = 1; p.seed = seed;
        std::vector<float> R;
        const auto L = impulse (p, 1.0, &R);
        worst = std::max (worst, std::fabs (analysis::correlation (L, R, (size_t) (0.1 * kFs), (size_t) (0.6 * kFs))));
    }
    CHECK (worst < 0.15, "the tail's left and right at full width: correlation up to %.2f", worst);
}

// Moving a knob while a sound plays makes no noise of its own: a low chord (110 and 165 Hz: nothing above
// 4 kHz but what the reverb adds) through the wet only, each knob swept from one end to the other and back as
// a host's automation moves it (a new value every 256-sample block), against the same chord with the knob held
// at either end. A click or a zipper is broadband: it shows above 4 kHz (analysis::clickPeakDb).
struct Sweep { const char* name; float a, b; void (*set) (Params&, float); };

static std::vector<float> runSweep (const Sweep& k, int mode, float mixAt = 1.0f)   // mode 0: held at a; 1: at b; 2: moving
{
    Reverb r; r.prepare (kFs);
    Params p; p.mix = mixAt;
    k.set (p, mode == 1 ? k.b : k.a);
    r.setParams (p); r.reset();
    const size_t n = (size_t) (3.0 * kFs), block = 256;
    std::vector<float> in (n), L (n), R (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / kFs;
        in[i] = (float) (0.25 * std::sin (2 * 3.14159265358979 * 110.0 * t) + 0.2 * std::sin (2 * 3.14159265358979 * 165.0 * t));
    }
    for (size_t s = 0; s < n; s += block)
    {
        if (mode == 2)
        {
            const double t = (double) s / kFs;   // 0.5 s at a, 1 s to b, 0.5 s at b, 1 s back to a
            const double u = t < 0.5 ? 0.0 : t < 1.5 ? (t - 0.5) : t < 2.0 ? 1.0 : 1.0 - (t - 2.0);
            k.set (p, k.a + (float) std::clamp (u, 0.0, 1.0) * (k.b - k.a));
            r.setParams (p);
        }
        r.process (in.data() + s, in.data() + s, L.data() + s, R.data() + s, (int) std::min (block, n - s));
    }
    return L;
}

static const Sweep kSweeps[] = {
    { "mix", 0.05f, 0.9f, [] (Params& p, float v) { p.mix = v; } },
    { "size", 0.0f, 1.0f, [] (Params& p, float v) { p.size = v; } },
    { "decay", 0.3f, 4.0f, [] (Params& p, float v) { p.decay = v; } },
    { "low", 0.5f, 1.5f, [] (Params& p, float v) { p.low = v; } },
    { "warmth", 0.0f, 1.0f, [] (Params& p, float v) { p.warmth = v; } },
    { "air", 0.5f, 1.5f, [] (Params& p, float v) { p.air = v; } },
    { "early", 0.0f, 1.0f, [] (Params& p, float v) { p.early = v; } },
    { "diffusion", 0.0f, 1.0f, [] (Params& p, float v) { p.diffusion = v; } },
    { "predelay", 0.0f, 60.0f, [] (Params& p, float v) { p.predelay = v; } },
    { "motion", 0.0f, 1.0f, [] (Params& p, float v) { p.motion = v; } },
    { "width", 0.0f, 2.0f, [] (Params& p, float v) { p.width = v; } },
    { "output", -12.0f, 12.0f, [] (Params& p, float v) { p.output = v; } },
    { "tone", 0.0f, 1.0f, [] (Params& p, float v) { p.tone = v; } },
    { "room", 1.0f, 5.0f, [] (Params& p, float v) { p.seed = (uint32_t) std::lround (v); } },
};

static void quietChanges (bool verbose)
{
    const size_t from = (size_t) (0.4 * kFs);
    for (const auto& k : kSweeps)
    {
        const float mixAt = std::string (k.name) == "mix" ? 0.5f : 1.0f;
        const double held = std::max (analysis::clickPeakDb (runSweep (k, 0, mixAt), kFs, from),
                                      analysis::clickPeakDb (runSweep (k, 1, mixAt), kFs, from));
        const double moving = analysis::clickPeakDb (runSweep (k, 2, mixAt), kFs, from);
        // what counts: a burst 6 dB over the held runs' loudest, unless it stays 75 dB under the sound
        const double limit = std::max (held + 6.0, -75.0);
        if (verbose) std::printf ("  %-10s held %7.1f dB, moving %7.1f dB\n", k.name, held, moving);
        CHECK (moving <= limit, "%s: moving it peaks at %.1f dB above 4 kHz (held: %.1f dB)", k.name, moving, held);
    }
}

// The decay display's points set the knobs: each band's time, asked for, is what the knobs then aim at
static void bandsSetKnobs()
{
    Params p; p.decay = 1.5f;
    setMidsDecay (p, 2.0f);
    CHECK (std::fabs (decayTimesOf (p).mid - 2.0f) < 1e-4f, "mids dragged to 2 s: %.3f", decayTimesOf (p).mid);
    setLowsDecay (p, 1.6f);
    CHECK (std::fabs (decayTimesOf (p).low - 1.6f) < 1e-3f, "lows dragged to 1.6 s: %.3f", decayTimesOf (p).low);
    setHighsDecay (p, 1.2f);
    CHECK (std::fabs (decayTimesOf (p).high - 1.2f) < 1e-3f, "highs dragged to 1.2 s: %.3f", decayTimesOf (p).high);
    setAirDecay (p, 0.9f);
    CHECK (std::fabs (decayTimesOf (p).air - 0.9f) < 1e-3f, "air dragged to 0.9 s: %.3f", decayTimesOf (p).air);
    setLowsDecay (p, 9.0f);   // beyond LOW DECAY's range: as far as it goes
    CHECK (std::fabs (p.low - 1.5f) < 1e-6f, "lows past the range: LOW DECAY %.2f", p.low);
}

// The IR mode's pre-delay moves without a click as well (a crossfade between read points)
static void preDelayQuiet()
{
    auto run = [] (int mode) {
        PreDelay d; d.prepare ((float) kFs, 61.0f);
        d.set (mode == 1 ? 60.0f : 0.0f); d.snap();
        const size_t n = (size_t) (3.0 * kFs);
        std::vector<float> y (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / kFs;
            if (mode == 2 && i % 256 == 0) d.set ((float) (60.0 * std::clamp (t < 1.5 ? t - 0.5 : 2.5 - t, 0.0, 1.0)));
            y[i] = d.process ((float) (0.25 * std::sin (2 * 3.14159265358979 * 110.0 * t) + 0.2 * std::sin (2 * 3.14159265358979 * 165.0 * t)));
        }
        return analysis::clickPeakDb (y, kFs, (size_t) (0.4 * kFs));
    };
    const double held = std::max (run (0), run (1)), moving = run (2);
    CHECK (moving <= std::max (held + 6.0, -75.0), "the IR mode's pre-delay, moving: %.1f dB above 4 kHz (held %.1f)", moving, held);
}

// Every factory preset is within the knobs' ranges, and its room is stable and dies away
static void presetsSound()
{
    for (const auto& pr : presets::kAll)
    {
        const Params& p = pr.p;
        const bool inRange = p.mix >= 0 && p.mix <= 1 && p.size >= 0 && p.size <= 1 && p.decay >= 0.2f && p.decay <= 4
            && p.low >= 0.5f && p.low <= 1.5f && p.warmth >= 0 && p.warmth <= 1 && p.air >= 0.5f && p.air <= 1.5f
            && p.early >= 0 && p.early <= 1 && p.diffusion >= 0 && p.diffusion <= 1 && p.predelay >= 0
            && p.predelay <= 60 && p.motion >= 0 && p.motion <= 1 && p.width >= 0 && p.width <= 2 && p.tone >= 0
            && p.tone <= 1 && p.seed >= 1 && p.seed <= 64 && p.output >= -12 && p.output <= 12;
        CHECK (inRange, "preset %s: a knob out of its range", pr.name);
        const auto L = impulse (p, p.decay * 2 + 0.5);
        double first = 0, last = 0;
        bool finite = true;
        const size_t w = (size_t) (0.2 * kFs);
        for (size_t i = 0; i < L.size(); ++i)
        {
            finite = finite && std::isfinite (L[i]);
            if (i < w) first += (double) L[i] * L[i];
            if (i >= L.size() - w) last += (double) L[i] * L[i];
        }
        const double db = 10 * std::log10 ((last + 1e-30) / (first + 1e-30));
        CHECK (finite && db < -40, "preset %s: the last 0.2 s at %.1f dB of the first", pr.name, db);
    }
    const Params d;
    const Params& r = presets::kAll[0].p;
    CHECK (r.mix == d.mix && r.size == d.size && r.decay == d.decay && r.warmth == d.warmth && r.seed == d.seed
           && r.output == d.output,
           "the first preset is the core's defaults");
}

// Keep: the clock marks find the sample heard at a time on the shared clock, across a gap where the host
// stopped processing, and the memory cuts the same stretch from its dry and wet sides.
static void clockMarks()
{
    enkerli::ClockMarks m;
    m.reset (kFs);
    const int64_t t0 = 5'000'000'000;   // 5 s on the shared clock
    int64_t pos = 0, ns = t0;
    for (int b = 0; b < 400; ++b) { m.mark (pos, ns); pos += 480; ns += 10'000'000; }   // 4 s of 10 ms blocks
    ns += 3'000'000'000;                                                                 // the host stops for 3 s
    for (int b = 0; b < 200; ++b) { m.mark (pos, ns); pos += 480; ns += 10'000'000; }   // then 2 s more
    int64_t p = -1;
    CHECK (m.position (t0 + 1'000'000'000, p) && std::llabs (p - 48000) <= 1, "1 s in is sample 48000 (got %lld)", (long long) p);
    CHECK (m.position (t0 + 8'000'000'000, p) && std::llabs (p - 48000 * 5) <= 1, "after the gap the samples go on from 4 s (got %lld)", (long long) p);
    CHECK (m.position (t0 + 5'500'000'000, p) && p == 48000 * 4, "a time inside the gap gives the first sample after it (got %lld)", (long long) p);
    CHECK (! m.position (t0 - 1, p), "a time before the first mark isn't found");
    int64_t back = 0;
    CHECK (m.time (48000 * 5, back) && std::llabs (back - (t0 + 8'000'000'000)) < 100'000, "and back again: sample 240000 is at 8 s");
}

static void takeRing()
{
    TakeRing r;
    r.prepare (kFs, 10.0);
    const int64_t t0 = 1'000'000'000;
    std::vector<float> in (480), out (480);
    int64_t ns = t0;
    for (int b = 0; b < 1000; ++b)   // 10 s, the memory's length: the input counts samples, the output is its negative
    {
        for (int i = 0; i < 480; ++i) { const float v = (float) ((b * 480 + i) % 30000) / 32767.0f; in[(size_t) i] = v; out[(size_t) i] = -v; }
        r.addDry (in.data(), nullptr, 480, ns);
        r.addWet (out.data(), out.data(), 480);
        ns += 10'000'000;
    }
    int64_t a = 0, b = 0;
    CHECK (r.positionAt (t0 + 6'000'000'000, a) && r.positionAt (t0 + 7'500'000'000, b), "6 s and 7.5 s are in memory");
    TakeRing::Cut c;
    CHECK (r.cut (a, b, c) && c.frames == 72000 && c.lateSeconds == 0, "the cut is 1.5 s (%d frames)", c.frames);
    CHECK (c.dry[0] == (int16_t) ((48000 * 6) % 30000) && c.dry[1] == c.dry[0] && c.wet[0] == -c.dry[0],
           "the dry and wet sides start on the same sample, the mono input on both sides");
    CHECK (r.cut (0, 48000 * 3, c) && c.lateSeconds > 0.9 && c.start == 48000, "older than the memory: the cut starts late (%.2f s)", c.lateSeconds);
    CHECK (! r.cut (48000 * 20, 48000 * 21, c), "nothing yet heard: no cut");
}

// Keep: which sound a Cushion heard. A phrase of notes with gaps, stereo 16-bit; `seed` picks when the notes fall.
static std::vector<int16_t> phrase (unsigned seed, double seconds, double gain = 0.5, double delaySeconds = 0, bool dull = false)
{
    const size_t frames = (size_t) (seconds * kFs);
    std::vector<int16_t> out (frames * 2, 0);
    unsigned x = seed * 2654435761u + 12345u;
    auto rnd = [&x] { x = x * 1664525u + 1013904223u; return (double) (x >> 8) / (double) (1u << 24); };
    double t = 0.1;
    float lp = 0;
    while (t < seconds - 0.3)
    {
        const double len = 0.08 + 0.4 * rnd(), freq = 200.0 + 600.0 * rnd(), rest = 0.05 + 0.35 * rnd();
        const size_t a = (size_t) ((t + delaySeconds) * kFs), b = std::min (frames, a + (size_t) (len * kFs));
        for (size_t i = a; i < b; ++i)
        {
            const double k = (double) (i - a) / kFs, env = std::min (1.0, k * 100.0) * std::min (1.0, (len - k) * 50.0);
            float v = (float) (gain * env * std::sin (2.0 * M_PI * freq * k));
            if (dull) { lp += 0.2f * (v - lp); v = lp; }   // a filter in between
            out[i * 2] = out[i * 2 + 1] = (int16_t) std::lround (v * 32767.0f);
        }
        t += len + rest;
    }
    return out;
}

static void followsMeasure()
{
    const auto played = phrase (1, 8.0);
    const auto heard = phrase (1, 8.0, 0.2, 0.0, true);          // the same playing, quieter, through a filter
    const auto late = phrase (1, 8.0, 0.5, 0.04);                 // the same, 40 ms late (a few blocks, compensation)
    const auto other = phrase (2, 8.0);                           // another part
    const std::vector<int16_t> silence (played.size(), 0);
    const double same = follows::similarity (played, heard, kFs), delayed = follows::similarity (played, late, kFs),
                 unrelated = follows::similarity (played, other, kFs), none = follows::similarity (played, silence, kFs);
    std::printf ("follows: same %.2f, 40 ms late %.2f, another part %.2f\n", same, delayed, unrelated);
    CHECK (same >= follows::kThreshold, "the same playing, quieter and filtered, follows (%.2f)", same);
    CHECK (delayed >= follows::kThreshold, "a copy 40 ms late follows (%.2f)", delayed);
    CHECK (unrelated < follows::kThreshold, "another part doesn't (%.2f)", unrelated);
    CHECK (none == 0.0, "silence says nothing (%.2f)", none);
    CHECK (follows::similarity (played, phrase (1, 8.0, 0.5, 0.5), kFs) < same, "half a second late is beyond the lag allowed");
}

// Cushion's memory of MIDI (MidiRing.h): notes and the suite's frames kept in order and cut by sample; other SysEx and
// system messages left out; a chord message split over several frames put back together.
static void midiRing()
{
    MidiRing m;
    m.prepare();
    const uint8_t on[3] { 0x90, 60, 100 }, off[3] { 0x80, 60, 0 }, cc[3] { 0xb0, 2, 64 }, clock[1] { 0xf8 };
    const uint8_t other[6] { 0xf0, 0x43, 0x10, 0x01, 0x02, 0xf7 };
    CHECK (m.add (100, on, 3) && m.add (200, cc, 3) && m.add (300, off, 3), "short messages are kept");
    CHECK (! m.add (150, clock, 1) && ! m.add (160, other, sizeof other), "clock and other makers' SysEx are not");
    const std::string json = "{\"type\":\"chord\",\"body\":{\"symbol\":\"Cmaj7\",\"pcs\":2193,\"next\":\"Dm7\"}}";
    const auto frames = SuiteFrames::encode (json, 77, 16);   // small chunks: several frames
    CHECK (frames.size() > 2, "the message spans several frames (%d)", (int) frames.size());
    int64_t at = 250;
    for (const auto& f : frames) CHECK (m.add (at++, f.data(), f.size()), "a suite frame is kept");
    MidiRing::Cut c;
    m.cut (150, 1000, c);
    CHECK (c.events.size() == 2 && c.events[0].pos == 200 && c.events[1].pos == 300, "the cut holds what fell inside it (%d)", (int) c.events.size());
    CHECK (c.frames.size() == frames.size(), "every frame comes back (%d)", (int) c.frames.size());
    const auto msgs = SuiteFrames::messages (c.frames);
    CHECK (msgs.size() == 1 && msgs[0].json == json, "the message is put back together");
    CHECK (msgs.size() == 1 && msgs[0].pos == at - 1, "at its last frame's sample");
    // a frame whose packing is broken is skipped, not misread
    auto bad = frames[0]; bad[12] = 0x80 | 0x01;
    CHECK (! MidiRing::suiteFrame (bad.data(), bad.size()), "a data byte with its top bit set is no suite frame");
    // non-ASCII text survives the 7-bit packing
    const std::string accents = "{\"type\":\"chord\",\"body\":{\"symbol\":\"B\u266d7\"},\"note\":\"\xc3\xa9\"}";
    std::vector<MidiRing::Frame> fs;
    for (const auto& f : SuiteFrames::encode (accents, 3)) fs.push_back ({ 0, f });
    const auto back = SuiteFrames::messages (fs);
    CHECK (back.size() == 1 && back[0].json == accents, "bytes over 127 come back whole");
}

// The last phrase (TakeRing::lastPhrase): from the first sound after two seconds of quiet to the last.
static void lastPhrase()
{
    TakeRing r;
    r.prepare (kFs, 10.0);
    std::vector<float> zero (480, 0.0f);
    int64_t s = 0, e = 0;
    CHECK (! r.lastPhrase (s, e), "nothing played: no phrase");
    auto run = [&] (double seconds, bool playing)
    {
        for (int b = 0; b < (int) (seconds * kFs / 480); ++b)
        {
            const int64_t at = r.written();
            r.addDry (zero.data(), nullptr, 480, 0);
            if (playing) r.active (at, at + 480);
            r.addWet (zero.data(), nullptr, 480);
        }
    };
    run (1.0, true); run (1.0, false); run (1.0, true);   // a one-second gap joins the phrase
    run (3.0, false); run (2.0, true); run (0.5, false);   // three seconds of quiet start a new one
    CHECK (r.lastPhrase (s, e), "a phrase");
    CHECK (std::abs ((double) s / kFs - 6.0) < 0.02 && std::abs ((double) e / kFs - 8.0) < 0.02,
           "the last phrase is 6 s to 8 s (%.2f to %.2f)", (double) s / kFs, (double) e / kFs);
}

int main (int argc, char**)
{
#if defined(__SSE__) || defined(__x86_64__)
    _mm_setcsr (_mm_getcsr() | 0x8040);
#endif
    bypass();
    notQuieter();
    widthMonoSafe();
    stable();
    deterministic();
    decayOnTarget();
    oneSlope();
    denseSoon();
    notRinging();
    inTune();
    decorrelated();
    quietChanges (argc > 1);
    bandsSetKnobs();
    preDelayQuiet();
    presetsSound();
    clockMarks();
    takeRing();
    followsMeasure();
    midiRing();
    lastPhrase();
    std::printf (fails ? "cushion-tests: %d failures\n" : "cushion-tests: ok\n", fails);
    return fails != 0;
}
