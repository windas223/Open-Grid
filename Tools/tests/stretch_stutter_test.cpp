// Regression check for the v48 time-stretch fixes (stutter / pitch wobble on dense material). No JUCE:
//   g++ -std=c++20 -O2 -I Source/Core Tools/tests/stretch_stutter_test.cpp Source/Core/SGStretch.cpp -o stretch_test && ./stretch_test
// Signal: sustained chord (3 partials + harmonics) with plucked attacks every 90 ms (dense onsets).
// Measures (a) clicks = 1 ms high-frequency jumps (each pluck is one; more = clicks), (b) pitch wobble of the 440 Hz partial.
// Before v48: wobble 8 - 28 ct. After: about 3 ct.
#include "SGStretch.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
using namespace sg::stretch;
static int clicks (const std::vector<float>& y, float sr)
{
    // 2nd-order high-pass (difference twice) energy per ms, count 6x jumps
    const int H = (int) (sr / 1000); int n = 0; double prev = 0;
    for (size_t b = 2; b + H < y.size(); b += H)
    {
        double e = 0; for (int i = 0; i < H; ++i) { const double d = y[b + i] - 2 * y[b + i - 1] + y[b + i - 2]; e += d * d; }
        e = std::sqrt (e / H) + 1e-7; if (prev > 0 && e > 6 * prev) ++n; prev = e;
    }
    return n;
}
static double wobbleCents (const std::vector<float>& y, float sr, double f0)
{
    // demodulate at f0 in 20 ms blocks, phase slope -> frequency; report the standard deviation in cents
    const int H = (int) (0.02f * sr); std::vector<double> fr; double lastPh = 0; bool have = false;
    for (size_t b = 0; b + H < y.size(); b += H)
    {
        double re = 0, im = 0; for (int i = 0; i < H; ++i) { const double t = (b + i) / (double) sr; re += y[b + i] * std::cos (2 * M_PI * f0 * t); im -= y[b + i] * std::sin (2 * M_PI * f0 * t); }
        const double ph = std::atan2 (im, re);
        if (have) { double d = ph - lastPh; d -= 2 * M_PI * std::round (d / (2 * M_PI)); fr.push_back (f0 + d / (2 * M_PI * H / sr)); }
        lastPh = ph; have = true;
    }
    double m = 0; for (double v : fr) m += v; m /= std::max<size_t> (1, fr.size());
    double v2 = 0; for (double v : fr) v2 += std::pow (1200 * std::log2 (v / m), 2);
    return std::sqrt (v2 / std::max<size_t> (1, fr.size()));
}
int main()
{
    const float sr = 48000; const int len = (int) (sr * 6);
    std::vector<float> x (len); std::mt19937 rng (3); std::uniform_real_distribution<float> u (-1, 1);
    for (int i = 0; i < len; ++i)
    {
        const double t = i / (double) sr;
        double v = 0.2 * std::sin (2 * M_PI * 440 * t) + 0.12 * std::sin (2 * M_PI * 554.37 * t) + 0.1 * std::sin (2 * M_PI * 659.25 * t + 1);
        const double tp = std::fmod (t, 0.09);                                   // pluck every 90 ms
        v += 0.25 * std::exp (-tp * 60) * std::sin (2 * M_PI * 1318.5 * t) + 0.15 * std::exp (-tp * 400) * u (rng);
        x[(size_t) i] = (float) v;
    }
    auto A = Analysis::analyze (x.data(), x.data(), len, sr, nullptr, 60.0, true);
    int fails = 0;
    for (double ratio : { 0.997, 0.8, 0.6, 0.5, 0.35, 0.25, 1.3 })
    {
        Player p; Player::Settings st; st.speed = ratio; st.outRate = sr; st.endS = len - 1; st.loopE = len - 1; st.transients = 1.0f;
        p.reset (*A, st, 0, 1);
        std::vector<float> y; float l[64], r[64];
        while (p.render (*A, st, l, r, 64, x.data(), x.data(), len)) y.insert (y.end(), l, l + 64);
        const int c = clicks (y, sr); const double w = wobbleCents (y, sr, 440.0);
        const bool ok = c <= (int) (1.15 * (double) A->onsets.size()) && w < 6.0;      // one legit HF jump per pluck
        printf ("ratio %.3f  onsets %zu  clicks %d  wobble %.2f ct  %s\n", ratio, A->onsets.size(), c, w, ok ? "OK" : "FAIL");
        fails += ok ? 0 : 1;
    }
    return fails;
}
