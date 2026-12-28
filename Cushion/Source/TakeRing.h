#pragma once
// Cushion's memory for takes: the last two minutes of what came in (dry) and what went out (wet), with clock
// marks (../../Source/Takes/ClockMarks.h), so another piece's Keep can ask for "this stretch of time" and
// Cushion can cut the same stretch out of its own memory. Cushion is usually the last effect on a chain, so its
// wet side is the sound as heard; its dry side is the sound as played into it, which lines up with the piece
// that played it.
//
// Memory: two 16-bit stereo rings, about 46 MB at 48 kHz for two minutes. Threads: the audio thread writes
// (addDry before processing, addWet after); cut() runs on any other thread and copies what it asks for while the
// audio thread keeps writing ahead of it (a second of margin at the oldest end). Plain C++, no JUCE.
#include "../../Source/Takes/ClockMarks.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace cushion
{
class TakeRing
{
public:
    static constexpr double kSeconds = 120.0;

    void prepare (double sampleRate, double seconds = kSeconds)
    {
        sr = sampleRate > 0 ? sampleRate : 48000.0;
        cap = (int64_t) (seconds * sr);
        dry.assign ((size_t) cap * 2, 0);
        wet.assign ((size_t) cap * 2, 0);
        total.store (0);
        lastActive.store (-(int64_t) (10 * sr)); phraseStart.store (0);
        clock.reset (sr);
    }
    void release() { cap = 0; dry.clear(); dry.shrink_to_fit(); wet.clear(); wet.shrink_to_fit(); total.store (0); }

    bool ready() const { return cap > 0; }
    double rate() const { return sr; }
    int64_t written() const { return total.load (std::memory_order_acquire); }

    // Audio thread, before processing: the block's input (R may be null: mono), and when the block started.
    void addDry (const float* L, const float* R, int n, int64_t nowNs)
    {
        if (cap <= 0) return;
        const int64_t t0 = total.load (std::memory_order_relaxed);
        clock.mark (t0, nowNs);
        put (dry, t0, L, R, n);
    }
    // Audio thread, after processing: the block's output; the memory moves on by n.
    void addWet (const float* L, const float* R, int n)
    {
        if (cap <= 0) return;
        const int64_t t0 = total.load (std::memory_order_relaxed);
        put (wet, t0, L, R, n);
        total.store (t0 + n, std::memory_order_release);
    }

    // The sample heard at a time on the shared clock; false when the memory doesn't reach back that far.
    bool positionAt (int64_t ns, int64_t& pos) const { return clock.position (ns, pos); }
    // The shared clock's time at a sample; false when the memory doesn't reach back that far.
    bool timeAt (int64_t pos, int64_t& ns) const { return clock.time (pos, ns); }

    // Audio thread: something was played in samples [from, to) (sound on the input, or a note started). Keep at
    // Cushion keeps the last phrase: from the first sound after two seconds of quiet to the last sound.
    void active (int64_t from, int64_t to)
    {
        if (from - lastActive.load (std::memory_order_relaxed) > (int64_t) (2.0 * sr)) phraseStart.store (from, std::memory_order_relaxed);
        lastActive.store (to, std::memory_order_release);
    }
    // Any thread: the last phrase, [start, end) in samples; false when nothing has been played yet. A phrase longer
    // than the memory starts where the memory does.
    bool lastPhrase (int64_t& start, int64_t& end) const
    {
        end = lastActive.load (std::memory_order_acquire);
        start = phraseStart.load (std::memory_order_relaxed);
        if (end <= 0 || cap <= 0) return false;
        start = std::max (start, written() - cap + (int64_t) sr);
        if (start > end) start = std::max ((int64_t) 0, end - (int64_t) sr);
        return end > start;
    }

    struct Cut
    {
        int64_t start = 0;          // the first sample, in the memory's count
        int frames = 0;
        double lateSeconds = 0;     // asked from earlier than the memory reaches: the cut starts this much late
        std::vector<int16_t> dry, wet;   // interleaved stereo
    };
    // Any thread but the audio thread: samples [start, end) as far as memory holds them. False when none are.
    bool cut (int64_t start, int64_t end, Cut& out) const
    {
        if (cap <= 0) return false;
        const int64_t now = written();
        const int64_t oldest = std::max ((int64_t) 0, now - cap + (int64_t) sr);   // a second of margin
        end = std::min (end, now);
        const int64_t from = std::max (start, oldest);
        if (end <= from) return false;
        out.start = from;
        out.frames = (int) (end - from);
        out.lateSeconds = (double) (from - start) / sr;
        out.dry.resize ((size_t) out.frames * 2);
        out.wet.resize ((size_t) out.frames * 2);
        for (int64_t f = from; f < end; ++f)
        {
            const size_t k = (size_t) (f % cap) * 2, d = (size_t) (f - from) * 2;
            out.dry[d] = dry[k]; out.dry[d + 1] = dry[k + 1];
            out.wet[d] = wet[k]; out.wet[d + 1] = wet[k + 1];
        }
        return true;
    }

private:
    void put (std::vector<int16_t>& ring, int64_t t0, const float* L, const float* R, int n)
    {
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R != nullptr ? R[i] : l;
            const size_t k = (size_t) ((t0 + i) % cap) * 2;
            ring[k]     = (int16_t) std::lround (std::clamp (l, -1.0f, 1.0f) * 32767.0f);
            ring[k + 1] = (int16_t) std::lround (std::clamp (r, -1.0f, 1.0f) * 32767.0f);
        }
    }

    double sr = 48000.0;
    int64_t cap = 0;
    std::vector<int16_t> dry, wet;
    std::atomic<int64_t> total { 0 }, lastActive { 0 }, phraseStart { 0 };
    enkerli::ClockMarks clock;
};
} // namespace cushion
