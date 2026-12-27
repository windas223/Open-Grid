// =============================================================================
//  Open Grid - first-order antiderivative anti-aliasing from a lookup table (v29.14)
//  After Gabrielli & Squartini, "Simplifying Antiderivative Antialiasing with Lookup Table Integration", DAFx 2025.
//
//  Any static curve f (built-in models, drawn curves) gets ADAA without an analytic antiderivative: F = integral of f
//  is tabulated once by numerical integration (Simpson per cell) on [-R, R]; between nodes F is read with a cubic
//  Hermite interpolant that uses f itself as the exact slope (error O(h^4)). Per sample:
//        y = (F(v_n) - F(v_{n-1})) / (v_n - v_{n-1})           (f at the midpoint when the step is tiny)
//  which is the continuous-time average of f over the linearly interpolated input: strong aliasing reduction at 1x,
//  half a sample of delay (callers delay the dry path by the same half sample). Outside [-R, R] f is used directly.
// =============================================================================
#pragma once
#include <vector>
#include <cmath>
#include <algorithm>

namespace sg
{
namespace adaa
{
struct Table
{
    double R = 32.0, h = 0.0, inv = 0.0;
    int N = 0;
    std::vector<double> F, f, F2;          // F2 = integral of F (second order)
    template <class Fn> void build (Fn&& fn, double range = 32.0, int cells = 8192)
    {
        R = range; N = cells; h = 2.0 * R / N; inv = 1.0 / h;
        F.assign ((size_t) N + 1, 0.0); f.assign ((size_t) N + 1, 0.0);
        for (int i = 0; i <= N; ++i) f[(size_t) i] = (double) fn (-R + i * h);
        // F(0) = 0 at the centre; Simpson per cell outwards
        const int c = N / 2;
        for (int i = c; i < N; ++i) { const double x = -R + i * h; F[(size_t) i + 1] = F[(size_t) i] + h / 6.0 * (f[(size_t) i] + 4.0 * (double) fn (x + 0.5 * h) + f[(size_t) i + 1]); }
        for (int i = c; i > 0; --i) { const double x = -R + i * h; F[(size_t) i - 1] = F[(size_t) i] - h / 6.0 * (f[(size_t) i - 1] + 4.0 * (double) fn (x - 0.5 * h) + f[(size_t) i]); }
        // F2: Simpson with the Hermite midpoint of F
        F2.assign ((size_t) N + 1, 0.0);
        for (int i = c; i < N; ++i) F2[(size_t) i + 1] = F2[(size_t) i] + h / 6.0 * (F[(size_t) i] + 4.0 * antider (-R + (i + 0.5) * h) + F[(size_t) i + 1]);
        for (int i = c; i > 0; --i) F2[(size_t) i - 1] = F2[(size_t) i] - h / 6.0 * (F[(size_t) i - 1] + 4.0 * antider (-R + (i - 0.5) * h) + F[(size_t) i]);
    }
    double antider2 (double v) const noexcept
    {
        const double x = (v + R) * inv;
        int i = (int) x; if (i >= N) i = N - 1; if (i < 0) i = 0;
        const double t = x - i, t2 = t * t, t3 = t2 * t;
        const double h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
        return h00 * F2[(size_t) i] + h10 * h * F[(size_t) i] + h01 * F2[(size_t) i + 1] + h11 * h * F[(size_t) i + 1];
    }
    // second-order ADAA (Bilbao, Esqueda & Valimaki 2017): one sample of delay, much stronger at high frequencies.
    //   D(a, b) = (F2(a) - F2(b)) / (a - b)  (= F at the midpoint when a ~ b)
    //   y = 2 / (v2 - v0) * (D(v2, v1) - D(v1, v0)),  v2 newest; ill-conditioned (v2 ~ v0): first-order of the midpoints
    template <class Fn> double step2 (double v2, double v1, double v0, Fn&& fnDirect) const noexcept
    {
        if (std::abs (v2) >= R || std::abs (v1) >= R || std::abs (v0) >= R) return (double) fnDirect (v1);
        auto D = [this] (double a, double b) { const double d = a - b; return std::abs (d) < 1e-4 ? antider (0.5 * (a + b)) : (antider2 (a) - antider2 (b)) / d; };
        const double w = v2 - v0;
        if (std::abs (w) < 1e-4)
        {   // v2 ~ v0: f averaged over [v1, (v0 + v2) / 2] (first-order form)
            const double m = 0.5 * (v2 + v0), d = m - v1;
            return std::abs (d) < 1e-4 ? value (0.5 * (m + v1)) : (antider (m) - antider (v1)) / d;
        }
        return 2.0 / w * (D (v2, v1) - D (v1, v0));
    }
    bool ready() const noexcept { return N > 0; }
    double antider (double v) const noexcept
    {
        const double x = (v + R) * inv;
        int i = (int) x; if (i >= N) i = N - 1; if (i < 0) i = 0;
        const double t = x - i, t2 = t * t, t3 = t2 * t;
        const double h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
        return h00 * F[(size_t) i] + h10 * h * f[(size_t) i] + h01 * F[(size_t) i + 1] + h11 * h * f[(size_t) i + 1];
    }
    double value (double v) const noexcept
    {
        const double x = std::clamp ((v + R) * inv, 0.0, (double) N);
        const int i = std::min ((int) x, N - 1); const double t = x - i;
        return f[(size_t) i] + t * (f[(size_t) i + 1] - f[(size_t) i]);
    }
    // one ADAA step; fnDirect: the curve itself, for inputs outside the table
    template <class Fn> double step (double v1, double v0, Fn&& fnDirect) const noexcept
    {
        if (std::abs (v1) >= R || std::abs (v0) >= R) return (double) fnDirect (0.5 * (v1 + v0));
        const double d = v1 - v0;
        if (std::abs (d) < 1e-5) return value (0.5 * (v1 + v0));
        return (antider (v1) - antider (v0)) / d;
    }
};
} // namespace adaa
} // namespace sg
