// v42: engines updated after Icarus 3 (resynthesis), VPS Avenger 2 (granular) and Rapid (wavetable)
#include "SGEngine.h"
#include "SGGranular.h"
#include "SGSpectralNodes.h"
#include "SGSingleCycle.h"
#include <cstdio>
#include <cmath>
#include <thread>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const float sr = 48000;

static int paramIndex (Node& n, const char* name) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == name) return i; return -1; }
static void setP (Node& n, const char* name, float v) { const int i = paramIndex (n, name); if (i < 0) { std::printf ("no param %s\n", name); ++fails; return; } n.setParam (i, v); }

// autocorrelation pitch in 100..2000 Hz: the first local maximum within 90% of the best, refined by a parabola
static float pitchOf (const std::vector<float>& y, size_t from, size_t len)
{
    const int lo = (int) (sr / 2000), hi = (int) (sr / 100);
    std::vector<double> v ((size_t) hi + 2, 0.0);
    double bv = -1e30;
    for (int lag = lo; lag <= hi + 1; ++lag)
    {
        double a = 0, e0 = 0, e1 = 0;
        for (size_t i = from; i < from + len; ++i) { a += (double) y[i] * y[i + (size_t) lag]; e0 += (double) y[i] * y[i]; e1 += (double) y[i + (size_t) lag] * y[i + (size_t) lag]; }
        v[(size_t) lag] = a / std::sqrt (e0 * e1 + 1e-18);
        if (lag <= hi) bv = std::max (bv, v[(size_t) lag]);
    }
    for (int lag = lo + 1; lag <= hi; ++lag)
        if (v[(size_t) lag] >= v[(size_t) lag - 1] && v[(size_t) lag] >= v[(size_t) lag + 1] && v[(size_t) lag] > 0.9 * bv)
        {
            const double a = v[(size_t) lag - 1], b = v[(size_t) lag], c = v[(size_t) lag + 1];
            const double d = (a - c) / (2.0 * (a - 2.0 * b + c) - 1e-18);
            return (float) (sr / ((double) lag + std::clamp (d, -0.5, 0.5)));
        }
    return 0.0f;
}

struct Rendered { std::vector<float> l, r; };
template <typename Setup>
static Rendered render (const char* type, Setup setup, int blocks, int note = 69)
{
    Engine e; e.prepare (sr, 256); Patch p; p.settings.voices = 1;
    auto* m = p.add (type, 0, 0); auto* out = p.add ("audio_out", 300, 0);
    p.connect (m->id, 0, out->id, 0); p.connect (m->id, 0, out->id, 1);
    setup (*m->node);
    for (int k = 0; k < 6; ++k) { m->node->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (2)); }
    e.rebuild (p);
    Rendered r; std::vector<float> L (256), R (256), z (256, 0.0f); float* o[2] { L.data(), R.data() }; const float* in[2] { z.data(), z.data() };
    for (int b = 0; b < blocks; ++b)
    {
        MidiEv ev { 0, 0x90, (uint8_t) note, 100 };
        e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0);
        r.l.insert (r.l.end(), L.begin(), L.end()); r.r.insert (r.r.end(), R.begin(), R.end());
    }
    return r;
}
static float peak (const std::vector<float>& y) { float p = 0; for (float v : y) { if (! std::isfinite (v)) return 1e9f; p = std::max (p, std::abs (v)); } return p; }

int main()
{
    // ---------------- granular (Avenger 2 style)
    std::vector<float> sine ((size_t) (sr * 3));
    for (size_t i = 0; i < sine.size(); ++i) sine[i] = 0.5f * (float) std::sin (2 * 3.14159265 * 440.0 * (double) i / sr);
    auto gran = [&] (int mode, float sizeMs, float stereoPitch = 0, int window = 0)
    {
        return render ("granular", [&] (Node& n)
        {
            auto* g = dynamic_cast<GranularNode*> (&n);
            g->setSample (sine, sine, sr, "sine");
            setP (n, "Source", 1); setP (n, "Mode", (float) mode); setP (n, "Size", sizeMs); setP (n, "Density", 40); setP (n, "Spray", 0.2f);
            setP (n, "Key Track", 0); setP (n, "Pitch Rand", 0); setP (n, "Stereo Pitch", stereoPitch); setP (n, "Window", (float) window);
        }, 120);
    };
    for (float size : { 20.0f, 80.0f, 300.0f })
    {
        const auto r = gran (0, size);
        const float f = pitchOf (r.l, 20000, 4096);
        CHECK (std::abs (f / 440.0f - 1.0f) < 0.03f && peak (r.l) > 0.05f, "Classic grains, size %3.0f ms: pitch %.1f Hz (440)", size, f);
    }
    for (float size : { 20.0f, 40.0f, 200.0f })
    {
        const auto r = gran (1, size);
        const float f = pitchOf (r.l, 20000, 4096);
        CHECK (std::abs (f / 440.0f - 1.0f) < 0.04f && peak (r.l) < 8.0f, "Spectral grains, size %3.0f ms: pitch %.1f Hz (was size-dependent before)", size, f);
    }
    {
        const auto r = gran (0, 80, 12);
        const float fl = pitchOf (r.l, 20000, 4096), fr = pitchOf (r.r, 20000, 4096);
        CHECK (std::abs (fl / 220.0f - 1.0f) < 0.04f && std::abs (fr / 880.0f - 1.0f) < 0.04f, "Stereo Pitch 12 st: left %.1f Hz, right %.1f Hz", fl, fr);
    }
    for (int w = 5; w <= 8; ++w)
    {
        const auto r = gran (0, 60, 0, w);
        CHECK (peak (r.l) > 0.02f && peak (r.l) < 8.0f, "window %d (ramps) plays, peak %.2f", w, peak (r.l));
    }

    // ---------------- wavetable (Rapid style inserts)
    for (int mode = 0; mode < (int) wtwarp::names().size(); ++mode)
    {
        const auto r = render ("wavetable", [&] (Node& n) { setP (n, "Warp Mode", (float) mode); setP (n, "Warp", 0.6f); setP (n, "Unison", 3); }, 60, 72);
        const float pk = peak (r.l);
        CHECK (pk > 0.01f && pk < 4.0f, "warp %-14s plays cleanly (peak %.2f)", wtwarp::names()[(size_t) mode].c_str(), pk);
    }
    {   // Drift / Chaos change the sound over time; PM Sine adds harmonics vs None
        auto energyHF = [] (const std::vector<float>& y) { double e = 0; for (size_t i = 1; i < y.size(); ++i) { const double d = y[i] - y[i - 1]; e += d * d; } return e; };
        const auto none = render ("wavetable", [&] (Node& n) { setP (n, "Table", 0); setP (n, "Warp Mode", 0); }, 40, 60);
        const auto pm = render ("wavetable", [&] (Node& n) { setP (n, "Table", 0); setP (n, "Warp Mode", 17); setP (n, "Warp", 0.8f); setP (n, "Ratio", 3); }, 40, 60);
        CHECK (energyHF (pm.l) > energyHF (none.l) * 1.3, "PM Sine (ratio 3) brightens the wave");
    }
    {   // Scan: a 2-frame table (sine -> saw) moves from dark to bright on its own
        auto r = render ("wavetable", [&] (Node& n)
        {
            std::vector<std::vector<float>> fr (2, std::vector<float> (2048));
            for (int i = 0; i < 2048; ++i) { fr[0][(size_t) i] = std::sin (kTwoPi * i / 2048.0f); fr[1][(size_t) i] = 1.0f - 2.0f * i / 2048.0f; }
            dynamic_cast<WavetableNode*> (&n)->setUserTable (fr, "t");
            setP (n, "Table", (float) builtinWaveBankNames().size());
            setP (n, "Scan", 1); setP (n, "Scan Time", 500); setP (n, "Position", 0);
        }, 200, 57);
        auto bright = [&] (size_t a) { double e = 0, d = 0; for (size_t i = a; i < a + 4800; ++i) { e += (double) r.l[i] * r.l[i]; const double q = r.l[i] - r.l[i - 1]; d += q * q; } return d / (e + 1e-12); };
        CHECK (bright (40000) > bright (2000) * 3.0, "Scan One Shot morphs sine -> saw over Scan Time (%.4f -> %.4f)", bright (2000), bright (40000));
    }

    // ---------------- resynthesis (Icarus style): long sounds keep their evolution in up to 256 frames
    {
        std::vector<float> x ((size_t) (sr * 4));
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double t = (double) i / sr, b = t / 4.0;    // brightness rises over 4 s
            x[i] = (float) (0.4 * std::sin (2 * kPiD * 220 * t) + 0.3 * b * std::sin (2 * kPiD * 660 * t) + 0.2 * b * std::sin (2 * kPiD * 1100 * t));
        }
        float f0 = 0;
        const auto fr = cycle::extractCycleFrames (x, sr, 256, 2048, &f0);
        CHECK (fr.size() > 64 && fr.size() <= 256, "4 s sound -> %d single-cycle frames (old limit 64)", (int) fr.size());
        CHECK (std::abs (f0 - 220.0f) < 3.0f, "pitch found %.1f Hz", f0);
        auto h3 = [] (const std::vector<float>& c) { double re = 0, im = 0; for (size_t i = 0; i < c.size(); ++i) { re += c[i] * std::cos (2 * kPiD * 3 * i / c.size()); im += c[i] * std::sin (2 * kPiD * 3 * i / c.size()); } return std::sqrt (re * re + im * im); };
        CHECK (! fr.empty() && h3 (fr.back()) > h3 (fr.front()) * 2.0, "the frames follow the timbre (3rd harmonic grows)");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
