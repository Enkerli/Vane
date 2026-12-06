#pragma once
// Cushion: a reverb for wind and voice sections, after a small woody rehearsal room with carpet and fabric
// panels. Not dry, not metallic: the sound lingers, its highs die sooner than its mids, its lows don't boom,
// and no single resonance rings out. See docs/LITERATURE.md (what the research says about why reverbs sound
// metallic, and what "warm" might mean) and docs/DESIGN.md (how each finding became a choice here, and the
// measurements that chose between the candidates).
//
// The signal path, for each stereo sample:
//
//   in -> pre-delay -+-> EARLY: a random pattern of reflections on each side (random times, denser as time
//                    |          goes on, random signs, falling level), in three groups, each later group
//                    |          darker (more bounces on fabric) and smeared by a short allpass (DIFFUSION).
//                    |          To the output only.
//                    |
//                    +-> LATE: a 64-line feedback delay network, fed by the input itself (not by the early
//                               reflections: their pattern is a comb, and the tail would carry its colour for
//                               as long as it lasts). Each line loses, per pass, what its length should lose
//                               for four decay times (lows, mids, highs, air), through three first-order
//                               shelves. The lines are mixed through a Hadamard matrix after slow Givens
//                               rotations (MOTION), so the network's modes move without any delay length
//                               changing: no pitch wobble on a tuned chord.
//
//   out = dry and wet, equal power (MIX); WIDTH and TONE on the wet only; then OUTPUT, the whole output's level.
//
// No JUCE dependency; allocation only in prepare(); process() is real-time safe.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace cushion
{

// What the panel sets. Every change is gentle: a knob can move while the sound plays and add nothing of its
// own (no click, no zipper). How each one moves is in Reverb::setParams.
struct Params
{
    float mix = 0.3f;         // wet share, 0..1 (equal power: 0.5 is -3 dB each)
    float size = 0.5f;        // 0..1: a booth to a large rehearsal room (the delays' scale, 0.6x .. 1.5x)
    float decay = 1.1f;       // seconds: the decay time (T60) in the mids, 500 Hz to 1 kHz; 0.2 .. 4
    float low = 0.9f;         // the lows' decay (below ~180 Hz) as a share of DECAY, 0.5 .. 1.5 (wood
                              // panels take some bass: under 1 keeps a small room from booming)
    float warmth = 0.6f;      // 0..1: how much sooner the highs and the air die than the mids (carpet, fabric)
    float air = 1.0f;         // the air's decay (~10 kHz) against what WARMTH gives it, 0.5 .. 1.5
    float early = 0.7f;       // 0..1: the early reflections' level
    float diffusion = 0.6f;   // 0..1: the reflections smeared (0: distinct taps; 1: soft bursts)
    float predelay = 6.0f;    // ms, 0..60
    float motion = 0.35f;     // 0..1: how much the late mixing turns (0: a fixed network)
    float width = 0.8f;       // 0..2: the wet's stereo width (0 mono, 1 as the room made it; over 1 its side is
                              // raised, mid/side: the mono sum of left and right doesn't change)
    float tone = 0.5f;        // 0..1: the wet's tilt, darker to brighter (0.5 flat)
    uint32_t seed = 1;        // another room of the same kind: other reflection times, delays, signs
    float output = 1.5f;      // dB, -12 .. +12: the whole output's level, after MIX. At equal power the dry loses
                              // 1.5 dB at MIX 30% and the wet is quieter than the dry it replaces (~4-5 dB, LUFS),
                              // so the default makes up for it: the default room is no quieter than the dry sound
                              // (docs/DESIGN.md, "Loudness")
};

// The four decay times (s) the knobs ask for: lows, mids, highs (~3 kHz), air (~10 kHz); and back, from the
// times to the knobs (the panel's decay display sets them by dragging its points)
struct DecayTimes { float low, mid, high, air; };

inline DecayTimes decayTimesOf (const Params& p)
{
    DecayTimes t;
    t.mid = p.decay;
    t.low = p.decay * p.low;
    t.high = std::max (0.08f, p.decay * (1.0f - 0.65f * p.warmth));
    t.air = std::max (0.06f, t.high * (1.0f - 0.6f * p.warmth) * p.air);
    return t;
}
// DECAY from the mids; LOW from the lows; WARMTH from the highs (the air follows it, as WARMTH moves both);
// AIR from the air. Each clamped to its knob's range.
inline void setMidsDecay (Params& p, float seconds) { p.decay = std::clamp (seconds, 0.2f, 4.0f); }
inline void setLowsDecay (Params& p, float seconds) { p.low = std::clamp (seconds / p.decay, 0.5f, 1.5f); }
inline void setHighsDecay (Params& p, float seconds)
{
    p.warmth = std::clamp ((1.0f - seconds / p.decay) / 0.65f, 0.0f, 1.0f);
}
inline void setAirDecay (Params& p, float seconds)
{
    const float high = std::max (0.08f, p.decay * (1.0f - 0.65f * p.warmth));
    p.air = std::clamp (seconds / std::max (1e-3f, high * (1.0f - 0.6f * p.warmth)), 0.5f, 1.5f);
}

// The voicing: the network's shape, not on the panel. The defaults are what cushion-measure's sweeps chose
// (docs/DESIGN.md has the tables). Set before prepare().
struct Design
{
    int lines = 64;                                 // the network's size: 16, 32 or 64 lines
    float lineMinMs = 20.0f, lineMaxMs = 65.0f;     // their lengths at SIZE 0.5 (x 0.6 .. 1.5 over SIZE)
    int erTaps = 96;                                // the early reflections on each side (8 .. 128)
    float erEndMs = 90.0f;                          // the last of them at SIZE 1 (25 + (end - 25) x scale)
    float erToLate = 0.0f, directToLate = 1.0f;     // what feeds the tail: the early reflections, the input
    float lateLevel = 3.2f, earlyLevel = 0.5f;      // the tail's and the reflections' levels at their knobs' full
    float motionMinHz = 0.06f, motionMaxHz = 0.35f; // MOTION's rotations: their rates
    float motionDepth = 0.9f;                       // and their angle at MOTION 1 (radians)
};

namespace detail
{
// a small, fast generator (xorshift32), seeded through splitmix32 so nearby seeds give unrelated rooms
struct Rng
{
    explicit Rng (uint32_t s)
    {
        uint32_t z = s + 0x9E3779B9u;
        z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
        z = (z ^ (z >> 13)) * 0xC2B2AE35u;
        x = (z ^ (z >> 16)) | 1u;
    }
    uint32_t next() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
    float uni() { return (float) (next() >> 8) * (1.0f / 16777216.0f); }       // [0, 1)
    float sign() { return (next() & 0x80000000u) ? -1.0f : 1.0f; }
    uint32_t x;
};

inline bool isPrime (int n)
{
    if (n < 2) return false;
    for (int d = 2; d * d <= n; ++d)
        if (n % d == 0) return false;
    return true;
}
inline int nextPrime (int n) { while (! isPrime (n)) ++n; return n; }

// y = (b0 + b1 z^-1) / (1 + a1 z^-1), transposed direct form II
struct FirstOrder
{
    float b0 = 1, b1 = 0, a1 = 0, z = 0;
    float process (float x) { const float y = b0 * x + z; z = b1 * x - a1 * y; return y; }
    void clear() { z = 0; }
    float magnitude (float hz, float fs) const   // |H| at a frequency
    {
        const float w = 6.2831853f * hz / fs;
        return magnitudeAt (std::cos (w), std::sin (w));
    }
    float magnitudeAt (float c, float s) const   // |H| at the frequency whose cos and sin (of w) are given
    {
        const float nr = b0 + b1 * c, ni = -b1 * s, dr = 1 + a1 * c, di = -a1 * s;
        return std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    // shelves by the bilinear transform (prewarped at fc): gain g (linear) below fc (low) or above (high),
    // 1 on the other side, the transition at fc on a log scale (the geometric mean of the two corners)
    void lowShelf (float g, float fc, float fs) { lowShelfK (g, prewarp (fc, fs)); }
    void highShelf (float g, float fc, float fs) { highShelfK (g, prewarp (fc, fs)); }
    static float prewarp (float fc, float fs) { return std::tan (3.14159265f * std::min (fc, 0.45f * fs) / fs); }
    void lowShelfK (float g, float K)
    {
        const float a = std::sqrt (g), b = 1.0f / a, d0 = 1 + b * K;
        b0 = (1 + a * K) / d0; b1 = (a * K - 1) / d0; a1 = (b * K - 1) / d0;
    }
    void highShelfK (float g, float K)
    {
        const float a = std::sqrt (g), b = 1.0f / a, d0 = b + K;
        b0 = (a + K) / d0; b1 = (K - a) / d0; a1 = (K - b) / d0;
    }
};

// a delay line, a power of two long, read anywhere (linear interpolation between samples)
struct Delay
{
    std::vector<float> buf;
    int mask = 0, w = 0;
    void allocate (int maxSamples)
    {
        int n = 1;
        while (n < maxSamples + 2) n <<= 1;
        buf.assign ((size_t) n, 0.0f);
        mask = n - 1; w = 0;
    }
    void clear() { std::fill (buf.begin(), buf.end(), 0.0f); w = 0; }
    void push (float x) { buf[(size_t) w] = x; w = (w + 1) & mask; }
    float at (int d) const { return buf[(size_t) ((w - 1 - d) & mask)]; }            // d samples ago (0: newest)
    float atFrac (float d) const
    {
        const int i = (int) d;
        const float f = d - (float) i;
        return at (i) + f * (at (i + 1) - at (i));
    }
};

// Schroeder allpass: w = x + g w[n-M], y = -g w + w[n-M]
struct Allpass
{
    Delay d; int len = 1; float g = 0;
    float process (float x)
    {
        const float wm = d.at (len - 1);
        const float wn = x + g * wm;
        d.push (wn);
        return wm - g * wn;
    }
};

// the fast Walsh-Hadamard transform (n a power of two), scaled by 1/sqrt(n) to stay orthogonal (lossless)
inline void hadamard (float* v, int n, float scale)
{
    for (int h = 1; h < n; h <<= 1)
        for (int i = 0; i < n; i += h << 1)
            for (int j = i; j < i + h; ++j)
            {
                const float a = v[j], b = v[j + h];
                v[j] = a + b; v[j + h] = a - b;
            }
    for (int i = 0; i < n; ++i) v[i] *= scale;
}

// a one-pole glide's coefficient: a time constant in seconds, for a step taken every `every` samples
inline float glide (float seconds, float fs, int every = 1)
{
    return 1.0f - std::exp (-(float) every / std::max (1.0f, seconds * fs));
}
// a raised cosine from 0 to 1 over x in 0..1: the crossfades' shape (equal gain: the two sides are the same
// sound, a few milliseconds apart, so their sum keeps its level)
inline float rise (float x) { return 0.5f - 0.5f * std::cos (3.14159265f * std::clamp (x, 0.0f, 1.0f)); }
} // namespace detail

// WIDTH and TONE on a wet signal, each smoothed (no step when a knob moves). WIDTH scales the side (L - R) and
// leaves the mid (L + R) alone: 0 mono, 1 untouched, 2 the side doubled; the mono sum is the same at every WIDTH. TONE is a tilt: the signal plus a
// share of its lows (below 250 Hz, a one-pole lowpass) and of its highs (above 2.5 kHz, what a one-pole lowpass
// leaves): fixed filters, moving gains, so a sweep never changes a filter's coefficients. The live reverb's wet
// goes through one; so does the impulse responses' (the plugin's IR mode), so the knobs act the same on both.
class Colour
{
public:
    void prepare (float sampleRate)
    {
        fs = sampleRate;
        lpA = 1.0f - std::exp (-6.2831853f * 250.0f / fs);
        hpA = 1.0f - std::exp (-6.2831853f * 2500.0f / fs);
        k = detail::glide (0.015f, fs);
        clear(); snap();
    }
    void set (float width, float tone)
    {
        widthT = std::clamp (width, 0.0f, 2.0f);
        const float t = (std::clamp (tone, 0.0f, 1.0f) - 0.5f) * 2.0f;             // -1 .. 1: up to 6 dB of tilt
        lowT = std::pow (10.0f, -3.0f * t / 20.0f) - 1.0f;                           // 3 dB at 250 Hz, the other way
        highT = std::pow (10.0f, 6.0f * t / 20.0f) - 1.0f;                           // 6 dB at 2.5 kHz
    }
    void snap() { widthNow = widthT; lowNow = lowT; highNow = highT; }
    void clear() { for (auto* z : { lp, hp }) z[0] = z[1] = 0; }
    void process (float& L, float& R)
    {
        widthNow += k * (widthT - widthNow);
        lowNow += k * (lowT - lowNow);
        highNow += k * (highT - highNow);
        const float mid = 0.5f * (L + R), side = 0.5f * (L - R) * widthNow;
        float x[2] = { mid + side, mid - side };
        for (int c = 0; c < 2; ++c)
        {
            lp[c] += lpA * (x[c] - lp[c]);
            hp[c] += hpA * (x[c] - hp[c]);
            x[c] += lowNow * lp[c] + highNow * (x[c] - hp[c]);
        }
        L = x[0]; R = x[1];
    }
private:
    float fs = 48000, lpA = 0, hpA = 0, k = 0.01f;
    float widthT = 0.8f, widthNow = 0.8f, lowT = 0, lowNow = 0, highT = 0, highNow = 0;
    float lp[2] {}, hp[2] {};
};

// A pre-delay that never jumps: a new time is reached by a short crossfade from the old read point to the new
// one (no pitch glide, no click). While a crossfade runs, a further change waits for it, then goes straight to
// the latest time. Mono (the plugin's IR mode feeds its convolution the sum of the two sides).
class PreDelay
{
public:
    void prepare (float sampleRate, float maxMs)
    {
        fs = sampleRate;
        buf.allocate ((int) std::ceil (maxMs * 0.001f * fs) + 2);
        step = 1.0f / std::max (1.0f, kFadeMs * 0.001f * fs);
        clear();
    }
    void set (float ms) { want = std::clamp ((int) std::lround (ms * 0.001f * fs), 0, buf.mask - 1); }
    void snap() { now = next = want; x = 1; }
    void clear() { buf.clear(); snap(); }
    float process (float in)
    {
        buf.push (in);
        if (x >= 1.0f)
        {
            if (want == now) return buf.at (now);
            next = want; x = 0;
        }
        x += step;
        const float g = detail::rise (x), y = (1 - g) * buf.at (now) + g * buf.at (next);
        if (x >= 1.0f) now = next;
        return y;
    }
private:
    static constexpr float kFadeMs = 30.0f;
    float fs = 48000, step = 0.001f, x = 1;
    detail::Delay buf;
    int now = 0, next = 0, want = 0;
};

// How each knob moves (what Alex's first tests asked for: no knob makes a noise of its own):
//   MIX, WIDTH, TONE, EARLY, DIFFUSION, and WARMTH on the reflections: their gains glide (15 ms).
//   DECAY, LOW DECAY, WARMTH and AIR on the tail: the four decay times glide (60 ms, on a log scale), and every
//     line's filters are recomputed from them every 16 samples while they move, a tiny step each time.
//   MOTION: its depth glides (100 ms); the rotations keep turning from where they were.
//   SIZE: the lines' lengths glide (as a tape's speed would: the tail bends in pitch while it moves, a little),
//     their losses following their lengths; the reflections, whose pattern SIZE scales, crossfade (40 ms) from
//     the old pattern to the new.
//   PRE-DELAY: the reflections and the tail's input crossfade (40 ms) from the old time to the new.
//   ROOM: another room is another network. The new one is built beside the old, empty, and takes the input over
//     (20 ms); the old one rings out, faded over half the decay time (0.3 .. 1.5 s), and is cleared afterwards,
//     a few lines a block. The reflections crossfade to the new room's.
// A change that arrives while its crossfade runs waits for it, then goes straight to the latest value.
class Reverb
{
public:
    static constexpr int kLines = 64, kTaps = 128, kGroups = 3;   // (the most; the design says how many run)

    void setDesign (const Design& d) { design = d; }
    const Design& getDesign() const { return design; }

    void prepare (double sampleRate)
    {
        fs = (float) sampleRate;
        nLines = std::clamp (design.lines, 2, kLines);
        while (nLines & (nLines - 1)) --nLines;                                  // (a power of two)
        lineScale = 1.0f / std::sqrt ((float) nLines);
        nTaps = std::clamp (design.erTaps, 8, kTaps);
        const float longest = 1.5f * 1.05f * 0.001f * design.lineMaxMs * 1.2f;   // (x size, jitter)
        for (auto& n : net)
            for (auto& l : n.line) l.allocate ((int) std::ceil (longest * fs) + 8);
        const float erEnd = 0.001f * (25.0f + (design.erEndMs - 25.0f) * 1.5f);
        for (auto& b : pre) b.allocate ((int) std::ceil ((0.061f + erEnd + 0.002f) * fs)); // pre-delay + reflections
        for (auto& e : es)
            for (int c = 0; c < 2; ++c)
                for (int g = 0; g < kGroups; ++g)
                    e.ap[c][g].d.allocate ((int) std::ceil (0.006f * fs));
        colour.prepare (fs);
        kLowK = detail::FirstOrder::prewarp (kLowHz, fs);
        kHighK = detail::FirstOrder::prewarp (kHighHz, fs);
        kAirK = detail::FirstOrder::prewarp (kAirHz, fs);
        const float wm = 6.2831853f * kMidHz / fs;
        midC = std::cos (wm); midS = std::sin (wm);
        kGain = detail::glide (0.015f, fs);
        kDecay = detail::glide (0.06f, fs, 16);
        kMotion = detail::glide (0.1f, fs, 16);
        kLate = detail::glide (0.005f, fs);
        kGlide = detail::glide (0.1f, fs);
        inStep = 1.0f / (0.02f * fs);
        earlyStep = 1.0f / (0.04f * fs);
        prepared = true;
        setParams (p);
        reset();
    }

    // silence, and every knob where it is set (no glide)
    void reset()
    {
        if (! prepared) return;
        for (auto& n : net) { for (auto& l : n.line) l.clear(); n.cleared = kLines; }
        for (auto& b : pre) b.clear();
        for (auto& e : es) clearEarly (e);
        colour.clear();
        tick = 0;
        settle();
    }

    // every knob where it is set at once, without touching what plays (the displays' copy, tools, tests)
    void settle()
    {
        if (! prepared) return;
        makePlan (p.seed, p.size);
        Net& n = net[cur];
        planToNet (n, p.seed, true);
        n.on = true; n.in = 1; n.inTarget = 1; n.fadeLeft = 0;
        net[1 - cur].on = false;
        planToEarly (es[ec]);
        fading = false;
        std::copy (tTarget, tTarget + 4, tNow);
        decayMoving = false;
        coefs (n, false);
        lateNow = lateTarget();
        erGain = erGainT; apG = apGT;
        for (int g = 0; g < kGroups; ++g) lpA[g] = lpAT[g];
        colour.snap();
        mixNow = mixTarget;
        outNow = outTarget;
        motionNow = motionT;
        turn (n, false);
        sizeDirty = false;
    }

    void setParams (const Params& np)
    {
        Params q = np;
        q.mix = std::clamp (q.mix, 0.0f, 1.0f);
        q.size = std::clamp (q.size, 0.0f, 1.0f);
        q.decay = std::clamp (q.decay, 0.2f, 4.0f);
        q.low = std::clamp (q.low, 0.5f, 1.5f);
        q.warmth = std::clamp (q.warmth, 0.0f, 1.0f);
        q.air = std::clamp (q.air, 0.5f, 1.5f);
        q.early = std::clamp (q.early, 0.0f, 1.0f);
        q.diffusion = std::clamp (q.diffusion, 0.0f, 1.0f);
        q.predelay = std::clamp (q.predelay, 0.0f, 60.0f);
        q.motion = std::clamp (q.motion, 0.0f, 1.0f);
        q.width = std::clamp (q.width, 0.0f, 2.0f);
        q.output = std::clamp (q.output, -12.0f, 12.0f);
        q.tone = std::clamp (q.tone, 0.0f, 1.0f);
        if (differs (q.size, p.size)) sizeDirty = true;
        p = q;
        mixTarget = q.mix;
        outTarget = std::fabs (q.output) < 0.005f ? 1.0f : std::pow (10.0f, q.output / 20.0f);   // (0 dB: exactly 1)

        // the tail's four decay times (log seconds: a glide in proportion)
        const auto t = decayTimesOf (q);
        const float logs[4] = { std::log (t.low), std::log (t.mid), std::log (t.high), std::log (t.air) };
        for (int i = 0; i < 4; ++i)
            if (differs (logs[i], tTarget[i])) { tTarget[i] = logs[i]; decayMoving = true; }

        // the reflections' colour and level, MOTION, WIDTH and TONE
        const float w = q.warmth;
        const float hz[kGroups] = { 12000.0f * (1 - 0.5f * w), 6500.0f * (1 - 0.5f * w), 3500.0f * (1 - 0.5f * w) };
        for (int g = 0; g < kGroups; ++g)
            lpAT[g] = 1.0f - std::exp (-6.2831853f * std::min (hz[g], 0.45f * fs) / fs);
        apGT = 0.7f * q.diffusion;
        erGainT = design.earlyLevel * q.early;
        motionT = q.motion;
        colour.set (q.width, q.tone);
    }

    const Params& params() const { return p; }

    // OUTPUT's gain, a step toward its target (a one-pole glide in floats stalls a few 1e-5 short: within 1e-4, a
    // thousandth of a dB, it lands, so 0 dB is exactly 1 again)
    void glideOut()
    {
        outNow += kGain * (outTarget - outNow);
        if (std::fabs (outTarget - outNow) < 1e-4f) outNow = outTarget;
    }

    // exactly different (a knob that moved at all), said without == on floats
    static bool differs (float a, float b) { return a < b || a > b; }
    static bool differs (const Params& a, const Params& b)
    {
        return differs (a.mix, b.mix) || differs (a.size, b.size) || differs (a.decay, b.decay) || differs (a.low, b.low)
            || differs (a.warmth, b.warmth) || differs (a.air, b.air) || differs (a.early, b.early)
            || differs (a.diffusion, b.diffusion) || differs (a.predelay, b.predelay) || differs (a.motion, b.motion)
            || differs (a.width, b.width) || differs (a.tone, b.tone) || a.seed != b.seed
            || differs (a.output, b.output);
    }
    bool active() const { return mixTarget > 0.0005f || mixNow > 0.0005f; }

    // the four decay times the network aims at (s): lows, mids, highs (~3 kHz), air (~10 kHz)
    void decayTimes (float& tLow, float& tMid, float& tHigh, float& tAir) const
    {
        const auto t = decayTimesOf (p);
        tLow = t.low; tMid = t.mid; tHigh = t.high; tAir = t.air;
    }

    /** In place or not; inR/outR may be null (mono). Mix 0 computes no reverb: the input passes at OUTPUT's level
        (untouched at 0 dB). */
    void process (const float* inL, const float* inR, float* outL, float* outR, int n)
    {
        if (! active())
        {
            const bool unity = ! differs (outTarget, 1.0f) && ! differs (outNow, 1.0f);
            for (int i = 0; i < n; ++i)
            {
                const float xL = inL[i], xR = inR ? inR[i] : inL[i];
                if (unity) { outL[i] = xL; if (outR) outR[i] = xR; continue; }
                glideOut();
                outL[i] = outNow * xL;
                if (outR) outR[i] = outNow * xR;
            }
            return;
        }
        update();
        for (int i = 0; i < n; ++i)
        {
            const float xL = inL[i], xR = inR ? inR[i] : inL[i];
            float wL, wR;
            wet (xL, xR, wL, wR);
            mixNow += 0.0015f * (mixTarget - mixNow);
            glideOut();
            const float dry = outNow * std::sqrt (1.0f - mixNow), wt = outNow * std::sqrt (mixNow);
            outL[i] = dry * xL + wt * wL;
            if (outR) outR[i] = dry * xR + wt * wR;
        }
    }

    /** The wet only (WIDTH and TONE applied; MIX and OUTPUT ignored): for a host that mixes it itself (the plugin, which
        crossfades it with its impulse responses). inR may be null (mono in). */
    void processWet (const float* inL, const float* inR, float* wetL, float* wetR, int n)
    {
        update();
        for (int i = 0; i < n; ++i)
            wet (inL[i], inR ? inR[i] : inL[i], wetL[i], wetR[i]);
    }

    // (tests, tools) the network's size and its delay lengths, in samples
    int lineCount() const { return nLines; }
    int lineLength (int k) const { return (int) net[cur].lenTarget[k]; }

    // (displays, tools; not real-time) what the room is, read back from what was built:
    // the decay time (T60, s) at a frequency, from each line's actual loss per pass, averaged over the lines
    float decayAt (float hz) const
    {
        const Net& n = net[cur];
        double sum = 0;
        for (int k = 0; k < nLines; ++k)
        {
            float g = n.gMid[k];
            for (const auto& s : n.att[k]) g *= s.magnitude (hz, fs);
            const float db = 20.0f * std::log10 (std::max (g, 1e-9f));
            sum += db < 0 ? -60.0 * (double) n.lenNow[k] / (double) fs / (double) db : 100.0;
        }
        return (float) (sum / std::max (1, nLines));
    }
    // the early reflections: how many a side, and each one's time (ms, after the input), gain and group (0..2)
    int earlyCount() const { return nTaps; }
    void earlyTap (int side, int t, float& ms, float& gain, int& group) const
    {
        const Early& e = es[ec];
        const Tap& tp = e.taps[side & 1][std::clamp (t, 0, nTaps - 1)];
        ms = 1000.0f * (float) (e.pre + tp.delay) / fs; gain = tp.gain; group = tp.group;
    }
    // when the tail's first echoes arrive (ms, after the input): the shortest line, after the pre-delay
    float tailStartMs() const
    {
        float shortest = 1e9f;
        for (int k = 0; k < nLines; ++k) shortest = std::min (shortest, net[cur].lenTarget[k]);
        return 1000.0f * ((float) es[ec].pre + shortest) / fs;
    }
    // (tests) whether a ROOM change or a crossfade is still under way
    bool changing() const { return net[1 - cur].on || fading || decayMoving || net[cur].gliding; }

private:
    struct Tap { int delay = 0; float gain = 0; uint8_t side = 0, group = 0; };

    // one late network: its lines, their lengths and losses, its signs and rotations
    struct Net
    {
        detail::Delay line[kLines];
        float lenTarget[kLines] {}, lenNow[kLines] {}, gMid[kLines] {};
        detail::FirstOrder att[kLines][3];
        float bL[kLines] {}, bR[kLines] {}, cL[kLines] {}, cR[kLines] {};
        float rate[kLines / 2] {}, phase[kLines / 2] {}, rc[kLines / 2] {}, rs[kLines / 2] {};
        uint32_t seed = 0;
        bool on = false, gliding = false;
        float in = 1, inTarget = 1;          // its input's share, 0..1 (a ROOM change hands the input over)
        float step[kLines][10] {};           // the filters' and gains' increments a sample, toward the new losses
        int rampLeft = 0;
        int fadeLeft = 0, fadeLen = 1;       // ringing out: its output fading
        int cleared = kLines;                // after it stops: how many lines are cleared again
    };
    // one set of early reflections and the pre-delay with them
    struct Early
    {
        Tap taps[2][kTaps];
        detail::Allpass ap[2][kGroups];
        float lp[2][kGroups] {};
        int pre = 0;
        uint32_t seed = 0;
        float size = -1, predelay = -1;
    };
    // what a seed and a size make (computed in place: nothing allocated)
    struct Plan
    {
        float len[kLines], bL[kLines], bR[kLines], cL[kLines], cR[kLines], rate[kLines / 2], phase[kLines / 2];
        Tap taps[2][kTaps];
        int apLen[2][kGroups];
    };

    // The room a seed and a size make: the random draws in the order 0.3.0 made them, so each ROOM is the room it was.
    void makePlan (uint32_t seed, float size)
    {
        detail::Rng rng (seed);
        Plan& pl = plan;
        const float scale = 0.6f + 0.9f * size;

        // the late network: the lengths spread on a log scale over the design's range (x scale), each
        // jittered within its step, then the next prime number of samples, all different (no common factors:
        // no shared modes)
        const float lo = std::log (0.001f * design.lineMinMs * scale * fs), hi = std::log (0.001f * design.lineMaxMs * scale * fs);
        int prev = 0;
        for (int k = 0; k < nLines; ++k)
        {
            const float x = lo + (hi - lo) * ((float) k + 0.5f + 0.8f * (rng.uni() - 0.5f)) / (float) nLines;
            const int n = detail::nextPrime (std::max ((int) std::exp (x), prev + 1));
            pl.len[k] = (float) n;
            prev = n;
        }
        // the lines' order shuffled, so neighbours in the matrix are not neighbours in length
        for (int k = nLines - 1; k > 0; --k)
        {
            const int j = (int) (rng.next() % (uint32_t) (k + 1));
            std::swap (pl.len[k], pl.len[j]);
        }

        // in and out: random signs. R reads half the lines with their sign flipped, so the two outputs are
        // orthogonal. Which half matters: a long line loses more each pass than a short one, so it reaches the
        // output weaker, and if the flipped half were mostly long (or mostly short) lines, L and R would share
        // what the other half brings: correlated. (A fixed pattern, such as a Walsh function, is worse: it
        // lines up with the Hadamard matrix's own rows.) So the lines go in pairs of neighbouring lengths, and
        // in each pair one is flipped, at random which: the two halves balance.
        int byLength[kLines] {};
        for (int k = 0; k < nLines; ++k) byLength[k] = k;
        std::sort (byLength, byLength + nLines, [&pl] (int a, int b) { return pl.len[a] < pl.len[b]; });
        float flip[kLines] {};
        for (int k = 0; k + 1 < nLines; k += 2)
        {
            const float f = rng.sign();
            flip[byLength[k]] = f; flip[byLength[k + 1]] = -f;
        }
        for (int k = 0; k < nLines; ++k)
        {
            pl.bL[k] = rng.sign() * lineScale;
            pl.bR[k] = rng.sign() * lineScale;
            const float s = rng.sign();
            pl.cL[k] = s * lineScale;
            pl.cR[k] = s * lineScale * flip[k];
        }

        // early reflections: times drawn with a density growing as t^2 (as a room's image sources do), from
        // the first wall bounce t0 to t1; amplitude falls as 1/t with a random spread; random signs (velvet).
        // Their times count from the pre-delay.
        const float t0 = (2.5f + 3.0f * scale) * 0.001f, t1 = (25.0f + (design.erEndMs - 25.0f) * scale) * 0.001f;
        for (int c = 0; c < 2; ++c)
        {
            float tt[kTaps] {};
            for (int t = 0; t < nTaps; ++t)
            {
                const float u = rng.uni();
                tt[t] = std::cbrt (t0 * t0 * t0 + u * (t1 * t1 * t1 - t0 * t0 * t0));
            }
            std::sort (tt, tt + nTaps);
            float e = 0;
            for (int t = 0; t < nTaps; ++t)
            {
                Tap& tp = pl.taps[c][t];
                tp.delay = std::max (1, (int) std::lround (tt[t] * fs));
                tp.gain = rng.sign() * std::pow (t0 / tt[t], 0.9f) * (0.6f + 0.4f * rng.uni());
                tp.side = (uint8_t) (rng.uni() < 0.7f ? c : 1 - c);
                tp.group = (uint8_t) (4 * t < nTaps ? 0 : 8 * t < 5 * nTaps ? 1 : 2);   // (a quarter, 3/8, 3/8)
                e += tp.gain * tp.gain;
            }
            const float norm = 1.0f / std::sqrt (std::max (e, 1e-9f));
            for (int t = 0; t < nTaps; ++t) pl.taps[c][t].gain *= norm;
        }
        // the rotations' rates and starting phases
        for (int q = 0; q < nLines / 2; ++q)
        {
            pl.rate[q] = design.motionMinHz + (design.motionMaxHz - design.motionMinHz) * rng.uni();
            pl.phase[q] = 6.2831853f * rng.uni();
        }
        static constexpr float kApMs[2][kGroups] = { { 1.1f, 2.3f, 3.7f }, { 1.3f, 2.7f, 4.1f } };
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g)
                pl.apLen[c][g] = std::max (1, (int) std::lround (kApMs[c][g] * 0.001f * fs * (0.7f + 0.3f * scale)));
    }

    // a network from the plan: all of it (a new room), or only the lengths it should glide to (a new SIZE)
    void planToNet (Net& n, uint32_t seed, bool whole)
    {
        for (int k = 0; k < nLines; ++k) n.lenTarget[k] = plan.len[k];
        if (! whole) { n.gliding = true; return; }
        n.seed = seed;
        for (int k = 0; k < nLines; ++k)
        {
            n.lenNow[k] = plan.len[k];
            n.bL[k] = plan.bL[k]; n.bR[k] = plan.bR[k]; n.cL[k] = plan.cL[k]; n.cR[k] = plan.cR[k];
            for (auto& s : n.att[k]) s.clear();
        }
        for (int q = 0; q < nLines / 2; ++q) { n.rate[q] = plan.rate[q]; n.phase[q] = plan.phase[q]; }
        n.gliding = false;
    }

    void planToEarly (Early& e)
    {
        for (int c = 0; c < 2; ++c)
        {
            for (int t = 0; t < nTaps; ++t) e.taps[c][t] = plan.taps[c][t];
            for (int g = 0; g < kGroups; ++g) e.ap[c][g].len = plan.apLen[c][g];
        }
        e.pre = (int) std::lround (p.predelay * 0.001f * fs);
        e.seed = p.seed; e.size = p.size; e.predelay = p.predelay;
    }

    static void clearEarly (Early& e)
    {
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g) { e.ap[c][g].d.clear(); e.lp[c][g] = 0; }
    }

    // once a block, before the samples: start what the knobs asked for and could not do in setParams
    // (setParams touches no buffer: a host may call it before prepare)
    void update()
    {
        // a network that has rung out is cleared again, a few lines a block
        for (auto& n : net)
            if (! n.on && n.cleared < nLines)
                for (int i = 0; i < 4 && n.cleared < nLines; ++i) n.line[n.cleared++].clear();

        // ROOM: a new network beside the old (one at a time: the next waits until the old has rung out)
        if (p.seed != net[cur].seed && ! net[1 - cur].on)
        {
            Net& o = net[cur];
            Net& n = net[1 - cur];
            while (n.cleared < nLines) n.line[n.cleared++].clear();
            makePlan (p.seed, p.size);
            planToNet (n, p.seed, true);
            coefs (n, false);
            turn (n, false);
            n.on = true; n.in = 0; n.inTarget = 1; n.fadeLeft = 0;
            o.inTarget = 0;
            o.fadeLen = o.fadeLeft = std::max (1, (int) (std::clamp (0.5f * p.decay, 0.3f, 1.5f) * fs));
            cur = 1 - cur;
            sizeDirty = false;      // (the new room has the latest size; the old one is on its way out)
        }
        // SIZE: the lines glide to their new lengths
        if (sizeDirty)
        {
            makePlan (net[cur].seed, p.size);
            planToNet (net[cur], net[cur].seed, false);
            sizeDirty = false;
        }
        // SIZE, PRE-DELAY, ROOM: the reflections crossfade to the new pattern
        Early& e = es[ec];
        if (! fading && (e.seed != p.seed || differs (e.size, p.size) || differs (e.predelay, p.predelay)))
        {
            Early& f = es[1 - ec];
            makePlan (p.seed, p.size);
            planToEarly (f);
            clearEarly (f);
            fading = true; earlyX = -kWarm;      // (the new set runs unheard first, its allpasses filling)
        }
    }

    float lateTarget() const { return design.lateLevel / std::sqrt (std::max (0.2f, std::exp (tTarget[1]))); }

    // one sample of the wet
    void wet (float xL, float xR, float& wL, float& wR)
    {
        using namespace detail;
        pre[0].push (xL); pre[1].push (xR);
        erGain += kGain * (erGainT - erGain);
        apG += kGain * (apGT - apG);
        for (int g = 0; g < kGroups; ++g) lpA[g] += kGain * (lpAT[g] - lpA[g]);

        // every 16 samples: MOTION's angles, and the losses while the decay times or the lengths move
        if ((tick & 15) == 0)
        {
            motionNow += kMotion * (motionT - motionNow);
            if (decayMoving)
            {
                bool still = true;
                for (int i = 0; i < 4; ++i)
                {
                    tNow[i] += kDecay * (tTarget[i] - tNow[i]);
                    if (std::fabs (tTarget[i] - tNow[i]) < 1e-4f) tNow[i] = tTarget[i];
                    else still = false;
                }
                if (still) decayMoving = false;
            }
            for (auto& n : net)
            {
                if (! n.on) continue;
                bool wasGliding = n.gliding;
                if (n.gliding)
                {
                    float far = 0;
                    for (int k = 0; k < nLines; ++k) far = std::max (far, std::fabs (n.lenTarget[k] - n.lenNow[k]));
                    if (far < 0.01f) { for (int k = 0; k < nLines; ++k) n.lenNow[k] = n.lenTarget[k]; n.gliding = false; }
                }
                if (decayMoving || wasGliding || tNowChanged) coefs (n, true);
                turn (n, true);
            }
            tNowChanged = decayMoving;
        }
        ++tick;
        const float lateT = design.lateLevel / std::sqrt (std::max (0.2f, std::exp (tNow[1])));
        lateNow += kLate * (lateT - lateNow);

        // early: each output side's taps, in three groups, each darker and more smeared than the last; while
        // a crossfade runs, the old pattern and the new
        float er[2] = { 0, 0 }, d[2] = { 0, 0 };
        if (! fading)
        {
            early (es[ec], 1.0f, er);
            d[0] = pre[0].at (es[ec].pre); d[1] = pre[1].at (es[ec].pre);
        }
        else
        {
            earlyX += earlyStep;
            const float gNew = rise (earlyX), gOld = 1.0f - gNew;
            Early& o = es[ec];
            Early& n = es[1 - ec];
            early (o, gOld, er);
            early (n, gNew, er);
            for (int c = 0; c < 2; ++c) d[c] = gOld * pre[c].at (o.pre) + gNew * pre[c].at (n.pre);
            if (earlyX >= 1.0f) { ec = 1 - ec; fading = false; }
        }

        // late: each network running (two while a ROOM change hands over)
        const float uL = design.erToLate * er[0] + design.directToLate * d[0];
        const float uR = design.erToLate * er[1] + design.directToLate * d[1];
        float lateL = 0, lateR = 0;
        for (auto& n : net)
            if (n.on) late (n, uL, uR, lateL, lateR);
        kDenormal = -kDenormal;

        wL = erGain * er[0] + lateNow * lateL;
        wR = erGain * er[1] + lateNow * lateR;
        colour.process (wL, wR);
    }

    void early (Early& e, float weight, float* er)
    {
        for (int c = 0; c < 2; ++c)
        {
            float gsum[kGroups] = { 0, 0, 0 };
            for (int t = 0; t < nTaps; ++t)
            {
                const Tap& tp = e.taps[c][t];
                gsum[tp.group] += tp.gain * pre[tp.side].at (e.pre + tp.delay);
            }
            for (int g = 0; g < kGroups; ++g)
            {
                e.lp[c][g] += lpA[g] * (gsum[g] - e.lp[c][g]);
                e.ap[c][g].g = apG;
                er[c] += weight * e.ap[c][g].process (e.lp[c][g]);
            }
        }
    }

    // read every line, take what one pass loses, turn and mix, feed back with the input
    void late (Net& n, float uL, float uR, float& outL, float& outR)
    {
        float o[kLines], v[kLines];
        if (n.gliding)
            for (int k = 0; k < nLines; ++k) n.lenNow[k] += kGlide * (n.lenTarget[k] - n.lenNow[k]);
        if (n.rampLeft > 0)
        {
            for (int k = 0; k < nLines; ++k)
            {
                const float* st = n.step[k];
                for (int i = 0; i < 3; ++i) { n.att[k][i].b0 += st[3 * i]; n.att[k][i].b1 += st[3 * i + 1]; n.att[k][i].a1 += st[3 * i + 2]; }
                n.gMid[k] += st[9];
            }
            --n.rampLeft;
        }
        for (int k = 0; k < nLines; ++k)
        {
            float r = n.line[k].atFrac (n.lenNow[k] - 1.0f);
            for (auto& s : n.att[k]) r = s.process (r);
            o[k] = r * n.gMid[k];
            v[k] = o[k];
        }
        const int h = nLines / 2;
        for (int q = 0; q < h; ++q)                                              // MOTION: Givens rotations
        {
            const float a = v[q], b = v[q + h];
            v[q] = n.rc[q] * a - n.rs[q] * b;
            v[q + h] = n.rs[q] * a + n.rc[q] * b;
        }
        detail::hadamard (v, nLines, lineScale);
        if (n.in < n.inTarget) n.in = std::min (n.inTarget, n.in + inStep);
        else if (n.in > n.inTarget) n.in = std::max (n.inTarget, n.in - inStep);
        const float share = detail::rise (n.in), iL = share * uL, iR = share * uR;
        float sL = 0, sR = 0;
        for (int k = 0; k < nLines; ++k)
        {
            n.line[k].push (v[k] + n.bL[k] * iL + n.bR[k] * iR + kDenormal);
            sL += n.cL[k] * o[k];
            sR += n.cR[k] * o[k];
        }
        float g = 1.0f;
        if (n.fadeLeft > 0)                                                      // ringing out
        {
            g = 1.0f - detail::rise (1.0f - (float) n.fadeLeft / (float) n.fadeLen);
            if (--n.fadeLeft == 0) { n.on = false; n.cleared = 0; }
        }
        outL += g * sL; outR += g * sR;
    }

    // Jot and Chaigne's rule: each line's loss in proportion to its length, so every mode decays at the rate
    // its frequency should, whichever lines it lives in (no mode outlasting the rest: no ringing). From the
    // decay times as they now stand (gliding) and the lengths as they now stand (gliding).
    // ramp: reach them over the next 16 samples, a little each sample (the next 16-sample step takes over then)
    void coefs (Net& n, bool ramp)
    {
        const float tLow = std::exp (tNow[0]), tMid = std::exp (tNow[1]), tHigh = std::exp (tNow[2]), tAir = std::exp (tNow[3]);
        constexpr float kDbToLn = 0.1151292546f;                                 // ln(10) / 20
        detail::FirstOrder a[3];
        for (int k = 0; k < nLines; ++k)
        {
            const float d = n.lenNow[k] / fs;                                    // seconds a pass
            const float dbLow = -60.0f * d / tLow, dbMid = -60.0f * d / tMid;
            const float dbHigh = -60.0f * d / tHigh, dbAir = -60.0f * d / tAir;
            a[0].lowShelfK (std::exp ((dbLow - dbMid) * kDbToLn), kLowK);
            a[1].highShelfK (std::exp ((dbHigh - dbMid) * kDbToLn), kHighK);
            a[2].highShelfK (std::exp ((dbAir - dbHigh) * kDbToLn), kAirK);
            // first-order shelves are gentle: the 2 kHz one still takes a little at 707 Hz (the mids' centre),
            // and DECAY came out ~8% short. The mid gain makes up for what the shelves take there, exactly
            const float atMid = a[0].magnitudeAt (midC, midS) * a[1].magnitudeAt (midC, midS) * a[2].magnitudeAt (midC, midS);
            const float g = std::min (0.9999f, std::exp (dbMid * kDbToLn) / atMid);
            auto& at = n.att[k];
            if (! ramp)
            {
                for (int i = 0; i < 3; ++i) { at[i].b0 = a[i].b0; at[i].b1 = a[i].b1; at[i].a1 = a[i].a1; }
                n.gMid[k] = g;
                continue;
            }
            float* st = n.step[k];
            for (int i = 0; i < 3; ++i)
            {
                st[3 * i] = (a[i].b0 - at[i].b0) * (1.0f / 16.0f);
                st[3 * i + 1] = (a[i].b1 - at[i].b1) * (1.0f / 16.0f);
                st[3 * i + 2] = (a[i].a1 - at[i].a1) * (1.0f / 16.0f);
            }
            st[9] = (g - n.gMid[k]) * (1.0f / 16.0f);
        }
        n.rampLeft = ramp ? 16 : 0;
    }

    // MOTION: the angles (each a rotation: the mixing stays lossless); advance: every 16 samples
    void turn (Net& n, bool advance)
    {
        const float dt = 16.0f / fs, amount = design.motionDepth * motionNow;
        for (int q = 0; q < nLines / 2; ++q)
        {
            if (advance)
            {
                n.phase[q] += 6.2831853f * n.rate[q] * dt;
                if (n.phase[q] > 6.2831853f) n.phase[q] -= 6.2831853f;
            }
            const float a = amount * std::sin (n.phase[q]);
            n.rc[q] = std::cos (a); n.rs[q] = std::sin (a);
        }
    }

    static constexpr float kLowHz = 180.0f, kHighHz = 3000.0f, kAirHz = 7000.0f, kMidHz = 707.0f;

    float fs = 48000;
    Design design;
    Params p;
    bool prepared = false, sizeDirty = false;
    int nLines = 64, nTaps = 96;
    float lineScale = 0.125f;
    Net net[2];
    int cur = 0;
    detail::Delay pre[2];
    Early es[2];
    int ec = 0;
    bool fading = false;
    static constexpr float kWarm = 0.2f;   // (of the 40 ms crossfade: 8 ms, longer than the longest allpass)
    float earlyX = 0, earlyStep = 0.001f;
    Plan plan;
    Colour colour;
    float kLowK = 0, kHighK = 0, kAirK = 0, midC = 1, midS = 0;
    float kGain = 0.001f, kDecay = 0.01f, kMotion = 0.01f, kLate = 0.01f, kGlide = 0.0002f, inStep = 0.001f;
    float tTarget[4] {}, tNow[4] {};
    bool decayMoving = false, tNowChanged = false;
    float lpA[kGroups] {}, lpAT[kGroups] {}, apG = 0, apGT = 0, erGain = 0.35f, erGainT = 0.35f;
    float motionNow = 0, motionT = 0, lateNow = 3.0f;
    float mixNow = 0, mixTarget = 0.3f, kDenormal = 1e-20f;
    float outNow = 1, outTarget = 1;
    uint32_t tick = 0;
};

} // namespace cushion
