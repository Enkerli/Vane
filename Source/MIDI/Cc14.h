#pragma once
// 14-bit control change pairing (MIDI 1.0): controls 0–31 carry their most
// significant 7 bits; the same control's least significant 7 bits arrive on
// CC n + 32. A breath controller (or the suite's Breath Router) sending CC2 +
// CC34 therefore means one breath value with 16384 steps, not two controls.
//
// Before this, Vane stored every CC on its own number at v / 127, so a 14-bit
// breath reached it as a 7-bit CC2 plus a separate CC34 that cycles 0..127 many
// times per crescendo — and a breath route learned on CC34 sounded like noise.
//
// Behaviour:
//  · Every CC is still stored on its own number (nothing that worked breaks).
//  · An LSB (CC 32–63) following its MSB on the same channel also updates the
//    MSB's control with the combined value (msb * 128 + lsb) / 16383.
//  · Once a control has been seen in 14-bit, its MSB alone is scaled the same
//    way (msb * 128 / 16383), so the value does not jump between the MSB and
//    the LSB arriving a moment later. A 7-bit-only controller never sends an
//    LSB, so it keeps v / 127 (and 127 still means 1.0).
//
// No JUCE, no allocation: safe on the audio thread. One instance per processor.
#include <array>
#include <cstddef>
#include <cstdint>

struct Cc14Pairer
{
    struct Out { int cc; float value; };

    /** ch 1..16 (anything else is treated as channel 1), cc 0..127, v 0..127.
        Writes up to two (cc, value) pairs to `out` and returns how many. */
    int process (int ch, int cc, int v, Out out[2]) noexcept
    {
        const int c = (ch >= 1 && ch <= 16) ? ch - 1 : 0;
        v = v < 0 ? 0 : (v > 127 ? 127 : v);
        int n = 0;
        if (cc >= 0 && cc < 32)
        {
            msb[(std::size_t) c][(std::size_t) cc] = (int8_t) v;
            const bool wide = seen14[(std::size_t) c][(std::size_t) cc];
            out[n++] = { cc, wide ? (float) (v * 128) / 16383.0f : (float) v / 127.0f };
            return n;
        }
        out[n++] = { cc, (float) v / 127.0f };   // the raw control, as before
        if (cc >= 32 && cc < 64)
        {
            const int m = msb[(std::size_t) c][(std::size_t) (cc - 32)];
            if (m >= 0)
            {
                seen14[(std::size_t) c][(std::size_t) (cc - 32)] = true;
                out[n++] = { cc - 32, (float) (m * 128 + v) / 16383.0f };
            }
        }
        return n;
    }

    /** Is `cc` the LSB half of a control that has been seen in 14-bit? (For
        MIDI-learn: an LSB should never be learned as a control of its own.) */
    bool isPairedLsb (int ch, int cc) const noexcept
    {
        const int c = (ch >= 1 && ch <= 16) ? ch - 1 : 0;
        return cc >= 32 && cc < 64 && seen14[(std::size_t) c][(std::size_t) (cc - 32)];
    }

private:
    std::array<std::array<int8_t, 32>, 16> msb = makeMsb();
    std::array<std::array<bool, 32>, 16> seen14 {};

    static std::array<std::array<int8_t, 32>, 16> makeMsb() noexcept
    {
        std::array<std::array<int8_t, 32>, 16> a {};
        for (auto& row : a) row.fill ((int8_t) -1);
        return a;
    }
};
