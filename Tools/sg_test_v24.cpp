// v24 tests: oscillator pack - Phase Shaper, Feedback FM, Loop Osc, Chaos Osc, Wave Terrain, Scanned, Pulsar
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <functional>
#include <chrono>
#include <random>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

// one oscillator, driven directly (note-on, constant pitch, gate high until gateOff)
struct Osc
{
    std::unique_ptr<Node> n; GlobalInfo gi; float sr;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Osc (const char* id, float rate = SR) : sr (rate)
    {
        n = Registry::get().create (id); n->prepare (sr); n->setVoiceReserve (1); gi.sampleRate = sr;
        ib.assign (n->spec.ins.size() * 2, std::vector<float> (64)); ob.assign (2, std::vector<float> (64));
        for (auto& b : ib) ip.push_back (b.data());
        for (auto& b : ob) op.push_back (b.data());
    }
    Osc& set (int i, float v) { n->setParam (i, v); n->snapSmoothing(); return *this; }
    std::vector<float> play (float note, int N, int gateOff = 1 << 30, std::function<float (int, int)> extra = nullptr)
    {
        VoiceInfo vi; vi.velocity = 1.0f; vi.gate = true; n->noteOn (0, vi);
        std::vector<float> y;
        for (int o = 0; o < N; o += 64)
        {
            for (size_t p = 0; p < n->spec.ins.size(); ++p)
            {
                const auto& ps = n->spec.ins[p];
                for (int i = 0; i < 64; ++i)
                {
                    float v = p == 0 ? note : ps.type == SigType::Gate ? (o + i < gateOff ? 1.0f : 0.0f) : 0.0f;
                    if (extra && p > 0) v += extra ((int) p, o + i);
                    ib[p * 2][(size_t) i] = ib[p * 2 + 1][(size_t) i] = v;
                }
            }
            Ctx c; c.n = 64; c.sr = sr; c.voice = 0; c.gi = &gi; c.perVoice = true;
            n->process (c, ip.data(), op.data());
            y.insert (y.end(), ob[0].begin(), ob[0].end());
        }
        return y;
    }
};
static double amp (const std::vector<float>& y, double f, int a, int b)
{
    double c = 0, s = 0;
    for (int i = a; i < b; ++i) { const double w = 2.0 * M_PI * f * i / SR; c += y[(size_t) i] * std::cos (w); s += y[(size_t) i] * std::sin (w); }
    return 2.0 * std::sqrt (c * c + s * s) / (b - a);
}
// share of the power (DC removed) that sits on harmonics of f, over exactly 1 s (integer f: exact bins)
static double harmonicDb (const std::vector<float>& y, double f, int from)
{
    double mean = 0, tot = 0, h = 0;
    for (int i = from; i < from + 48000; ++i) mean += y[(size_t) i];
    mean /= 48000;
    for (int i = from; i < from + 48000; ++i) tot += (y[(size_t) i] - mean) * (y[(size_t) i] - mean);
    tot /= 48000;
    for (int k = 1; k * f < 24000; ++k) { const double a = amp (y, k * f, from, from + 48000); h += 0.5 * a * a; }
    const double rest = std::max (1e-30, tot - h);
    return 10.0 * std::log10 (rest / std::max (1e-30, tot));        // inharmonic power vs total (dB, lower = cleaner)
}
// the frequency of the strongest component within +-6 % of f (fine search)
static double peakNear (const std::vector<float>& y, double f, int from, int len)
{
    double best = 0, bf = f;
    for (double g = f * 0.94; g < f * 1.06; g += f * 0.0005) { const double a = amp (y, g, from, from + len); if (a > best) { best = a; bf = g; } }
    for (double g = bf - f * 0.0005; g < bf + f * 0.0005; g += f * 0.00002) { const double a = amp (y, g, from, from + len); if (a > best) { best = a; bf = g; } }
    return bf;
}
static double ampHann (const std::vector<float>& y, double f, int a, int b)
{
    double c = 0, s = 0, wsum = 0;
    for (int i = a; i < b; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * M_PI * (i - a) / (b - a)), ph = 2.0 * M_PI * f * i / SR;
        c += w * y[(size_t) i] * std::cos (ph); s += w * y[(size_t) i] * std::sin (ph); wsum += w;
    }
    return 2.0 * std::sqrt (c * c + s * s) / wsum;
}
static double rms (const std::vector<float>& y, int a, int b) { double s = 0; for (int i = a; i < b; ++i) s += (double) y[(size_t) i] * y[(size_t) i]; return std::sqrt (s / (b - a)); }
static bool finiteBounded (const std::vector<float>& y, float lim) { for (float v : y) if (! std::isfinite (v) || std::abs (v) > lim) return false; return true; }
static double hz (float note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

int main()
{
    const char* ids[7] = { "phase_shaper", "feedback_fm", "loop_osc", "chaos_osc", "wave_terrain", "scanned", "pulsar" };
    std::printf ("[registry]\n");
    {
        int ok = 0;
        for (auto id : ids)
        {
            auto* t = Registry::get().find (id);
            if (! t) continue;
            bool uni = false, fmp = false;
            for (auto& p : t->spec.params) uni |= p.name == "Uni Voices";
            for (auto& i : t->spec.ins) fmp |= i.name == "FM";
            ok += t->spec.cat == Category::Osc && uni && fmp;
        }
        CHECK (ok == 7, "7 oscillators registered, each with unison / drift and an FM input (%d)", ok);
    }

    std::printf ("[pitch: exact oscillators are periodic at the note (power off the harmonics)]\n");
    {
        struct Case { const char* id; std::function<void (Osc&)> set; const char* name; double limit; };
        std::vector<Case> cs = {          // oscillators whose pitch is exact by construction
            { "phase_shaper", [] (Osc&) {}, "Phase Shaper", -60 },
            { "phase_shaper", [] (Osc& o) { o.set (4, 0.15f).set (5, 5.3f).set (6, 2); }, "Phase Shaper D .15 V 5.3 (4x)", -50 },
            { "feedback_fm", [] (Osc& o) { o.set (4, 0.8f); }, "Feedback FM saw", -60 },
            { "feedback_fm", [] (Osc& o) { o.set (4, 0.8f).set (5, 1).set (7, 3).set (6, 3); }, "Feedback FM square + op2", -50 },
            { "chaos_osc", [] (Osc& o) { o.set (4, 4).set (5, 0.0f); }, "Chaos Duffing (locked)", -60 },
            { "wave_terrain", [] (Osc&) {}, "Wave Terrain Egg Crate", -60 },
            { "wave_terrain", [] (Osc& o) { o.set (4, 3).set (10, 5); }, "Wave Terrain Spiral", -60 },
            { "wave_terrain", [] (Osc& o) { o.set (4, 5).set (5, 0.9f).set (6, 0).set (7, 0); }, "Wave Terrain Chebyshev", -60 },
            { "pulsar", [] (Osc&) {}, "Pulsar", -60 },
            { "pulsar", [] (Osc& o) { o.set (8, 2).set (10, 0.5f).set (7, 3); }, "Pulsar Expodec 2 formants", -60 },
        };
        for (auto& k : cs)
            for (float note : { 45.0f, 57.0f, 69.0f })
            {
                Osc o (k.id); k.set (o);
                auto y = o.play (note, 96000);
                const double d = harmonicDb (y, hz (note), 48000);
                CHECK (d < k.limit && finiteBounded (y, 1.5f), "%-32s note %2.0f: %6.1f dB off the harmonics", k.name, note, d);
            }
    }

    std::printf ("[anti-aliasing: oversampling at a high note (1760 Hz)]\n");
    {
        auto alias = [] (const char* id, std::function<void (Osc&)> set, int q, int qParam)
        {
            Osc o (id); set (o); o.set (qParam, (float) q);
            auto y = o.play (93, 96000);
            return harmonicDb (y, 1760, 48000);
        };
        const double f1 = alias ("feedback_fm", [] (Osc& o) { o.set (4, 1.0f); }, 0, 9), f4 = alias ("feedback_fm", [] (Osc& o) { o.set (4, 1.0f); }, 2, 9);
        CHECK (f1 < -55 && f4 < -55, "Feedback FM bright saw (feedback 1.0) at 1760 Hz: clean at 1x and 4x (%.1f / %.1f dB)", f1, f4);
        const double g1 = alias ("feedback_fm", [] (Osc& o) { o.set (4, 1.0f).set (5, 1).set (7, 4).set (6, 5); }, 0, 9),
                     g4 = alias ("feedback_fm", [] (Osc& o) { o.set (4, 1.0f).set (5, 1).set (7, 4).set (6, 5); }, 2, 9);
        CHECK (g1 - g4 > 10, "Feedback FM square + op2 (ratio 5, index 4): 1x %.1f dB -> 4x %.1f dB aliasing", g1, g4);
        const double v1 = alias ("phase_shaper", [] (Osc& o) { o.set (4, 0.1f).set (5, 6); }, 0, 6), v4 = alias ("phase_shaper", [] (Osc& o) { o.set (4, 0.1f).set (5, 6); }, 2, 6);
        CHECK (v1 - v4 > 15, "Phase Shaper (D .1, V 6): 1x %.1f dB -> 4x %.1f dB aliasing", v1, v4);
        const double p1 = alias ("pulsar", [] (Osc& o) { o.set (4, 6000); }, 0, 12), p4 = alias ("pulsar", [] (Osc& o) { o.set (4, 6000); }, 2, 12);
        CHECK (p4 < -70 && p1 - p4 > 10, "Pulsar (6 kHz formant): 1x %.1f dB -> 4x %.1f dB aliasing", p1, p4);
        Osc s ("scanned"); s.set (4, 3);
        auto y = s.play (100, 96000);
        const double f0 = 440.0 * std::exp2 (31.0 / 12.0), ref = ampHann (y, f0, 48000, 96000);
        double worstMid = 0; for (int k = 0; (k + 1.5) * f0 < 23500; ++k) worstMid = std::max (worstMid, ampHann (y, (k + 0.5) * f0, 48000, 96000));
        CHECK (20 * std::log10 (worstMid / ref + 1e-12) < -80, "Scanned Square at 2637 Hz: nothing between the harmonics, no aliases (%.1f dB)", 20 * std::log10 (worstMid / ref + 1e-12));
    }

    std::printf ("[Loop Osc]\n");
    {
        bool ok = true; double worst = 0;
        for (float note : { 33.0f, 45.0f, 57.0f, 69.0f, 81.0f, 93.0f })
            for (int variant = 0; variant < 3; ++variant)
            {
                Osc o ("loop_osc"); o.set (4, 3);
                if (variant == 1) o.set (6, 0.8f);                       // heavy damping (big phase delay to compensate)
                if (variant == 2) o.set (7, 0.6f).set (6, 0.5f);         // dispersion
                auto y = o.play (note, 72000);
                const double f = peakNear (y, hz (note), 24000, 48000);
                const double cents = 1200.0 * std::log2 (f / hz (note));
                worst = std::max (worst, std::abs (cents));
                ok &= std::abs (cents) < (variant == 0 ? 3.0 : 8.0);
            }
        CHECK (ok, "Self: in tune from 55 Hz to 1.76 kHz, also heavily damped / dispersed (worst %.2f cents)", worst);
        Osc a ("loop_osc"); a.set (5, 0.5f); Osc b ("loop_osc"); b.set (5, 8.0f);
        auto ya = a.play (57, 96000), yb = b.play (57, 96000);
        CHECK (rms (ya, 0, 4800) > 0.05 && rms (yb, 48000, 52800) > 20 * rms (ya, 48000, 52800), "Pluck: rings, Decay sets the ring time (1 s later: %.4f vs %.4f)", rms (yb, 48000, 52800), rms (ya, 48000, 52800));
        double bw = 0;
        for (float note : { 33.0f, 45.0f, 57.0f, 69.0f, 81.0f })
        {
            Osc b2 ("loop_osc"); b2.set (4, 1);
            auto yb = b2.play (note, 72000);
            const double f = hz (note);
            double best = 0, bf = f; for (int k = 1; k <= 4; ++k) { const double g = peakNear (yb, k * f, 24000, 48000); const double a = amp (yb, g, 24000, 72000); if (a > best) { best = a; bf = g / k; } }
            bw = std::max (bw, std::abs (1200.0 * std::log2 (bf / f)));
        }
        CHECK (bw < 5.0, "Bow (two-line bowed string): harmonic and in tune at notes 33-81 (worst %.2f cents)", bw);
        Osc w ("loop_osc"); w.set (4, 1);
        auto yw = w.play (57, 144000, 72000);
        CHECK (rms (yw, 48000, 72000) > 0.1 && rms (yw, 130000, 144000) < 0.1 * rms (yw, 48000, 72000), "Bow: sustains while the gate is held (%.3f), dies after (%.4f)", rms (yw, 48000, 72000), rms (yw, 130000, 144000));
        Osc br ("loop_osc"); br.set (4, 2);
        auto yb2 = br.play (57, 96000);
        const double fb2 = peakNear (yb2, 220, 48000, 48000);
        CHECK (rms (yb2, 48000, 96000) > 0.03 && std::abs (1200 * std::log2 (fb2 / 220)) < 10, "Breath: a noise-blown tone at the note (%.1f Hz, level %.3f)", fb2, rms (yb2, 48000, 96000));
        Osc e ("loop_osc"); e.set (4, 0).set (9, 0.0f);
        auto ye = e.play (57, 48000, 1 << 30, [] (int p, int i) { return p == 3 && i < 200 ? 0.5f : 0.0f; });
        CHECK (rms (ye, 2400, 12000) > 0.005, "Exciter input plucks the loop");
    }

    std::printf ("[Chaos Osc]\n");
    {
        struct T { int sys, out; float chaos; double tol; const char* name; };
        for (const T& t : { T { 0, 0, 0.0f, 1.0, "Van der Pol" }, T { 0, 0, 1.0f, 1.5, "Van der Pol mu 6" }, T { 1, 0, 0.0f, 1.0, "Rossler" },
                            T { 3, 0, 0.0f, 1.0, "Chua" }, T { 4, 0, 0.0f, 0.2, "Duffing" }, T { 2, 2, 0.3f, 3.0, "Lorenz (Z)" } })
        {
            double worst = 0;
            for (float note : { 33.0f, 45.0f, 57.0f, 69.0f })
            {
                Osc o ("chaos_osc"); o.set (4, (float) t.sys).set (5, t.chaos).set (7, (float) t.out);
                auto y = o.play (note, 96000);
                const double f = peakNear (y, hz (note), 48000, 48000);
                worst = std::max (worst, 100.0 * std::abs (f / hz (note) - 1.0));
            }
            CHECK (worst < t.tol, "%-18s follows the note within %.2f %% (want < %.1f %%)", t.name, worst, t.tol);
        }
        bool ok = true; int bad = -1;
        for (int sys = 0; sys < 5 && ok; ++sys)
            for (int k = 0; k <= 10 && ok; ++k)
                for (float note : { 24.0f, 60.0f, 96.0f })
                    for (int out = 0; out < 3; ++out)
                    {
                        Osc o ("chaos_osc"); o.set (4, (float) sys).set (5, k / 10.0f).set (6, (k % 3) / 2.0f).set (7, (float) out);
                        auto y = o.play (note, 24000);
                        if (! finiteBounded (y, 1.5f)) { ok = false; bad = sys * 1000 + k * 10 + out; }
                    }
        CHECK (ok, "5 systems x 11 chaos settings x 3 outputs x 3 notes: finite and bounded (first bad %d)", bad);
        Osc a ("chaos_osc"); a.set (4, 2).set (5, 0.5f);
        auto ya = a.play (57, 48000), yb = a.play (57, 48000);
        CHECK (ya != yb, "two notes of the Lorenz system start from slightly different points (never identical)");
    }

    std::printf ("[Wave Terrain / Scanned / Pulsar]\n");
    {
        Osc r0 ("wave_terrain"), r1 ("wave_terrain");
        r0.set (6, 0).set (7, 0).set (4, 0); r1.set (6, 0).set (7, 0).set (4, 0).set (9, 0.3f);
        auto a = r0.play (57, 96000), b = r1.play (57, 96000);
        double md = 0; for (int k = 1; k < 20; ++k) md = std::max (md, std::abs (amp (a, 220.0 * k, 48000, 96000) - amp (b, 220.0 * k, 48000, 96000)));
        CHECK (md < 1e-3, "Ripple around the centre: rotating a circular orbit leaves the spectrum unchanged (%.1e)", md);
        Osc t1 ("wave_terrain"), t2 ("wave_terrain"); t2.set (5, 0.9f);
        auto ya = t1.play (57, 96000), yb = t2.play (57, 96000);
        double ha = 0, hb = 0; for (int k = 4; k < 40; ++k) { ha += amp (ya, 220.0 * k, 48000, 96000); hb += amp (yb, 220.0 * k, 48000, 96000); }
        CHECK (hb > 1.5 * ha, "Radius brightens (upper harmonics x%.1f)", hb / std::max (1e-9, ha));

        Osc s ("scanned"); s.set (4, 2).set (5, 0.6f);
        auto y = s.play (57, 96000);
        double change = 0; for (int k = 1; k < 10; ++k) change += std::abs (amp (y, 220.0 * k, 0, 4800) - amp (y, 220.0 * k, 72000, 76800));
        CHECK (change > 0.05, "Scanned: the timbre moves as the ring vibrates (spectral change %.3f)", change);
        Osc s3 ("scanned"); s3.set (4, 3).set (11, 3);
        auto y3 = s3.play (57, 48000);
        double hi = 0; for (int k = 4; k < 30; ++k) hi += ampHann (y3, 220.0 * k, 4800, 28800);
        CHECK (hi < 1e-4, "Scanned: Harmonics 3 keeps only 3 partials (above: %.1e)", hi);

        auto formantPeak = [] (float note)
        {
            Osc p ("pulsar"); p.set (4, 1500).set (7, 2);
            auto y = p.play (note, 96000);
            double best = 0, bf = 0; const double f = hz (note);
            for (int k = 1; k * f < 6000; ++k) { const double a = amp (y, k * f, 48000, 96000); if (a > best) { best = a; bf = k * f; } }
            return bf;
        };
        const double fa = formantPeak (45), fb = formantPeak (52);
        CHECK (std::abs (fa - 1500) < 110 && std::abs (fb - 1500) < 165, "Pulsar: the 1.5 kHz formant stays put while the pitch moves (%.0f / %.0f Hz)", fa, fb);
        Osc m1 ("pulsar"); m1.set (11, 1.0f);
        auto ym = m1.play (57, 48000);
        Osc m5 ("pulsar"); m5.set (11, 0.5f);
        Osc m0 ("pulsar");
        const double e5 = rms (m5.play (57, 96000), 0, 96000), e0 = rms (m0.play (57, 96000), 0, 96000);
        CHECK (rms (ym, 1000, 48000) < 1e-6 && std::abs (e5 * e5 / (e0 * e0) - 0.5) < 0.1, "Pulsar Mask: 1 = silent, 0.5 = about half the pulses (%.2f of the energy)", e5 * e5 / (e0 * e0));
    }

    std::printf ("[engine: notes, unison]\n");
    {
        bool ok = true; std::string bad;
        for (auto id : ids)
        {
            bool fin = true;
            Engine e; e.prepare (SR, 256); Patch p;
            const int o = p.add (id, 0, 0)->id, out = p.add ("audio_out", 100, 0)->id;
            p.connect (o, 0, out, 0);
            auto* n = p.find (o)->node.get();
            for (int i = 0; i < n->numParams(); ++i) { if (n->spec.params[(size_t) i].name == "Uni Voices") n->setParam (i, 5); if (n->spec.params[(size_t) i].name == "Uni Spread") n->setParam (i, 1); }
            e.rebuild (p);
            std::vector<float> l (256), r (256), z (256); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            double el = 0, side = 0;
            for (int b = 0; b < 100; ++b)
            {
                MidiEv ev; ev.pos = 0; ev.status = 0x90; ev.d1 = 60; ev.d2 = 100;
                e.process (oo, 2, in, 2, in, 2, 256, b == 2 ? &ev : nullptr, b == 2 ? 1 : 0);
                for (int i = 0; i < 256; ++i) { if (! std::isfinite (l[(size_t) i]) || ! std::isfinite (r[(size_t) i])) fin = false; el += l[(size_t) i] * l[(size_t) i]; side += (l[(size_t) i] - r[(size_t) i]) * (l[(size_t) i] - r[(size_t) i]); }
            }
            if (! fin || el < 1e-3 || side < 1e-5 * el) { ok = false; bad += std::string (id) + " "; }
        }
        CHECK (ok, "all 7 play from MIDI in the engine with 5 unison voices, spread in stereo %s", bad.c_str());
    }

    std::printf ("[fuzz: random knobs, FM noise, 4 sample rates]\n");
    {
        std::mt19937 rng (24);
        std::uniform_real_distribution<float> u (0, 1);
        const float rates[4] = { 44100, 48000, 96000, 192000 };
        bool ok = true; std::string bad; float worst = 0;
        for (int it = 0; it < 140 && ok; ++it)
        {
            Osc o (ids[it % 7], rates[(it / 7) % 4]);
            for (int blk = 0; blk < 30 && ok; ++blk)
            {
                for (int k = 0; k < 4; ++k) { const int pi = (int) (u (rng) * o.n->numParams()) % o.n->numParams(); const auto& ps = o.n->spec.params[(size_t) pi];
                                              if (ps.name.rfind ("Uni", 0) == 0) continue; o.n->setParam (pi, ps.minV + (ps.maxV - ps.minV) * u (rng)); }
                o.n->updateSmoothing (0.3f);
                const float note = 10.0f + 110.0f * u (rng);
                auto y = o.play (note, 256, blk % 5 == 4 ? 0 : 1 << 30, [&] (int, int i) { return std::sin (i * 0.37f) * 2.0f; });
                if (! finiteBounded (y, 20.0f))
                {
                    ok = false; bad = ids[it % 7];
                    for (float v : y) worst = std::isfinite (v) ? std::max (worst, std::abs (v)) : 1e30f;
                    bad += " (peak " + std::to_string (worst) + ", note " + std::to_string (note) + ", block " + std::to_string (blk) + ")";
                }
            }
        }
        CHECK (ok, "140 oscillators x 30 blocks of random settings, notes 10-120 and wild FM / PM stay finite %s", bad.c_str());
    }

    std::printf ("[cpu, one voice]\n");
    for (auto id : ids)
    {
        Osc o (id);
        const auto t0 = std::chrono::steady_clock::now();
        o.play (57, 48000 * 3);
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 3.0;
        std::printf ("        %-14s %.3f %% of one core\n", id, s * 100);
    }

    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
