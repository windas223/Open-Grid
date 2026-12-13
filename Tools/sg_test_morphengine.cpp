// v29.17 Morph Engine: corner = source, partial gliding frequency morph, element (timbre/freq) independence,
// resynthesised timeline, noise bands, save/load, cost
#include "SGEngine.h"
#include "SGMorphEngine.h"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <complex>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
struct Rig
{
    Engine e; Patch p; int id; MorphEngineNode* me;
    Rig() { e.prepare (SR, 256); id = p.add ("morph_engine", 0, 0)->id; const int o = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, o, 0); me = dynamic_cast<MorphEngineNode*> (p.find (id)->node.get()); }
    void set (const char* nm, float v) { Node* nd = me; for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) { nd->setParam (i, v); return; } std::printf ("no %s\n", nm); }
    std::vector<float> play (int note, float secs, double* t = nullptr)
    {
        e.rebuild (p); std::vector<float> y, l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < (int) (secs * SR / 256); ++b) { MidiEv ev { 0, 0x90, (uint8_t) note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
        if (t) *t = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        return y;
    }
    void only (std::vector<std::shared_ptr<morph::Source>> v, std::vector<std::pair<float, float>> pos)
    {
        while (me->sourceNames().size() > 1) me->removeSource (0);
        for (auto& s : v) me->addSource (s);
        me->removeSource (0);
        for (size_t i = 0; i < pos.size(); ++i) me->moveSource ((int) i, pos[i].first, pos[i].second);
        p.find (id)->node->beginBlock (GlobalInfo());
    }
};
static std::vector<double> spec (const std::vector<float>& x, size_t at)
{
    const int N = 16384; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = x[at + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
    std::vector<double> m (N / 2); for (int k = 0; k < N / 2; ++k) m[(size_t) k] = std::abs (b[(size_t) k]); return m;
}
static double peakHz (const std::vector<double>& m, double lo, double hi) { const double bw = SR / 16384.0; int best = (int) (lo / bw); for (int k = (int) (lo / bw); k <= (int) (hi / bw); ++k) if (m[(size_t) k] > m[(size_t) best]) best = k; return best * bw; }
static double levelAt (const std::vector<double>& m, double hz) { const double bw = SR / 16384.0; double mx = 0; for (int k = (int) (hz / bw) - 3; k <= (int) (hz / bw) + 3; ++k) mx = std::max (mx, m[(size_t) k]); return 20 * std::log10 (mx + 1e-12); }
int main()
{
    const double f0 = 220.0;
    {   // 1. a source corner reproduces the source
        Rig r; r.only ({ morph::waveSource (0, "Saw"), morph::waveSource (3, "Sine") }, { { -1, 0 }, { 1, 0 } });
        r.set ("Timbre X", -1); r.set ("Sharpness", 1);
        auto y = r.play (57, 0.6f); auto m = spec (y, 9600);
        const double d2 = levelAt (m, 2 * f0) - levelAt (m, f0), d5 = levelAt (m, 5 * f0) - levelAt (m, f0);
        std::printf ("saw corner: h2 %.1f dB, h5 %.1f dB re h1 (saw: -6.0, -14.0)\n", d2, d5);
        check (std::abs (d2 + 6.0) < 1.0 && std::abs (d5 + 14.0) < 1.5, "a source position reproduces that source");
    }
    {   // 2. frequency morph glides partials (harmonic saw <-> bell 2.76): halfway -> one peak at the geometric mean
        Rig r; r.only ({ morph::waveSource (3, "Sine"), morph::waveSource (3, "Sine") }, { { -1, 0 }, { 1, 0 } });
        auto bell = std::make_shared<morph::Source> (*morph::waveSource (5, "Bell"));
        auto harm = std::make_shared<morph::Source> (*bell); for (int k = 0; k < harm->partials; ++k) harm->ratio[(size_t) k] = (float) (k + 1);
        r.only ({ harm, bell }, { { -1, 0 }, { 1, 0 } });
        r.set ("Timbre X", -1); r.set ("Link", 0); r.set ("Freq X", 0); r.set ("Sharpness", 0.3f);
        auto y = r.play (57, 0.6f); auto m = spec (y, 9600);
        const double pk = peakHz (m, 1.6 * f0, 3.2 * f0), expect = f0 * std::sqrt (2.0 * 2.76);
        const double cross = levelAt (m, 2 * f0) - levelAt (m, pk), cross2 = levelAt (m, 2.76 * f0) - levelAt (m, pk);
        std::printf ("freq morph halfway: partial 2 at %.1f Hz (geometric mean %.1f), energy left at 2.0x %.1f dB, at 2.76x %.1f dB\n", pk, expect, cross, cross2);
        check (std::abs (pk - expect) < 4.0, "partial 2 glides to the geometric mean (no cross-fade)");
        check (cross < -20 && cross2 < -20, "no residue at either source frequency");
        // element independence: timbre stays the harmonic source's amplitudes (bell's harmonic 2 amp is the same here: check h1 dominant)
    }
    {   // 3. resynthesised timeline: a tone that gets darker -> the engine's spectrum darkens over time; noise bands present
        std::vector<float> a ((size_t) (2.0f * SR));
        for (size_t i = 0; i < a.size(); ++i)
        {
            const double t = (double) i / SR; double s = 0;
            for (int k = 1; k <= 20; ++k) s += std::exp (-t * 2.0 * k / 4.0) / k * std::sin (2 * M_PI * 196 * k * t);
            a[i] = (float) (0.4 * s + 0.02 * (((i * 1103515245u + 12345u) >> 9) % 2001 / 1000.0 - 1.0));
        }
        auto src = morph::audioSource (a, SR, "dark", nullptr);
        check (src != nullptr && src->frames > 50 && src->partials >= 10, "audio is analysed into a partial timeline");
        if (src)
        {
            std::printf ("analysed: %d frames at %.0f fps, %d partials\n", src->frames, src->frameRate, src->partials);
            Rig r; r.only ({ src }, { { 0, 0 } }); r.set ("Playback", 0);
            auto y = r.play (55, 2.0f);   // G3 = 196 Hz, the source's pitch
            auto cen = [&] (size_t at, const std::vector<float>& yy) { auto m = spec (yy, at); double s = 0, s1 = 0; for (size_t k = 5; k < m.size(); ++k) { s += m[k] * m[k]; s1 += m[k] * m[k] * k; } return s1 / s * SR / 16384; };
            const double c1 = cen (2400, y), c2 = cen (60000, y), s1 = cen (2400, a), s2 = cen (60000, a);
            std::printf ("centroid 0.05 s -> 1.25 s: source %.0f -> %.0f Hz, Morph Engine %.0f -> %.0f Hz\n", s1, s2, c1, c2);
            check (std::abs ((c2 / c1) / (s2 / s1) - 1.0) < 0.15, "the timeline plays: the spectrum darkens like the source");
            // save / load
            ExtraData d; r.me->saveExtra (d);
            Rig r2; r2.me->loadExtra (d); r2.p.find (r2.id)->node->beginBlock (GlobalInfo()); r2.set ("Playback", 0);
            auto y2 = r2.play (55, 0.5f);
            double e1 = 0, e2 = 0; for (size_t i = 4800; i < 24000; ++i) { e1 += y[i] * y[i]; e2 += y2[i] * y2[i]; }
            std::printf ("save/load: energy ratio %.3f\n", e2 / e1);
            check (std::abs (e2 / e1 - 1.0) < 0.05 && r2.me->sourceNames().size() == 1, "save / load round trip");
        }
    }
    {   // 4. cost: default 4 sources, one note at C3 (all partials), with 4-voice unison
        Rig r; double t1, t4;
        r.play (48, 2.0f, &t1); r.set ("Detune Voices", 4); r.set ("Spectral Detune", 0.3f); r.play (48, 2.0f, &t4);
        std::printf ("cost per note, C3: %.1f%% of one core (1 voice), %.1f%% (4-voice unison)\n", 100 * t1 / 2, 100 * t4 / 2);
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
