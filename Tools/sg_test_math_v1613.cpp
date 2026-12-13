// v16.13 Math additions: Math Fn functions, 3-Input Math, BLEP Correct (aliasing of a maths-built saw / pulse / sync).
#include "SGEngine.h"
#include <cstdio>
#include <complex>
#include <functional>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf ("  FAIL: " __VA_ARGS__); std::printf ("\n"); } } while (0)
static int pidx (Node& n, const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; }
// builds: phasor -> uni>bi (naive saw) [-> blep] -> out ; returns left channel
static std::vector<float> run (std::function<int (Patch&)> build, int note, int N = 8192)
{
    Engine e; e.prepare (48000, 256); e.setThreads (1);
    Patch p; const int src = build (p); auto* o = p.add ("audio_out", 900, 0);
    p.connect (src, 0, o->id, 0); p.connect (src, 0, o->id, 1);
    e.rebuild (p);
    float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
    std::vector<float> y; MidiEv ev { 0, 0x90, (uint8_t) note, 100 };
    for (int b = 0; b < (N + 4096) / 256; ++b) { e.process (out, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); if (b >= 16) y.insert (y.end(), L, L + 256); }
    y.resize ((size_t) N); return y;
}
// alias ratio: energy away from harmonics of f0 / total (Hann windowed DFT via FFT)
static float aliasDb (const std::vector<float>& y, float f0)
{
    const int N = (int) y.size(); std::vector<std::complex<float>> b ((size_t) N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) i] * (0.5f - 0.5f * std::cos (2 * 3.14159265f * i / N)), 0 };
    FFT::get (N).perform (b.data(), false);
    { int pk = 1; for (int k = 1; k < N / 2; ++k) if (std::norm (b[(size_t) k]) > std::norm (b[(size_t) pk])) pk = k; static int once = 0; if (once++ < 6) std::printf ("   (peak at %.1f Hz)\n", pk * 48000.0 / N); }
    double h = 0, a = 0;
    for (int k = 1; k < N / 2; ++k)
    {
        const double f = k * 48000.0 / N, m = std::norm (b[(size_t) k]);
        const double r = f / f0, d = std::abs (r - std::round (r)) * f0;
        if (d < 4 * 48000.0 / N) h += m; else a += m;
    }
    return (float) (10 * std::log10 (a / std::max (1e-20, h)));
}
int main()
{
    // Math Fn new functions
    {
        auto* reg = &Registry::get(); (void) reg;
        Patch p; auto* m = p.add ("math_fn", 0, 0);
        const auto& ch = m->node->spec.params[0].choices;
        CHECK (ch.size() >= 28 && ch[17] == "asin" && ch[27] == "sinc", "Math Fn has the new functions, indices stable for old patches (%d)", (int) ch.size());   // v20: later versions append more
    }
    const int note = 100; const float f0 = 440.0f * std::pow (2.0f, (note - 69) / 12.0f);
    auto naive = [] (Patch& p, bool blep, bool pulse, int& phOut) {
        auto* ph = p.add ("phasor", 0, 0); auto* bi = p.add ("to_bipolar", 100, 0);
        p.connect (ph->id, 0, bi->id, 0); phOut = ph->id;
        int src = bi->id;
        if (pulse)
        {
            // pulse = phase < 0.3 ? 1 : -1  (3-Input Math select)
            auto* c = p.add ("arith", 150, 0); c->node->setParam (0, 1); c->node->setParam (2, 0.3f); p.connect (ph->id, 0, c->id, 0);   // phase - 0.3
            auto* t = p.add ("tri_math", 200, 0); t->node->setParam (0, 3); t->node->setParam (1, -1); t->node->setParam (2, 1); t->node->setParam (3, 0);
            p.connect (c->id, 0, t->id, 2);
            src = t->id;
        }
        if (! blep) return src;
        auto* b = p.add ("blep", 300, 0); p.connect (src, 0, b->id, 0); p.connect (ph->id, 0, b->id, 1);
        if (pulse) { b->node->setParam (0, 1); b->node->setParam (1, 0.3f); }
        return b->id;
    };
    int dummy;
    auto yn = run ([&] (Patch& p) { return naive (p, false, false, dummy); }, note);
    auto yb = run ([&] (Patch& p) { return naive (p, true, false, dummy); }, note);
    auto ys = run ([&] (Patch& p) { return p.add ("saw", 0, 0)->id; }, note);
    const float an = aliasDb (yn, f0), ab = aliasDb (yb, f0), as = aliasDb (ys, f0);
    std::printf ("saw at %.0f Hz: aliasing  naive maths %.1f dB | maths + BLEP %.1f dB | native Saw %.1f dB\n", f0, an, ab, as);
    CHECK (ab < an - 10.0f, "BLEP cuts maths-saw aliasing by > 10 dB");
    auto pn = run ([&] (Patch& p) { return naive (p, false, true, dummy); }, note);
    auto pb = run ([&] (Patch& p) { return naive (p, true, true, dummy); }, note);
    const float qn = aliasDb (pn, f0), qb = aliasDb (pb, f0);
    std::printf ("pulse 30%%:       aliasing  naive maths %.1f dB | maths + BLEP (Edge on) %.1f dB\n", qn, qb);
    CHECK (qb < qn - 10.0f, "BLEP cuts maths-pulse aliasing by > 10 dB");
    // level kept: rms close to naive
    // level: close to an ideal band-limited saw (harmonics below Nyquist only)
    { double sum = 0; for (int k = 1; k * f0 < 24000.0f; ++k) sum += 0.5 / (k * k); const double ideal = 2.0 / 3.14159265 * std::sqrt (sum);
      double r2 = 0; for (float v : yb) r2 += v * v; r2 = std::sqrt (r2 / yb.size());
      std::printf ("rms ideal band-limited saw %.3f, maths + BLEP %.3f\n", ideal, r2);
      CHECK (std::abs (r2 - ideal) / ideal < 0.06, "BLEP level matches a band-limited saw"); }
    // low note: BLEP changes almost nothing audible (corrections only around the wraps)
    auto ln = run ([&] (Patch& p) { return naive (p, false, false, dummy); }, 36), lb = run ([&] (Patch& p) { return naive (p, true, false, dummy); }, 36);
    const float l1 = aliasDb (ln, 65.4f), l2 = aliasDb (lb, 65.4f);
    std::printf ("saw at 65 Hz: naive %.1f dB, BLEP %.1f dB\n", l1, l2);
    CHECK (l2 <= l1 + 0.5f, "low notes stay clean");
    std::printf (fails ? "\n%d FAILURES\n" : "\nALL PASS\n", fails);
    return fails;
}
