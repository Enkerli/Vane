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
//   out = dry and wet, equal power (MIX); WIDTH and TONE on the wet only.
//
// No JUCE dependency; allocation only in prepare(); process() is real-time safe.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace cushion
{

// What the panel sets.
struct Params
{
    float mix = 0.3f;         // wet share, 0..1 (equal power: 0.5 is -3 dB each)
    float size = 0.5f;        // 0..1: a booth to a large rehearsal room (the delays' scale, 0.6x .. 1.5x)
    float decay = 1.1f;       // seconds: the decay time (T60) in the mids, 500 Hz to 1 kHz; 0.2 .. 4
    float low = 0.9f;         // the lows' decay (below ~180 Hz) as a share of DECAY, 0.5 .. 1.5 (wood
                              // panels take some bass: under 1 keeps a small room from booming)
    float warmth = 0.6f;      // 0..1: how much sooner the highs and the air die than the mids (carpet, fabric)
    float early = 0.7f;       // 0..1: the early reflections' level
    float diffusion = 0.6f;   // 0..1: the reflections smeared (0: distinct taps; 1: soft bursts)
    float predelay = 6.0f;    // ms, 0..60
    float motion = 0.35f;     // 0..1: how much the late mixing turns (0: a fixed network)
    float width = 0.8f;       // 0..1: the wet's stereo width (0 mono)
    float tone = 0.5f;        // 0..1: the wet's tilt, darker to brighter (0.5 flat)
    uint32_t seed = 1;        // another room of the same kind: other reflection times, delays, signs
};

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
        const float w = 6.2831853f * hz / fs, c = std::cos (w), s = std::sin (w);
        const float nr = b0 + b1 * c, ni = -b1 * s, dr = 1 + a1 * c, di = -a1 * s;
        return std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    // shelves by the bilinear transform (prewarped at fc): gain g (linear) below fc (low) or above (high),
    // 1 on the other side, the transition at fc on a log scale (the geometric mean of the two corners)
    void lowShelf (float g, float fc, float fs)
    {
        const float K = std::tan (3.14159265f * std::min (fc, 0.45f * fs) / fs), a = std::sqrt (g), b = 1.0f / a;
        const float d0 = 1 + b * K;
        b0 = (1 + a * K) / d0; b1 = (a * K - 1) / d0; a1 = (b * K - 1) / d0;
    }
    void highShelf (float g, float fc, float fs)
    {
        const float K = std::tan (3.14159265f * std::min (fc, 0.45f * fs) / fs), a = std::sqrt (g), b = 1.0f / a;
        const float d0 = b + K;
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
} // namespace detail

class Reverb
{
public:
    static constexpr int kLines = 64, kTaps = 128, kGroups = 3;   // (the most; the design says how many run)

    void setDesign (const Design& d) { design = d; }
    const Design& getDesign() const { return design; }

    void prepare (double sampleRate)
    {
        fs = (float) sampleRate;
        const float longest = 1.5f * 1.05f * 0.001f * design.lineMaxMs * 1.2f;   // (x size, jitter)
        for (auto& l : line) l.allocate ((int) std::ceil (longest * fs) + 8);
        const float erEnd = 0.001f * (25.0f + (design.erEndMs - 25.0f) * 1.5f);
        for (auto& b : pre) b.allocate ((int) std::ceil ((0.061f + erEnd + 0.002f) * fs)); // pre-delay + reflections
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g)
                ap[c][g].d.allocate ((int) std::ceil (0.006f * fs));
        built = false;
        setParams (p);
        reset();
    }

    void reset()
    {
        for (auto& l : line) l.clear();
        for (auto& b : pre) b.clear();
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g) { ap[c][g].d.clear(); lp[c][g] = 0; }
        for (auto& f : att) for (auto& s : f) s.clear();
        for (auto& t : toneF) for (auto& s : t) s.clear();
        for (int k = 0; k < nLines; ++k) lenNow[k] = lenTarget[k];
        tick = 0;
        mixNow = mixTarget;
    }

    void setParams (const Params& np)
    {
        Params q = np;
        q.mix = std::clamp (q.mix, 0.0f, 1.0f);
        q.size = std::clamp (q.size, 0.0f, 1.0f);
        q.decay = std::clamp (q.decay, 0.2f, 4.0f);
        q.low = std::clamp (q.low, 0.5f, 1.5f);
        q.warmth = std::clamp (q.warmth, 0.0f, 1.0f);
        q.early = std::clamp (q.early, 0.0f, 1.0f);
        q.diffusion = std::clamp (q.diffusion, 0.0f, 1.0f);
        q.predelay = std::clamp (q.predelay, 0.0f, 60.0f);
        q.motion = std::clamp (q.motion, 0.0f, 1.0f);
        q.width = std::clamp (q.width, 0.0f, 1.0f);
        q.tone = std::clamp (q.tone, 0.0f, 1.0f);
        const bool room = ! built || q.seed != p.seed || differs (q.size, p.size) || differs (q.predelay, p.predelay);
        p = q;
        mixTarget = q.mix;
        if (room) buildRoom();
        built = true;
        setDecay();
        setColour();
    }

    const Params& params() const { return p; }

    // exactly different (a knob that moved at all), said without == on floats
    static bool differs (float a, float b) { return a < b || a > b; }
    static bool differs (const Params& a, const Params& b)
    {
        return differs (a.mix, b.mix) || differs (a.size, b.size) || differs (a.decay, b.decay) || differs (a.low, b.low)
            || differs (a.warmth, b.warmth) || differs (a.early, b.early) || differs (a.diffusion, b.diffusion)
            || differs (a.predelay, b.predelay) || differs (a.motion, b.motion) || differs (a.width, b.width)
            || differs (a.tone, b.tone) || a.seed != b.seed;
    }
    bool active() const { return mixTarget > 0.0005f || mixNow > 0.0005f; }

    // the four decay times the network aims at (s): lows, mids, highs (~3 kHz), air (~10 kHz)
    void decayTimes (float& tLow, float& tMid, float& tHigh, float& tAir) const
    {
        tMid = p.decay;
        tLow = p.decay * p.low;
        tHigh = std::max (0.08f, p.decay * (1.0f - 0.65f * p.warmth));
        tAir = std::max (0.06f, tHigh * (1.0f - 0.6f * p.warmth));
    }

    /** In place or not; inR/outR may be null (mono). Mix 0 passes the input untouched and computes nothing. */
    void process (const float* inL, const float* inR, float* outL, float* outR, int n)
    {
        using namespace detail;
        if (! active())
        {
            for (int i = 0; i < n; ++i) { outL[i] = inL[i]; if (outR) outR[i] = inR ? inR[i] : inL[i]; }
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const float xL = inL[i], xR = inR ? inR[i] : inL[i];
            mixNow += 0.0015f * (mixTarget - mixNow);
            pre[0].push (xL); pre[1].push (xR);

            // early: each output side's taps, in three groups, each darker and more smeared than the last
            float er[2] = { 0, 0 };
            for (int c = 0; c < 2; ++c)
            {
                float gsum[kGroups] = { 0, 0, 0 };
                for (int t = 0; t < nTaps; ++t)
                {
                    const Tap& tp = taps[c][t];
                    gsum[tp.group] += tp.gain * pre[tp.side].at (tp.delay);
                }
                for (int g = 0; g < kGroups; ++g)
                {
                    lp[c][g] += lpA[g] * (gsum[g] - lp[c][g]);
                    er[c] += ap[c][g].process (lp[c][g]);
                }
            }
            const float dL = pre[0].at (preSamples), dR = pre[1].at (preSamples);

            // late: read every line, take what one pass loses, turn and mix, feed back with the input
            float o[kLines], v[kLines];
            for (int k = 0; k < nLines; ++k)
            {
                lenNow[k] += 0.0002f * (lenTarget[k] - lenNow[k]);              // (SIZE: a slow glide)
                float r = line[k].atFrac (lenNow[k] - 1.0f);
                for (auto& s : att[k]) r = s.process (r);
                o[k] = r * gMid[k];
                v[k] = o[k];
            }
            if ((tick & 15) == 0) turn();
            ++tick;
            const int h = nLines / 2;
            for (int q = 0; q < h; ++q)                                          // MOTION: Givens rotations
            {
                const float a = v[q], b = v[q + h];
                v[q] = rc[q] * a - rs[q] * b;
                v[q + h] = rs[q] * a + rc[q] * b;
            }
            hadamard (v, nLines, lineScale);
            const float uL = design.erToLate * er[0] + design.directToLate * dL;
            const float uR = design.erToLate * er[1] + design.directToLate * dR;
            float lateL = 0, lateR = 0;
            for (int k = 0; k < nLines; ++k)
            {
                line[k].push (v[k] + bL[k] * uL + bR[k] * uR + kDenormal);
                lateL += cL[k] * o[k];
                lateR += cR[k] * o[k];
            }
            kDenormal = -kDenormal;

            float wL = erGain * er[0] + lateGain * lateL, wR = erGain * er[1] + lateGain * lateR;
            const float mid = 0.5f * (wL + wR), side = 0.5f * (wL - wR) * p.width;
            wL = mid + side; wR = mid - side;
            for (auto& s : toneF[0]) wL = s.process (wL);
            for (auto& s : toneF[1]) wR = s.process (wR);
            const float dry = std::sqrt (1.0f - mixNow), wet = std::sqrt (mixNow);
            outL[i] = dry * xL + wet * wL;
            if (outR) outR[i] = dry * xR + wet * wR;
        }
    }

    // (tests, tools) the network's size and its delay lengths, in samples
    int lineCount() const { return nLines; }
    int lineLength (int k) const { return (int) lenTarget[k]; }

    // (displays, tools; not real-time) what the room is, read back from what was built:
    // the decay time (T60, s) at a frequency, from each line's actual loss per pass, averaged over the lines
    float decayAt (float hz) const
    {
        double sum = 0;
        for (int k = 0; k < nLines; ++k)
        {
            float g = gMid[k];
            for (const auto& s : att[k]) g *= s.magnitude (hz, fs);
            const float db = 20.0f * std::log10 (std::max (g, 1e-9f));
            sum += db < 0 ? -60.0 * (double) lenTarget[k] / (double) fs / (double) db : 100.0;
        }
        return (float) (sum / std::max (1, nLines));
    }
    // the early reflections: how many a side, and each one's time (ms, after the input), gain and group (0..2)
    int earlyCount() const { return nTaps; }
    void earlyTap (int side, int t, float& ms, float& gain, int& group) const
    {
        const Tap& tp = taps[side & 1][std::clamp (t, 0, nTaps - 1)];
        ms = 1000.0f * (float) tp.delay / fs; gain = tp.gain; group = tp.group;
    }
    // when the tail's first echoes arrive (ms, after the input): the shortest line, after the pre-delay
    float tailStartMs() const
    {
        float shortest = 1e9f;
        for (int k = 0; k < nLines; ++k) shortest = std::min (shortest, lenTarget[k]);
        return 1000.0f * ((float) preSamples + shortest) / fs;
    }

private:
    struct Tap { int delay = 0; float gain = 0; uint8_t side = 0, group = 0; };

    void buildRoom()
    {
        detail::Rng rng (p.seed);
        nLines = std::clamp (design.lines, 2, kLines);
        while (nLines & (nLines - 1)) --nLines;                                  // (a power of two)
        lineScale = 1.0f / std::sqrt ((float) nLines);
        nTaps = std::clamp (design.erTaps, 8, kTaps);
        const float scale = 0.6f + 0.9f * p.size;
        preSamples = (int) std::lround (p.predelay * 0.001f * fs);

        // the late network: the lengths spread on a log scale over the design's range (x scale), each
        // jittered within its step, then the next prime number of samples, all different (no common factors:
        // no shared modes)
        const float lo = std::log (0.001f * design.lineMinMs * scale * fs), hi = std::log (0.001f * design.lineMaxMs * scale * fs);
        int prev = 0;
        for (int k = 0; k < nLines; ++k)
        {
            const float x = lo + (hi - lo) * ((float) k + 0.5f + 0.8f * (rng.uni() - 0.5f)) / (float) nLines;
            const int n = detail::nextPrime (std::max ((int) std::exp (x), prev + 1));
            lenTarget[k] = (float) n;
            prev = n;
        }
        if (! built)
            for (int k = 0; k < nLines; ++k) lenNow[k] = lenTarget[k];
        // the lines' order shuffled, so neighbours in the matrix are not neighbours in length
        for (int k = nLines - 1; k > 0; --k)
        {
            const int j = (int) (rng.next() % (uint32_t) (k + 1));
            std::swap (lenTarget[k], lenTarget[j]);
            std::swap (lenNow[k], lenNow[j]);
        }

        // in and out: random signs. R reads half the lines with their sign flipped, so the two outputs are
        // orthogonal. Which half matters: a long line loses more each pass than a short one, so it reaches the
        // output weaker, and if the flipped half were mostly long (or mostly short) lines, L and R would share
        // what the other half brings: correlated. (A fixed pattern, such as a Walsh function, is worse: it
        // lines up with the Hadamard matrix's own rows.) So the lines go in pairs of neighbouring lengths, and
        // in each pair one is flipped, at random which: the two halves balance.
        int byLength[kLines] {};
        for (int k = 0; k < nLines; ++k) byLength[k] = k;
        std::sort (byLength, byLength + nLines, [this] (int a, int b) { return lenTarget[a] < lenTarget[b]; });
        float flip[kLines] {};
        for (int k = 0; k + 1 < nLines; k += 2)
        {
            const float f = rng.sign();
            flip[byLength[k]] = f; flip[byLength[k + 1]] = -f;
        }
        for (int k = 0; k < nLines; ++k)
        {
            bL[k] = rng.sign() * lineScale;
            bR[k] = rng.sign() * lineScale;
            const float s = rng.sign();
            cL[k] = s * lineScale;
            cR[k] = s * lineScale * flip[k];
        }

        // early reflections: times drawn with a density growing as t^2 (as a room's image sources do), from
        // the first wall bounce t0 to t1; amplitude falls as 1/t with a random spread; random signs (velvet)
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
                Tap& tp = taps[c][t];
                tp.delay = preSamples + std::max (1, (int) std::lround (tt[t] * fs));
                tp.gain = rng.sign() * std::pow (t0 / tt[t], 0.9f) * (0.6f + 0.4f * rng.uni());
                tp.side = (uint8_t) (rng.uni() < 0.7f ? c : 1 - c);
                tp.group = (uint8_t) (4 * t < nTaps ? 0 : 8 * t < 5 * nTaps ? 1 : 2);   // (a quarter, 3/8, 3/8)
                e += tp.gain * tp.gain;
            }
            const float norm = 1.0f / std::sqrt (std::max (e, 1e-9f));
            for (int t = 0; t < nTaps; ++t) taps[c][t].gain *= norm;
        }
        // the rotations' rates and starting phases
        for (int q = 0; q < nLines / 2; ++q)
        {
            rate[q] = design.motionMinHz + (design.motionMaxHz - design.motionMinHz) * rng.uni();
            phase[q] = 6.2831853f * rng.uni();
        }
        static constexpr float kApMs[2][kGroups] = { { 1.1f, 2.3f, 3.7f }, { 1.3f, 2.7f, 4.1f } };
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g)
                ap[c][g].len = std::max (1, (int) std::lround (kApMs[c][g] * 0.001f * fs * (0.7f + 0.3f * scale)));
        turn();
    }

    // Jot and Chaigne's rule: each line's loss in proportion to its length, so every mode decays at the rate
    // its frequency should, whichever lines it lives in (no mode outlasting the rest: no ringing)
    void setDecay()
    {
        float tLow, tMid, tHigh, tAir;
        decayTimes (tLow, tMid, tHigh, tAir);
        for (int k = 0; k < nLines; ++k)
        {
            const float d = lenTarget[k] / fs;                                   // seconds a pass
            const float dbLow = -60.0f * d / tLow, dbMid = -60.0f * d / tMid;
            const float dbHigh = -60.0f * d / tHigh, dbAir = -60.0f * d / tAir;
            att[k][0].lowShelf (std::pow (10.0f, (dbLow - dbMid) / 20.0f), kLowHz, fs);
            att[k][1].highShelf (std::pow (10.0f, (dbHigh - dbMid) / 20.0f), kHighHz, fs);
            att[k][2].highShelf (std::pow (10.0f, (dbAir - dbHigh) / 20.0f), kAirHz, fs);
            // first-order shelves are gentle: the 2 kHz one still takes a little at 707 Hz (the mids' centre),
            // and DECAY came out ~8% short. The mid gain makes up for what the shelves take there, exactly
            float atMid = 1;
            for (const auto& s : att[k]) atMid *= s.magnitude (kMidHz, fs);
            gMid[k] = std::min (0.9999f, std::pow (10.0f, dbMid / 20.0f) / atMid);
        }
        // the tail's level: about the same energy for any decay (MIX sets how much)
        lateGain = design.lateLevel / std::sqrt (std::max (0.2f, p.decay));
    }

    void setColour()
    {
        const float w = p.warmth;
        const float hz[kGroups] = { 12000.0f * (1 - 0.5f * w), 6500.0f * (1 - 0.5f * w), 3500.0f * (1 - 0.5f * w) };
        for (int g = 0; g < kGroups; ++g)
            lpA[g] = 1.0f - std::exp (-6.2831853f * std::min (hz[g], 0.45f * fs) / fs);
        for (int c = 0; c < 2; ++c)
            for (int g = 0; g < kGroups; ++g) ap[c][g].g = 0.7f * p.diffusion;
        erGain = design.earlyLevel * p.early;
        const float t = (p.tone - 0.5f) * 2.0f;                                  // -1 .. 1: up to 6 dB of tilt
        for (int c = 0; c < 2; ++c)
        {
            toneF[c][0].lowShelf (std::pow (10.0f, -3.0f * t / 20.0f), 250.0f, fs);
            toneF[c][1].highShelf (std::pow (10.0f, 6.0f * t / 20.0f), 2500.0f, fs);
        }
    }

    void turn()   // MOTION: the angles, every 16 samples (each a rotation: the mixing stays lossless)
    {
        const float dt = 16.0f / fs, amount = design.motionDepth * p.motion;
        for (int q = 0; q < nLines / 2; ++q)
        {
            phase[q] += 6.2831853f * rate[q] * dt;
            if (phase[q] > 6.2831853f) phase[q] -= 6.2831853f;
            const float a = amount * std::sin (phase[q]);
            rc[q] = std::cos (a); rs[q] = std::sin (a);
        }
    }

    static constexpr float kLowHz = 180.0f, kHighHz = 3000.0f, kAirHz = 7000.0f, kMidHz = 707.0f;

    float fs = 48000;
    Design design;
    Params p;
    bool built = false;
    int nLines = 64, nTaps = 96;
    float lineScale = 0.125f;
    detail::Delay line[kLines];
    float lenTarget[kLines] {}, lenNow[kLines] {}, gMid[kLines] {}, bL[kLines] {}, bR[kLines] {}, cL[kLines] {}, cR[kLines] {};
    detail::FirstOrder att[kLines][3];
    detail::Delay pre[2];
    int preSamples = 0;
    Tap taps[2][kTaps];
    detail::Allpass ap[2][kGroups];
    float lp[2][kGroups] {}, lpA[kGroups] {};
    detail::FirstOrder toneF[2][2];
    float rate[kLines / 2] {}, phase[kLines / 2] {}, rc[kLines / 2] {}, rs[kLines / 2] {};
    float erGain = 0.35f, lateGain = 3.0f, mixNow = 0, mixTarget = 0.3f, kDenormal = 1e-20f;
    uint32_t tick = 0;
};

} // namespace cushion
