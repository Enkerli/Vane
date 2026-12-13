#pragma once
// Clock marks: where a piece's sample count stood on the computer's shared clock, so two pieces that keep
// rolling memories (Vane, Cushion) can cut the same stretch of time out of each.
//
// The shared clock is std::chrono::steady_clock: on macOS and Linux it counts from the same start for every
// process (CLOCK_UPTIME_RAW, CLOCK_MONOTONIC), so a time written by Vane in one plugin process means the same
// moment to Cushion in another (Bitwig runs plugins in separate processes). It is not wall time, and it means
// nothing on another computer.
//
// The audio thread marks each block's first sample with the clock at the block's start. A mark is stored every
// quarter second, and whenever the clock and the samples part (the host stopped processing, or a bounce ran
// faster than real time), so a time inside a gap still finds the right sample. 2048 marks cover at least eight
// minutes. Plain C++ (no JUCE), so Cushion's core tests can use it.
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdint>

namespace enkerli
{
inline int64_t steadyNanos()
{
    return (int64_t) std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}

class ClockMarks
{
public:
    static constexpr int kMarks = 2048;

    void reset (double sampleRate)
    {
        sr = sampleRate > 0 ? sampleRate : 48000.0;
        count.store (0);
        lastPos = -1; lastNs = 0; lastStored = -1;
    }

    // Audio thread: the block starting at sample `pos` started at `ns` on the shared clock.
    void mark (int64_t pos, int64_t ns)
    {
        bool store = lastStored < 0 || pos - lastStored >= (int64_t) (0.25 * sr);
        if (! store && lastPos >= 0)
        {
            const double expected = (double) lastNs + (double) (pos - lastPos) / sr * 1.0e9;
            if (std::abs ((double) ns - expected) > 20.0e6) store = true;   // more than 20 ms off: a gap
        }
        lastPos = pos; lastNs = ns;
        if (! store) return;
        const int64_t n = count.load (std::memory_order_relaxed);
        auto& m = marks[(size_t) (n % kMarks)];
        m.pos.store (pos, std::memory_order_relaxed);
        m.ns.store (ns, std::memory_order_relaxed);
        count.store (n + 1, std::memory_order_release);
        lastStored = pos;
    }

    // Any thread: the sample heard at `ns`, from the marks. False before the first mark still kept. A time in
    // a gap (no processing) gives the first sample after it.
    bool position (int64_t ns, int64_t& pos) const
    {
        const int64_t n = count.load (std::memory_order_acquire);
        const int64_t lo = n > kMarks ? n - kMarks + 8 : 0;   // (the oldest few may be being overwritten)
        for (int64_t i = n - 1; i >= lo; --i)
        {
            const auto& m = marks[(size_t) (i % kMarks)];
            const int64_t mns = m.ns.load (std::memory_order_relaxed);
            if (mns > ns) continue;
            pos = m.pos.load (std::memory_order_relaxed) + (int64_t) ((double) (ns - mns) * sr / 1.0e9);
            if (i + 1 < n)
            {
                const int64_t next = marks[(size_t) ((i + 1) % kMarks)].pos.load (std::memory_order_relaxed);
                if (pos > next) pos = next;
            }
            return true;
        }
        return false;
    }

    // Any thread: the shared clock's time at sample `pos`. False before the first mark still kept.
    bool time (int64_t pos, int64_t& ns) const
    {
        const int64_t n = count.load (std::memory_order_acquire);
        const int64_t lo = n > kMarks ? n - kMarks + 8 : 0;
        for (int64_t i = n - 1; i >= lo; --i)
        {
            const auto& m = marks[(size_t) (i % kMarks)];
            const int64_t mpos = m.pos.load (std::memory_order_relaxed);
            if (mpos > pos) continue;
            ns = m.ns.load (std::memory_order_relaxed) + (int64_t) ((double) (pos - mpos) / sr * 1.0e9);
            return true;
        }
        return false;
    }

    double rate() const { return sr; }

private:
    struct Mark { std::atomic<int64_t> pos { 0 }, ns { 0 }; };
    Mark marks[kMarks];
    std::atomic<int64_t> count { 0 };
    double sr = 48000.0;
    int64_t lastPos = -1, lastNs = 0, lastStored = -1;   // audio thread only
};
} // namespace enkerli
