#pragma once
// Which sound a Cushion heard: whether its dry input over a stretch is the same playing as another sound (a take's
// main audio lane, or a member's stem), so a Cushion adds its lanes only to a take it actually heard
// (LIBRARY_SPEC §8.5, "follows").
//
// The measure compares loudness envelopes, not waveforms: each side is cut into 5 ms frames (their level), the
// frames' means are taken out, and the normalised cross-correlation is taken at every lag within `maxLagSeconds`
// either way. The best is the answer, from -1 to 1. The same playing gives close to 1 even through a little delay,
// a filter or a different level; an unrelated part with other notes gives much less. Two parts that play the same
// rhythm can still look alike; that is the closest this can say without the notes. A stretch with no movement in
// level on either side (silence, a held drone) says nothing: 0.
//
// Plain C++ (no JUCE), so the core tests cover it. Not for the audio thread (a few milliseconds for a minute).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace cushion::follows
{
constexpr double kFrameSeconds = 0.005;
constexpr double kThreshold = 0.6;      // at or above: the same playing
constexpr double kMaxLagSeconds = 0.1;  // a few blocks, plugin delay compensation, the shared clock's slack

/** The level of each frame of an interleaved stereo 16-bit sound. */
inline std::vector<float> envelope (const int16_t* stereo, size_t frames, double rate)
{
    const size_t hop = std::max<size_t> (1, (size_t) std::lround (kFrameSeconds * rate));
    std::vector<float> env;
    env.reserve (frames / hop + 1);
    for (size_t f = 0; f + hop <= frames; f += hop)
    {
        double sum = 0;
        for (size_t i = f; i < f + hop; ++i)
        {
            const double m = 0.5 * ((double) stereo[i * 2] + (double) stereo[i * 2 + 1]) / 32768.0;
            sum += m * m;
        }
        env.push_back ((float) std::sqrt (sum / (double) hop));
    }
    return env;
}

/** The best normalised correlation of two envelopes over lags of at most `maxLag` frames either way. */
inline double correlate (const std::vector<float>& a, const std::vector<float>& b, int maxLag)
{
    const size_t n = std::min (a.size(), b.size());
    if (n < 8) return 0;
    auto meanOf = [n] (const std::vector<float>& v) { double s = 0; for (size_t i = 0; i < n; ++i) s += v[i]; return s / (double) n; };
    const double ma = meanOf (a), mb = meanOf (b);
    double best = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag)
    {
        double ab = 0, aa = 0, bb = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const long j = (long) i + lag;
            if (j < 0 || j >= (long) n) continue;
            const double x = a[i] - ma, y = b[(size_t) j] - mb;
            ab += x * y; aa += x * x; bb += y * y;
        }
        if (aa < 1e-12 || bb < 1e-12) continue;
        best = std::max (best, ab / std::sqrt (aa * bb));
    }
    return best;
}

/** How alike two interleaved stereo sounds at the same rate are, from 0 to 1 (see above). */
inline double similarity (const int16_t* a, size_t framesA, const int16_t* b, size_t framesB, double rate,
                          double maxLagSeconds = kMaxLagSeconds)
{
    const auto ea = envelope (a, framesA, rate), eb = envelope (b, framesB, rate);
    return correlate (ea, eb, (int) std::lround (maxLagSeconds / kFrameSeconds));
}

inline double similarity (const std::vector<int16_t>& a, const std::vector<int16_t>& b, double rate,
                          double maxLagSeconds = kMaxLagSeconds)
{
    return similarity (a.data(), a.size() / 2, b.data(), b.size() / 2, rate, maxLagSeconds);
}
} // namespace cushion::follows
