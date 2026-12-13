// =============================================================================
//  Open Grid - shared oscillator tools (v27)
//    MinBlep     : minimum-phase band-limited step (Brandt). Causal - no look-ahead, no latency. An oscillator
//                  that jumps (hard-sync reset, wrap) at an exact sub-sample time adds the jump here and the
//                  aliasing of the step disappears.
//    DrawnWave   : a drawn cycle turned into band-limited mip-mapped tables (FFT, one table per octave of
//                  partials), published lock-free from the message thread and read alias-free at any pitch.
//    Pwl1        : periodic piecewise-linear function with its first and second antiderivatives (both periodic),
//                  used by ADAA oscillators (anti-derivative anti-aliasing: alias-free without oversampling).
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGBandLimited.h"
#include <vector>
#include <complex>
#include <memory>
#include <algorithm>
#include <cmath>

namespace sg
{

//------------------------------------------------------------------------------
// High-order decimation chain for heavily oversampled generators: 1 / 2 / 4 / 8 / 16 / 32 samples -> 1.
// Every stage is a Kaiser half-band (~-120 dB); the early (high-rate) stages can be short because their
// transition band is wide. y is used as scratch.
struct OsDecimHQ
{
    HalfbandStage<40> s1; HalfbandStage<10> s2; HalfbandStage<7> s3; HalfbandStage<6> s4, s5;
    void reset() noexcept { s1.reset(); s2.reset(); s3.reset(); s4.reset(); s5.reset(); }
    float run (float* y, int m) noexcept
    {
        int n = m;
        if (n >= 32) { for (int k = 0; k < 16; ++k) y[k] = s5.down (y[2 * k], y[2 * k + 1]); n = 16; }
        if (n >= 16) { for (int k = 0; k < 8; ++k)  y[k] = s4.down (y[2 * k], y[2 * k + 1]); n = 8; }
        if (n >= 8)  { for (int k = 0; k < 4; ++k)  y[k] = s3.down (y[2 * k], y[2 * k + 1]); n = 4; }
        if (n >= 4)  { for (int k = 0; k < 2; ++k)  y[k] = s2.down (y[2 * k], y[2 * k + 1]); n = 2; }
        if (n >= 2)  return s1.down (y[0], y[1]);
        return y[0];
    }
};

// sin (2 pi x) in double, quarter-wave odd polynomial to t^15: error < 1e-12 (far below any float floor)
inline double sin2piHQ (double x) noexcept
{
    x -= std::floor (x + 0.5);                                          // -0.5 .. 0.5
    if (x > 0.25) x = 0.5 - x; else if (x < -0.25) x = -0.5 - x;
    const double t = x * 6.283185307179586, t2 = t * t;
    return t * (1.0 + t2 * (-1.0 / 6.0 + t2 * (1.0 / 120.0 + t2 * (-1.0 / 5040.0 + t2 * (1.0 / 362880.0
             + t2 * (-1.0 / 39916800.0 + t2 * (1.0 / 6227020800.0 + t2 * (-1.0 / 1307674368000.0))))))));
}

//==============================================================================
class MinBlep
{
public:
    static constexpr int kZero = 16;                  // zero crossings of the windowed sinc (kernel spans 2 x 16 samples)
    static constexpr int kOver = 64;                  // table oversampling
    static constexpr int kLen = 2 * kZero;            // residual length in samples
    // minBLEP(t) - 1 for t >= 0 (t in samples): the correction a unit step needs after its jump
    static float residual (double t) noexcept
    {
        const auto& tb = table();
        const double x = t * kOver;
        if (x >= (double) (kLen * kOver - 1)) return 0.0f;
        const int i = (int) x; const float f = (float) (x - (double) i);
        return tb[(size_t) i] + (tb[(size_t) i + 1] - tb[(size_t) i]) * f;
    }
    // call once from a non-audio thread (constructors) so the table is never built on the audio thread
    static void warm() { (void) table(); }
private:
    static const std::vector<float>& table()
    {
        static const std::vector<float> t = []
        {
            constexpr int N = kLen * kOver;                    // 2048 taps of the oversampled kernel
            constexpr int M = 8192;                           // cepstrum FFT size (zero padded)
            std::vector<double> h ((size_t) N);
            for (int i = 0; i < N; ++i)
            {
                const double x = ((double) i - N * 0.5) / kOver;          // -16 .. 16 samples
                const double s = std::abs (x) < 1.0e-9 ? 1.0 : std::sin (kPiD * x) / (kPiD * x);
                const double w = 0.42 - 0.5 * std::cos (2.0 * kPiD * i / (N - 1)) + 0.08 * std::cos (4.0 * kPiD * i / (N - 1));   // Blackman
                h[(size_t) i] = s * w;
            }
            // minimum phase via the real cepstrum
            std::vector<std::complex<float>> b ((size_t) M, { 0.0f, 0.0f });
            for (int i = 0; i < N; ++i) b[(size_t) i] = { (float) h[(size_t) i], 0.0f };
            const auto& fft = FFT::get (M);
            fft.perform (b.data(), false);
            for (auto& v : b) v = { std::log (std::max (1.0e-12f, std::abs (v))), 0.0f };
            fft.perform (b.data(), true);
            for (auto& v : b) v /= (float) M;
            for (int i = 1; i < M / 2; ++i) b[(size_t) i] *= 2.0f;
            for (int i = M / 2 + 1; i < M; ++i) b[(size_t) i] = { 0.0f, 0.0f };
            fft.perform (b.data(), false);
            for (auto& v : b) v = std::exp (v);
            fft.perform (b.data(), true);
            // integrate the minimum-phase impulse -> step, normalise to end at 1, store step - 1
            std::vector<float> out ((size_t) N + 1, 0.0f);
            double acc = 0.0, total = 0.0;
            for (int i = 0; i < N; ++i) total += b[(size_t) i].real() / (double) M;
            for (int i = 0; i < N; ++i) { acc += b[(size_t) i].real() / (double) M; out[(size_t) i] = (float) (acc / total - 1.0); }
            out[(size_t) N] = 0.0f;
            return out;
        }();
        return t;
    }
};

// residual accumulator: add steps at sub-sample times, read one corrected sample per tick
struct BlepBuffer
{
    float buf[MinBlep::kLen + 1] {};
    int pos = 0;
    void reset() noexcept { std::fill (std::begin (buf), std::end (buf), 0.0f); pos = 0; }
    // a jump of 'amount' that happened 'ago' samples before the sample about to be produced (0 <= ago < 1)
    void addStep (float amount, double ago) noexcept
    {
        if (amount == 0.0f || ! std::isfinite (amount)) return;
        for (int m = 0; m < MinBlep::kLen; ++m) buf[(pos + m) % (MinBlep::kLen + 1)] += amount * MinBlep::residual ((double) m + ago);
    }
    float process (float naive) noexcept
    {
        float& b = buf[pos];
        const float y = naive + b;
        b = 0.0f;
        pos = (pos + 1) % (MinBlep::kLen + 1);
        return y;
    }
};

//==============================================================================
class DrawnWave
{
public:
    struct Level { int partials = 1; std::vector<float> data; };
    struct Bank { std::vector<Level> levels; std::vector<float> shape; };   // shape: the cycle as drawn (resampled, 512 points)
    // message thread: analyse the cycle and publish the tables
    void setCycle (const std::vector<float>& cycle)
    {
        if (cycle.size() < 8) return;
        constexpr int N = 4096;
        std::vector<std::complex<float>> spectrum ((size_t) N);
        auto at = [&cycle] (double x)
        {
            const int ix = (int) x; const float t = (float) (x - ix);
            return cycle[(size_t) ix % cycle.size()] * (1.0f - t) + cycle[(size_t) (ix + 1) % cycle.size()] * t;
        };
        double mean = 0.0;
        for (int i = 0; i < N; ++i) mean += at ((double) i * (double) cycle.size() / (double) N);
        mean /= N;
        float peak = 1.0e-6f;
        for (int i = 0; i < N; ++i)
        {
            const float y = at ((double) i * (double) cycle.size() / (double) N) - (float) mean;
            peak = std::max (peak, std::abs (y));
            spectrum[(size_t) i] = { y, 0.0f };
        }
        FFT::get (N).perform (spectrum.data(), false);
        std::vector<float> amps (N / 2, 0.0f), phases (N / 2, 0.0f);
        for (int k = 1; k < N / 2; ++k)
        {
            amps[(size_t) k] = 2.0f * std::abs (spectrum[(size_t) k]) / (float) N / peak;     // peak-normalised
            phases[(size_t) k] = std::arg (spectrum[(size_t) k]) + kPi * 0.5f;
        }
        auto bank = std::make_unique<Bank>();
        std::vector<float> table ((size_t) N);
        for (int partials : hq::mipPartialCounts (1024, 12))         // v65: semitone levels (was one per octave)
        {
            const int n = std::min (N, std::max (256, hq::tableSizeFor (partials)));
            std::vector<std::complex<float>> scr ((size_t) n);
            table.assign ((size_t) n, 0.0f);
            FFT::get (n).synthHarmonics (amps.data(), phases.data(), partials, table.data(), scr.data());
            Level level; level.partials = partials; level.data = table;
            bank->levels.push_back (std::move (level));
        }
        bank->shape.resize (512);
        for (int i = 0; i < 512; ++i) bank->shape[(size_t) i] = (at ((double) i * (double) cycle.size() / 512.0) - (float) mean) / peak;
        uiCycle = cycle;
        obj.publish (std::move (bank));
    }
    void begin() noexcept { cur = obj.acquire(); }                 // audio thread, once per block
    void collect() { obj.collect(); }                               // message thread
    bool ready() const noexcept { return cur != nullptr && ! cur->levels.empty(); }
    // band-limited read for a fundamental of 'hz' at 'rate' (phase in cycles, any range)
    float read (double phase, double hz, double rate) const noexcept
    {
        if (! ready()) return 0.0f;
        const double allowed = 0.5 * rate / std::max (std::abs (hz), 1.0);
        const auto& lv = cur->levels;
        size_t l = 0;
        while (l + 1 < lv.size() && (double) lv[l].partials > allowed) ++l;
        return hq::readPeriodic (lv[l].data.data(), (int) lv[l].data.size(), phase);
    }
    // the drawn shape itself (for excitations / strike shapes), x in 0..1, linear interpolation
    float shape (double x) const noexcept
    {
        if (! ready() || cur->shape.empty()) return 0.0f;
        const auto& s = cur->shape;
        x -= std::floor (x);
        const double p = x * (double) s.size();
        const int i = (int) p; const float f = (float) (p - (double) i);
        return s[(size_t) i % s.size()] + (s[(size_t) (i + 1) % s.size()] - s[(size_t) i % s.size()]) * f;
    }
    const std::vector<float>& cycle() const noexcept { return uiCycle; }
    void save (ExtraData& d, const char* key) const { if (! uiCycle.empty()) d.arrays[key] = uiCycle; }
    void load (const ExtraData& d, const char* key)
    {
        if (auto it = d.arrays.find (key); it != d.arrays.end() && it->second.size() >= 8) setCycle (it->second);
    }
private:
    RTObject<Bank> obj;
    Bank* cur = nullptr;
    std::vector<float> uiCycle;
};

//==============================================================================
// Mix-in for oscillators: free drawing on the oscillator editor's display. The module gets a "Wave Source"
// choice (Built-in / Drawn); drawing switches it to Drawn. Call bindDrawn() in the constructor, drawn.begin()
// in beginBlock(), drawn.collect() in collectGarbage(), drawn.save / load in saveExtra / loadExtra.
struct DrawnSource : DrawnWaveTarget
{
    DrawnWave drawn;
    Node* drawnOwner = nullptr;
    int drawnParam = -1;
    void bindDrawn (Node& n)
    {
        drawnOwner = &n;
        for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == "Wave Source") drawnParam = i;
        MinBlep::warm();
    }
    void setDrawnCycle (const std::vector<float>& cycle) override
    {
        drawn.setCycle (cycle);
        if (drawnOwner != nullptr && drawnParam >= 0) drawnOwner->setParam (drawnParam, 1.0f);
    }
    bool useDrawn() const noexcept { return drawnOwner != nullptr && drawnParam >= 0 && drawnOwner->pi (drawnParam) != 0 && drawn.ready(); }
};

//==============================================================================
// Periodic piecewise-linear function on a uniform grid (period 1) with exact, periodic antiderivatives:
// g = the function minus its mean, F1 = integral of g (zero mean), F2 = integral of F1. 'mean' is added back by the user.
struct Pwl1
{
    int n = 0; float mean = 0.0f;
    std::vector<double> g, f1, f2;                   // values at the n + 1 grid points (last = first, periodic)
    void build (const std::vector<float>& v)         // v: n samples over one period
    {
        n = (int) v.size();
        if (n < 2) { n = 0; return; }
        double m = 0.0; for (float x : v) m += x; m /= n;
        mean = (float) m;
        const double h = 1.0 / n;
        g.assign ((size_t) n + 1, 0.0); f1.assign ((size_t) n + 1, 0.0); f2.assign ((size_t) n + 1, 0.0);
        for (int i = 0; i <= n; ++i) g[(size_t) i] = (double) v[(size_t) (i % n)] - m;
        for (int i = 0; i < n; ++i) f1[(size_t) i + 1] = f1[(size_t) i] + h * 0.5 * (g[(size_t) i] + g[(size_t) i + 1]);
        // zero-mean F1 (exact mean of the piecewise quadratic)
        double m1 = 0.0;
        for (int i = 0; i < n; ++i) m1 += h * (f1[(size_t) i] + h * (g[(size_t) i] / 2.0 + (g[(size_t) i + 1] - g[(size_t) i]) / 6.0));
        for (auto& x : f1) x -= m1;
        for (int i = 0; i < n; ++i)
        {
            const double a = g[(size_t) i], b = g[(size_t) i + 1];
            f2[(size_t) i + 1] = f2[(size_t) i] + h * f1[(size_t) i] + h * h * (a / 2.0 + (b - a) / 6.0);
        }
        // F2 is periodic because F1 has zero mean: f2[n] equals f2[0] up to rounding
    }
    void eval (double x, double& v1, double& v2) const noexcept
    {
        x -= std::floor (x);
        if (! (x >= 0.0 && x < 1.0)) x = 0.0;                            // NaN / inf phase: never a wild index
        const double p = x * n; int i = std::clamp ((int) p, 0, n - 1);
        const double h = 1.0 / n, s = (p - i) * h, a = g[(size_t) i], d = (g[(size_t) i + 1] - a) / h;
        v1 = f1[(size_t) i] + a * s + d * s * s * 0.5;
        v2 = f2[(size_t) i] + f1[(size_t) i] * s + a * s * s * 0.5 + d * s * s * s / 6.0;
    }
    double value (double x) const noexcept
    {
        x -= std::floor (x);
        if (! (x >= 0.0 && x < 1.0)) x = 0.0;                            // NaN / inf phase: never a wild index
        const double p = x * n; int i = std::clamp ((int) p, 0, n - 1);
        const double t = p - i;
        return g[(size_t) i] + (g[(size_t) i + 1] - g[(size_t) i]) * t;
    }
    // integral over time t in [0, d] of g (x0 + (x1 - x0) t / d) * (w0 + (w1 - w0) t / d) dt  (x in cycles, unwrapped)
    double segment (double x0, double x1, double d, double w0, double w1) const noexcept
    {
        const double dx = x1 - x0;
        if (std::abs (dx) < 1.0e-7) return d * value (0.5 * (x0 + x1)) * 0.5 * (w0 + w1);
        double a1, a2, b1, b2;
        eval (x0, a1, a2); eval (x1, b1, b2);
        return d / dx * (w0 * (b1 - a1) + (w1 - w0) * (b1 - (b2 - a2) / dx));
    }
};
} // namespace sg
