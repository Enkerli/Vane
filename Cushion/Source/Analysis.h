#pragma once
// Objective proxies for what the ear hears in a reverb's impulse response (tools and tests only; see
// docs/DESIGN.md, "What is measured, and what it stands for"):
//   - decay times per octave band (Schroeder's backward integration; T30 fitted from -5 to -35 dB, EDT
//     from 0 to -10 dB): how the colour of the tail changes as it dies ("warmth");
//   - the normalized echo density profile (Abel & Huang 2006): how soon the reflections stop being heard as
//     separate events (1 is as dense as Gaussian noise); Huang, Abel, Terasawa and Berger (2008) heard
//     breakpoints near 0.3 and 0.7;
//   - ringing: in the late tail, flattened by its own envelope, the spectral bins that stand more than
//     10 dB above their neighbourhood (a sixth of an octave each side). For noise, a bin's power over its
//     neighbourhood's mean is exponential: P(> 10 dB) = exp(-10), 0.45 in 10,000. A mode that rings out (a
//     "metallic" one) is such a bin, again and again;
//   - pitch spread: a steady sine through the reverb, the share of the output's energy farther than 2 Hz
//     from it (a modulated reverb smears a tuned note's pitch);
//   - loudness: integrated loudness (ITU-R BS.1770-4: K-weighted, 400 ms blocks, gated at -70 LUFS and 10 LU
//     under the mean), of the dry signal against what comes out, on three test signals (pink noise; a line of
//     short horn-like notes with gaps; the same line legato).
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

namespace cushion::analysis
{

inline void fft (std::vector<std::complex<double>>& a)   // in place, radix 2 (size a power of two)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * 3.14159265358979323846 / (double) len;
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0);
            for (size_t j = 0; j < len / 2; ++j)
            {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v; a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// an RBJ band-pass biquad (0 dB at its centre), run twice: an octave band
inline std::vector<double> octaveBand (const std::vector<float>& x, double fc, double fs)
{
    const double w0 = 2 * 3.14159265358979323846 * fc / fs, bw = 1.0;
    const double alpha = std::sin (w0) * std::sinh (std::log (2.0) / 2 * bw * w0 / std::sin (w0));
    const double a0 = 1 + alpha, b0 = alpha / a0, b2 = -alpha / a0, a1 = -2 * std::cos (w0) / a0, a2 = (1 - alpha) / a0;
    std::vector<double> y (x.begin(), x.end());
    for (int pass = 0; pass < 2; ++pass)
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (auto& v : y)
        {
            const double in = v, out = b0 * in + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = in; y2 = y1; y1 = out; v = out;
        }
    }
    return y;
}

struct Decay { double t30 = 0, edt = 0; };

// Schroeder's energy decay curve, and the decay times fitted on it (least squares)
inline Decay decayOf (const std::vector<double>& h, double fs)
{
    std::vector<double> edc (h.size());
    double acc = 0;
    for (size_t i = h.size(); i-- > 0;) { acc += h[i] * h[i]; edc[i] = acc; }
    if (acc <= 0) return {};
    std::vector<double> db (h.size());
    for (size_t i = 0; i < h.size(); ++i) db[i] = 10 * std::log10 (std::max (edc[i] / acc, 1e-30));
    auto fit = [&] (double hi, double lo) {
        double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < db.size(); ++i)
            if (db[i] <= hi && db[i] >= lo)
            {
                const double t = (double) i / fs;
                n += 1; sx += t; sy += db[i]; sxx += t * t; sxy += t * db[i];
            }
        if (n < 10) return 0.0;
        const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
        return slope < 0 ? -60.0 / slope : 0.0;
    };
    return { fit (-5, -35), fit (0, -10) };
}

// the normalized echo density profile, a value per millisecond (20 ms windows)
inline std::vector<double> echoDensity (const std::vector<float>& h, double fs)
{
    const int win = (int) (0.020 * fs), hop = (int) (0.001 * fs);
    const double expect = std::erfc (1.0 / std::sqrt (2.0));                   // 0.3173: Gaussian's share
    std::vector<double> ned;
    for (int s = 0; s + win <= (int) h.size(); s += hop)
    {
        double e = 0;
        for (int i = s; i < s + win; ++i) e += (double) h[(size_t) i] * h[(size_t) i];
        const double sd = std::sqrt (e / win);
        int out = 0;
        for (int i = s; i < s + win; ++i) out += std::fabs (h[(size_t) i]) > sd;
        ned.push_back (sd > 0 ? (double) out / win / expect : 0.0);
    }
    return ned;
}
// when the profile first reaches a level and stays near it (ms after the first arrival; -1: never)
inline double densityTime (const std::vector<double>& ned, double level)
{
    for (size_t i = 0; i < ned.size(); ++i)
    {
        bool stays = true;
        for (size_t j = i; j < std::min (ned.size(), i + 10); ++j) stays = stays && ned[j] >= level;
        if (stays) return (double) i;
    }
    return -1;
}

struct Ringing { double per10k = 0, worstDb = 0; };

// the late tail from t0 to t1 (s), its envelope taken out (10 ms RMS), Hann-windowed; each bin's power over
// its neighbourhood's (a sixth of an octave each side), 200 Hz to 8 kHz
inline Ringing ringing (const std::vector<float>& h, double fs, double t0, double t1)
{
    const size_t a = (size_t) (t0 * fs), b = std::min (h.size(), (size_t) (t1 * fs));
    if (b <= a + 1024) return {};
    const size_t n = b - a, half = (size_t) (0.005 * fs);
    std::vector<double> x (n);
    for (size_t i = 0; i < n; ++i)
    {
        double e = 0; int c = 0;
        for (size_t j = (a + i > half ? a + i - half : 0); j < std::min (h.size(), a + i + half); ++j, ++c)
            e += (double) h[j] * h[j];
        const double rms = std::sqrt (e / std::max (c, 1));
        const double hann = 0.5 - 0.5 * std::cos (2 * 3.14159265358979323846 * (double) i / (double) (n - 1));
        x[i] = rms > 0 ? hann * h[a + i] / rms : 0.0;
    }
    size_t N = 1;
    while (N < n) N <<= 1;
    std::vector<std::complex<double>> X (N);
    for (size_t i = 0; i < n; ++i) X[i] = x[i];
    fft (X);
    const size_t nb = N / 2;
    std::vector<double> pw (nb), cum (nb + 1, 0.0);
    for (size_t k = 0; k < nb; ++k) { pw[k] = std::norm (X[k]); cum[k + 1] = cum[k] + pw[k]; }
    const double binHz = fs / (double) N, r = std::pow (2.0, 1.0 / 6.0);
    size_t over = 0, total = 0;
    double worst = 0;
    for (size_t k = (size_t) (200 / binHz); k < std::min (nb, (size_t) (8000 / binHz)); ++k)
    {
        const size_t lo = (size_t) ((double) k / r), hi = std::min (nb - 1, (size_t) ((double) k * r) + 1);
        const double mean = (cum[hi + 1] - cum[lo]) / (double) (hi + 1 - lo);
        if (mean <= 0) continue;
        const double ratio = pw[k] / mean;
        ++total;
        over += ratio > 10.0;
        worst = std::max (worst, 10 * std::log10 (ratio));
    }
    return { total ? 10000.0 * (double) over / (double) total : 0.0, worst };
}

// a steady sine's energy farther than 2 Hz from it, as a share of all (from a long, windowed spectrum)
inline double pitchSpread (const std::vector<float>& y, double fs, double hz)
{
    const size_t n = y.size();
    size_t N = 1;
    while (N < n) N <<= 1;
    std::vector<std::complex<double>> X (N);
    for (size_t i = 0; i < n; ++i)
        X[i] = y[i] * (0.5 - 0.5 * std::cos (2 * 3.14159265358979323846 * (double) i / (double) (n - 1)));
    fft (X);
    double near = 0, far = 0;
    const double binHz = fs / (double) N;
    for (size_t k = 1; k < N / 2; ++k)
    {
        const double f = (double) k * binHz, e = std::norm (X[k]);
        if (std::fabs (f - hz) <= 2.0) near += e;
        else if (std::fabs (f - hz) <= 200.0) far += e;
    }
    return near + far > 0 ? far / (near + far) : 0.0;
}

inline double correlation (const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to)
{
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = from; i < std::min ({ to, a.size(), b.size() }); ++i)
    {
        ab += (double) a[i] * b[i]; aa += (double) a[i] * a[i]; bb += (double) b[i] * b[i];
    }
    return aa > 0 && bb > 0 ? ab / std::sqrt (aa * bb) : 0.0;
}

// clicks: what a parameter change adds above 4 kHz. The signal through an RBJ high-pass at 4 kHz (run twice:
// 24 dB an octave), its energy in 1 ms windows; the loudest window against the whole signal's mean energy per
// window, in dB. A low tone through a reverb has almost nothing up there, so a step (a click, a zipper) stands
// out by tens of dB. Compare a run whose knob moves against runs where it stays at either end.
inline double clickPeakDb (const std::vector<float>& x, double fs, size_t from = 0)
{
    const double w0 = 2 * 3.14159265358979323846 * 4000.0 / fs, alpha = std::sin (w0) / (2 * 0.7071);
    const double a0 = 1 + alpha, c = std::cos (w0);
    const double b0 = (1 + c) / 2 / a0, b1 = -(1 + c) / a0, b2 = b0, a1 = -2 * c / a0, a2 = (1 - alpha) / a0;
    std::vector<double> y (x.begin(), x.end());
    for (int pass = 0; pass < 2; ++pass)
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (auto& v : y)
        {
            const double o = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = v; y2 = y1; y1 = o; v = o;
        }
    }
    const size_t w = std::max ((size_t) 1, (size_t) (0.001 * fs));
    double peak = 0, total = 0;
    size_t windows = 0;
    for (size_t s = from; s + w <= y.size(); s += w, ++windows)
    {
        double e = 0, t = 0;
        for (size_t i = s; i < s + w; ++i) { e += y[i] * y[i]; t += (double) x[i] * x[i]; }
        peak = std::max (peak, e);
        total += t;
    }
    const double mean = windows ? total / (double) windows : 0.0;
    return 10 * std::log10 (std::max (peak, 1e-30) / std::max (mean, 1e-30));
}

// Integrated loudness (LUFS) of a stereo signal, BS.1770-4: the K-weighting (a high shelf, +4 dB above ~1.7 kHz,
// and a high-pass at ~38 Hz, from the standard's analog prototypes at any rate), mean square per 400 ms block
// (75% overlap), the blocks gated absolutely (-70 LUFS) and relatively (10 LU under the gated mean)
inline double lufs (const std::vector<float>& L, const std::vector<float>& R, double fs)
{
    struct Bq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
                double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    const double pi = 3.14159265358979323846;
    Bq shelf, hp;
    {
        const double K = std::tan (pi * 1681.9744509555319 / fs), Q = 0.7071752369554193;
        const double Vh = std::pow (10.0, 3.99984385397 / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1 + K / Q + K * K;
        shelf = { (Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0,
                  2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
    }
    {
        const double K = std::tan (pi * 38.13547087613982 / fs), Q = 0.5003270373253953;
        const double a0 = 1 + K / Q + K * K;
        hp = { 1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0 };
    }
    Bq ch[2][2] = { { shelf, hp }, { shelf, hp } };
    std::vector<double> e (L.size());
    for (size_t i = 0; i < L.size(); ++i)
    {
        const double l = ch[0][1].run (ch[0][0].run (L[i])), r = ch[1][1].run (ch[1][0].run (R[i]));
        e[i] = l * l + r * r;
    }
    const size_t blk = (size_t) (0.4 * fs), hop = blk / 4;
    std::vector<double> blocks;
    for (size_t s = 0; s + blk <= e.size(); s += hop)
    {
        double a = 0;
        for (size_t j = s; j < s + blk; ++j) a += e[j];
        blocks.push_back (a / (double) blk);
    }
    auto lu = [] (double z) { return -0.691 + 10 * std::log10 (z + 1e-30); };
    auto gatedMean = [&] (double gate) {
        double sum = 0; int n = 0;
        for (double z : blocks) if (lu (z) > gate) { sum += z; ++n; }
        return n ? sum / n : 1e-30;
    };
    const double relative = lu (gatedMean (-70.0)) - 10.0;
    return lu (gatedMean (relative));
}

// The loudness tests' signals, mono, about -15 to -18 LUFS: 0 pink noise; 1 a line of eight horn-like notes
// (a sawtooth's first eleven harmonics, 220 to 330 Hz), 250 ms each with 150 ms gaps; 2 the same line legato
inline std::vector<float> loudnessSignal (int kind, double fs, double seconds)
{
    std::vector<float> x ((size_t) (seconds * fs));
    if (kind == 0)
    {
        std::mt19937 g (3);
        std::normal_distribution<float> nd;
        float b0 = 0, b1 = 0, b2 = 0;   // (Paul Kellett's economy pink filter)
        for (auto& v : x)
        {
            const float w = nd (g);
            b0 = 0.99765f * b0 + w * 0.0990460f; b1 = 0.96300f * b1 + w * 0.2965164f; b2 = 0.57000f * b2 + w * 1.0526913f;
            v = 0.05f * (b0 + b1 + b2 + w * 0.1848f);
        }
        return x;
    }
    const double notes[] = { 220, 247, 262, 294, 330, 294, 262, 247 }, on = kind == 1 ? 0.25 : 0.4;
    double ph = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / fs;
        const int k = (int) (t / 0.4);
        const double tt = t - k * 0.4;
        const double env = tt < on ? std::min (1.0, tt / 0.02) * std::min (1.0, (on - tt) / 0.03) : 0.0;
        ph += notes[k % 8] / fs;
        double s = 0;
        for (int h = 1; h < 12; ++h) s += std::sin (2 * 3.14159265358979323846 * h * ph) / h;
        x[i] = (float) (0.15 * env * s);
    }
    return x;
}

} // namespace cushion::analysis
