// v29.28: Resynth 512 harmonics on a low note; One Shot hold shaping (odd/even, partials, tilt) and Hold Point
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
static std::vector<double> spec (const std::vector<float>& y, double t0, int N = 16384)
{
    std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[(size_t) (t0 * SR) + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
    std::vector<double> m (N / 2); for (int k = 0; k < N / 2; ++k) m[(size_t) k] = std::abs (b[(size_t) k]); return m;
}
static double bandE (const std::vector<double>& m, double lo, double hi) { double e = 0; const int N = (int) m.size() * 2; for (int k = (int) (lo * N / SR); k < (int) (hi * N / SR); ++k) e += m[(size_t) k] * m[(size_t) k]; return e; }
static double harmE (const std::vector<double>& m, double f0, bool odd) { double e = 0; const int N = (int) m.size() * 2; for (int h = odd ? 3 : 2; h * f0 < 8000; h += 2) { const int k = (int) std::lround (h * f0 * N / SR); for (int d = -3; d <= 3; ++d) e += m[(size_t) (k + d)] * m[(size_t) (k + d)]; } return e; }
template <class Setup>
static std::vector<float> run (const char* type, int note, double secs, Setup&& setup)
{
    Engine e (1); e.prepare (SR, 256); Patch p;
    auto* n = p.add (type, 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
    setup (n->node.get());
    e.rebuild (p);
    std::vector<float> L (256), R (256), Z (256, 0.0f), y; float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() };
    for (int b = 0; b < (int) (secs * SR / 256); ++b)
    {
        MidiEv on { 0, 0x90, (uint8_t) note, 100 }; const MidiEv* ev = b == 0 ? &on : nullptr;
        e.process (oo, 2, in, 2, in, 2, 256, ev, ev ? 1 : 0); y.insert (y.end(), L.begin(), L.end());
        n->node->collectGarbage();
    }
    return y;
}
int main()
{
    // 1) Resynth: a 55 Hz saw (harmonics to 20 kHz); energy 8 .. 16 kHz relative to the source
    std::vector<float> saw ((size_t) (2.0 * SR));
    for (size_t i = 0; i < saw.size(); ++i) { double v = 0; for (int k = 1; k * 55.0 < 20000; ++k) v += std::sin (2 * M_PI * 55 * k * i / SR) / k; saw[i] = (float) (0.3 * v); }
    const auto ms = spec (saw, 0.5);
    for (int H : { 128, 512 })
    {
        auto y = run ("resynth", 33, 1.5, [&] (Node* nd) { auto* r = dynamic_cast<ResynthNode*> (nd); r->loadAudio (saw, SR, "saw55");
            for (int k = 0; k < 2000 && r->uiData() == nullptr; ++k) { r->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (5)); }
            r->setParam (ResynthNode::pHarmonics, (float) H); r->setParam (ResynthNode::pRoot, 34); r->setParam (ResynthNode::pPitchTrack, 0); });
        const auto m = spec (y, 0.5);
        const double rel = 10 * std::log10 ((bandE (m, 8000, 16000) / bandE (m, 50, 8000)) / (bandE (ms, 8000, 16000) / bandE (ms, 50, 8000)));
        std::printf ("Resynth Harmonics %d, 55 Hz saw: 8-16 kHz balance vs source %.1f dB\n", H, rel);
        if (H == 512) check (rel > -6.0, "512 harmonics keep the top octaves of a low note");
    }
    // 2) One Shot hold shaping on a decaying 220 Hz tone
    std::vector<float> x ((size_t) (1.6 * SR));
    for (size_t i = 0; i < x.size(); ++i) { const double t = i / (double) SR; double v = 0; for (int k = 1; k <= 12; ++k) v += std::sin (2 * M_PI * 220 * k * t) / k * std::exp (-t * 2.0); x[i] = (float) (0.5 * v); }
    auto os = [&] (float oe, float parts, float tilt, float point)
    {
        return run ("sampler", 57, 2.5, [&] (Node* nd) { auto* sm = dynamic_cast<SamplerNode*> (nd);
            sm->setSample (x, x, SR, "tone"); sm->requestAnalysis(); sm->collectGarbage(); sm->waitForAnalysis (120000); for (int k = 0; k < 4; ++k) sm->collectGarbage();
            sm->setParam (SamplerNode::pWarp, 3); sm->setParam (SamplerNode::pRoot, 57); sm->setParam (SamplerNode::pHoldMotion, 0);
            sm->setParam (SamplerNode::pHoldOddEven, oe); sm->setParam (SamplerNode::pHoldPartials, parts); sm->setParam (SamplerNode::pHoldTilt, tilt); sm->setParam (SamplerNode::pHoldPoint, point); });
    };
    const auto base = spec (os (0, 512, 0, 0), 1.8), noEven = spec (os (-1, 512, 0, 0), 1.8), few = spec (os (0, 8, 0, 0), 1.8), dark = spec (os (0, 512, -6, 0), 1.8);
    const double eo0 = 10 * std::log10 (harmE (base, 220, false) / harmE (base, 220, true)), eo1 = 10 * std::log10 (harmE (noEven, 220, false) / harmE (noEven, 220, true));
    std::printf ("even/odd harmonic energy: neutral %.1f dB, Odd/Even -1 %.1f dB\n", eo0, eo1);
    check (eo1 < eo0 - 20, "Hold Odd/Even -1 removes the even harmonics");
    const double hfB = bandE (base, 2000, 4000) / bandE (base, 150, 1000), hfF = bandE (few, 2000, 4000) / bandE (few, 150, 1000), hfD = bandE (dark, 2000, 4000) / bandE (dark, 150, 1000);
    std::printf ("2-4 kHz vs body: all partials %.1f dB, 8 partials %.1f dB, tilt -6 dB/oct %.1f dB\n", 10 * std::log10 (hfB), 10 * std::log10 (hfF), 10 * std::log10 (hfD));
    check (hfF < 0.1 * hfB, "Hold Partials 8 keeps only the strongest partials");
    check (hfD < 0.4 * hfB, "Hold Tilt darkens the hold");
    // Hold Point 0.6: hold starts later -> the held level is lower than with the automatic (earlier) point
    auto rms = [] (const std::vector<float>& y, double a, double b) { double s = 0; for (size_t i = (size_t) (a * SR); i < (size_t) (b * SR); ++i) s += y[i] * y[i]; return std::sqrt (s / ((b - a) * SR)); };
    const double lAuto = rms (os (0, 512, 0, 0), 1.8, 2.2), lLate = rms (os (0, 512, 0, 0.6f), 1.8, 2.2);
    std::printf ("held level: automatic point %.4f, Hold Point 60 %% %.4f\n", lAuto, lLate);
    check (lLate < 0.6 * lAuto && lLate > 0.01 * lAuto, "Hold Point moves the held moment (later = quieter part of the decay)");
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
