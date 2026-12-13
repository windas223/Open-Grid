// v29.14 engine-wide anti-aliasing / filters / shimmer: measurements and checks
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
#include <string>
#include <algorithm>
#include <chrono>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
static void check (bool ok, const std::string& what) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str()); fails += ! ok; }
static void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) { const auto w = std::polar (1.0, -2 * M_PI / (double) len); for (size_t i = 0; i < n; i += len) { std::complex<double> wn = 1; for (size_t j = 0; j < len / 2; ++j) { auto u = a[i + j], v = a[i + j + len / 2] * wn; a[i + j] = u + v; a[i + j + len / 2] = u - v; wn *= w; } } }
}
// energy away from the harmonics of f0 (+-25 Hz) relative to energy on them (dB)
static double aliasDb (const std::vector<float>& y, double f0)
{
    const int N = 32768; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[y.size() - N + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    fft (b); double h = 0, a = 0;
    for (int k = 2; k < N / 2; ++k) { const double f = k * SR / N, m = std::fmod (f / f0, 1.0), d = std::min (m, 1 - m) * f0; (d < 25 ? h : a) += std::norm (b[(size_t) k]); }
    return 10 * std::log10 (a / h);
}
struct Rig
{
    Engine e; Patch p;
    Rig() { e.prepare (SR, 256); }
    Node* node (int id) { return p.find (id)->node.get(); }
    void set (int id, const std::string& name, float v) { auto* n = node (id); for (int i = 0; i < n->numParams(); ++i) if (n->spec.params[(size_t) i].name == name) { n->setParam (i, v); return; } std::printf ("(no param %s)\n", name.c_str()); }
    std::vector<float> run (int note, float secs)
    {
        e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f), y; float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        for (int b = 0; b < (int) (secs * SR / 256); ++b) { MidiEv ev { 0, 0x90, (uint8_t) note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
        return y;
    }
};

static void syncTest()
{
    for (const char* leader : { "sine", "saw" })
    {
        std::printf ("SYNC (%s leader 1046.5 Hz = C6, follower +16 st) alias/signal\n", leader);
        for (const char* wave : { "saw", "pulse", "triangle" })
        {
            double res[4];
            for (int m = 0; m < 4; ++m)
            {
                Rig r;
                const int lead = r.p.add (leader, 0, 0)->id, fol = r.p.add (wave, 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
                r.p.connect (lead, 0, fol, 2); r.p.connect (fol, 0, out, 0);
                r.set (fol, "Tune", 16.0f); r.set (fol, "Sync Mode", (float) m);
                const auto y = r.run (84, 1.5f);
                res[m] = aliasDb (y, m == 2 ? 1046.5 / 2 : 1046.5);
            }
            std::printf ("  %-8s Edge %6.1f   Spectral Hard %6.1f   Mirrored %6.1f   Pulsar %6.1f dB\n", wave, res[0], res[1], res[2], res[3]);
            if (std::string (leader) == "sine")
                check (res[1] < -60.0 && res[2] < -60.0 && res[3] < -60.0 && res[1] < res[0] - 20.0, std::string (wave) + ": spectral modes below -60 dB, >= 20 dB under edge sync");
            else
                check (res[1] < res[0] - 15.0 && res[2] < res[0] - 15.0 && res[3] < res[0] - 15.0, std::string (wave) + ": spectral modes >= 15 dB under edge sync (leader edge jitter included)");
        }
    }
}

static void adaaTest()
{
    std::printf ("ADAA (sine 3520 Hz through the shaper, drive +18 dB) alias/signal, and CPU per mode\n");
    struct Case { const char* id; int type; float bias; const char* name; };
    const Case cases[] = { { "distortion", 0, 0, "Tanh" }, { "distortion", 5, 0, "Hard Clip" }, { "distortion", 4, 0, "Sine Fold" }, { "distortion", 6, 0, "Tri Fold" },
                           { "distortion", 2, 0.3f, "Tube (bias)" }, { "distortion", 21, 0, "Digital Steps" }, { "wavefolder", -1, 0, "Wavefolder" } };
    for (const auto& cs : cases)
    {
        double res[4], cpu[4];
        for (int q = 0; q < 4; ++q)
        {
            Rig r;
            const int osc = r.p.add ("sine", 0, 0)->id, sh = r.p.add (cs.id, 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
            r.p.connect (osc, 0, sh, 0); r.p.connect (sh, 0, out, 0);
            r.set (osc, "Level", 0.9f);
            if (cs.type >= 0) { r.set (sh, "Type", (float) cs.type); r.set (sh, "Drive", 18.0f); r.set (sh, "Bias", cs.bias); r.set (sh, "Output", 0.0f); }
            else r.set (sh, "Folds", 0.6f);
            r.set (sh, "Quality", (float) q);
            const auto t0 = std::chrono::steady_clock::now();
            const auto y = r.run (105, 1.5f);                // A7 = 3520 Hz
            cpu[q] = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 1.5 * 100.0;
            res[q] = aliasDb (y, 3520.0);
        }
        std::printf ("  %-14s Normal %6.1f   ADAA %6.1f   HQ 2x %6.1f   Ultra 8x %6.1f dB   (CPU %% of real time: %.2f / %.2f / %.2f / %.2f)\n",
                     cs.name, res[0], res[3], res[1], res[2], cpu[0], cpu[3], cpu[1], cpu[2]);
        check (res[3] < res[0] - 6.0, std::string (cs.name) + ": ADAA at 1x at least 6 dB cleaner than plain 1x");
    }
}

static void filterStress (bool report)
{
    std::printf ("FILTER STRESS (noise in, resonance max, cutoff FM by a 3.1 kHz sine at full depth, 2 s; then 1 s without FM)\n");
    const char* ids[] = { "svf", "ladder", "analog_filter", "biquad", "allpass", "comb", "formant", "onepole", "eq_band", "lp_eq", "tilt_eq", "dyn_eq" };
    int bad = 0, total = 0;
    for (const char* id : ids)
    {
        Rig probe; const int pid = probe.p.add (id, 0, 0)->id; Node* pn = probe.node (pid);
        int typeParam = -1, resParam = -1, cutParam = -1, cutPin = -1;
        for (int i = 0; i < pn->numParams(); ++i)
        {
            const auto& n = pn->spec.params[(size_t) i].name;
            if ((n == "Type" || n == "Mode" || n == "Model") && pn->spec.params[(size_t) i].isChoice()) typeParam = i;
            if (n.find ("Res") != std::string::npos || n == "Q" || n == "Feedback") resParam = i;
            if (cutParam < 0 && (n.find ("Cutoff") != std::string::npos || n == "Freq" || n == "Frequency")) cutParam = i;
        }
        for (int k = 0; k < (int) pn->spec.ins.size(); ++k) if (pn->spec.ins[(size_t) k].param == cutParam && cutParam >= 0) cutPin = k;
        // the audio-rate FM input (filters with addFilterFM) is the real worst case: use it at full depth when present
        int fmPin = -1, fmAmt = -1, fmMode = -1;
        for (int k = 0; k < (int) pn->spec.ins.size(); ++k) if (pn->spec.ins[(size_t) k].name == "FM") fmPin = k;
        for (int i = 0; i < pn->numParams(); ++i) { if (pn->spec.params[(size_t) i].name == "FM Amt") fmAmt = i; if (pn->spec.params[(size_t) i].name == "FM Mode") fmMode = i; }
        if (fmPin >= 0) cutPin = fmPin;
        const int nTypes = typeParam >= 0 ? (int) pn->spec.params[(size_t) typeParam].choices.size() : 1;
        for (int t = 0; t < nTypes; ++t)
        {
            Rig r;
            const int noise = r.p.add ("noise", 0, 0)->id, f = r.p.add (id, 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
            r.p.connect (noise, 0, f, 0); r.p.connect (f, 0, out, 0);
            int lfo = -1;
            if (cutPin >= 0) { lfo = r.p.add ("sine", 0, 100)->id; r.p.connect (lfo, 0, f, cutPin); r.set (lfo, "Level", 1.0f); r.set (lfo, "Tune", 24.0f); }
            Node* fn = r.node (f);
            if (typeParam >= 0) fn->setParam (typeParam, (float) t);
            if (resParam >= 0) fn->setParam (resParam, fn->spec.params[(size_t) resParam].maxV);
            if (cutPin >= 0 && cutPin != fmPin) fn->setInAmount (cutPin, 1.0f);
            if (fmPin >= 0 && fmAmt >= 0) { fn->setParam (fmAmt, fn->spec.params[(size_t) fmAmt].maxV); if (fmMode >= 0) fn->setParam (fmMode, 1.0f); }
            auto y = r.run (84, 2.0f);
            double pk = 0; bool finite = true; for (float v : y) { if (! std::isfinite (v)) finite = false; pk = std::max (pk, (double) std::abs (v)); }
            // the modulation stops: does the filter come back?
            if (lfo >= 0) r.set (lfo, "Level", 0.0f);
            auto z = r.run (84, 1.0f);
            if (report && t == 0 && lfo >= 0)
            {   // how much does the FM change the output (relative difference of the band 2-8 kHz)?
                Rig r2; const int n2 = r2.p.add ("noise", 0, 0)->id, f2 = r2.p.add (id, 100, 0)->id, o2 = r2.p.add ("audio_out", 200, 0)->id;
                r2.p.connect (n2, 0, f2, 0); r2.p.connect (f2, 0, o2, 0);
                if (typeParam >= 0) r2.node (f2)->setParam (typeParam, 0.0f);
                if (fmPin >= 0 && fmAmt >= 0) r2.node (f2)->setParam (fmAmt, 0.0f);
                if (resParam >= 0) r2.node (f2)->setParam (resParam, r2.node (f2)->spec.params[(size_t) resParam].maxV);
                auto y2 = r2.run (84, 2.0f);
                double e1 = 0, e2 = 0; for (size_t i = y.size() / 2; i < y.size(); ++i) { e1 += (double) y[i] * y[i]; e2 += (double) y2[i] * y2[i]; }
                std::printf ("    %s: output power with FM / without: %+.1f dB (cutoff pin %d, param %d)\n", id, 10 * std::log10 ((e1 + 1e-20) / (e2 + 1e-20)), cutPin, cutParam);
            }
            double pk2 = 0; for (size_t i = z.size() / 2; i < z.size(); ++i) { if (! std::isfinite (z[i])) finite = false; pk2 = std::max (pk2, (double) std::abs (z[i])); }
            const bool ok = finite && pk < 100.0 && pk2 < 100.0;
            ++total; bad += ! ok;
            if (report || ! ok) std::printf ("  %-14s type %2d: %s peak %.1f dB, after %.1f dB\n", id, t, ok ? "ok  " : "BAD ", 20 * std::log10 (pk + 1e-12), 20 * std::log10 (pk2 + 1e-12));
        }
    }
    std::printf ("  %d of %d filter modes stayed bounded\n", total - bad, total);
    check (bad == 0, "every filter mode bounded under audio-rate cutoff FM at maximum resonance");
}

static double bandDb (const std::vector<float>& y, size_t from, double f)
{
    const int N = 16384; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[from + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    fft (b); double e = 0; for (int k = 0; k < N / 2; ++k) { const double fk = k * SR / N; if (std::abs (fk - f) < 25) e += std::norm (b[(size_t) k]); }
    return 10 * std::log10 (e + 1e-20);
}
static void shimmerTest()
{
    std::printf ("SHIMMER (440 Hz burst 0.3 s into the reverb, 100 %% wet, decay 6 s)\n");
    double r[2][4];
    for (int sh = 0; sh < 2; ++sh)
    {
        Rig rg;
        const int osc = rg.p.add ("sine", 0, 0)->id, rv = rg.p.add ("reverb", 100, 0)->id, out = rg.p.add ("audio_out", 200, 0)->id;
        rg.p.connect (osc, 0, rv, 0); rg.p.connect (rv, 0, out, 0);
        rg.set (rv, "Mix", 1.0f); rg.set (rv, "Decay", 6.0f); rg.set (rv, "Shimmer", sh ? 0.7f : 0.0f);
        auto y = rg.run (69, 0.3f);                       // A4 burst
        rg.set (osc, "Level", 0.0f);
        auto t = rg.run (69, 4.0f);
        y.insert (y.end(), t.begin(), t.end());
        const size_t a = (size_t) (1.5 * SR), b = (size_t) (3.5 * SR);
        r[sh][0] = bandDb (y, a, 440); r[sh][1] = bandDb (y, a, 880); r[sh][2] = bandDb (y, a, 1760);
        double e1 = 0, e2 = 0; for (size_t i = a; i < a + 16384; ++i) e1 += (double) y[i] * y[i]; for (size_t i = b; i < b + 16384; ++i) e2 += (double) y[i] * y[i];
        r[sh][3] = 10 * std::log10 ((e2 + 1e-20) / (e1 + 1e-20));
        bool fin = true; for (float v : y) if (! std::isfinite (v)) fin = false;
        std::printf ("  shimmer %.1f: tail at 1.5 s  440 Hz %.1f  880 Hz %.1f  1760 Hz %.1f dB;  level 1.5 s -> 3.5 s %+.1f dB%s\n", sh ? 0.7 : 0.0, r[sh][0], r[sh][1], r[sh][2], r[sh][3], fin ? "" : "  NOT FINITE");
        check (fin && r[sh][3] < -3.0, std::string ("shimmer ") + (sh ? "0.7" : "0") + ": the tail stays finite and decays");
    }
    // worst case: shimmer 1, decay 30 s, every interval: the tail must not grow
    for (int iv = -1; iv < 5; ++iv)
    {
        Rig rg;
        const int nz = rg.p.add ("noise", 0, 0)->id, rv = rg.p.add ("reverb", 100, 0)->id, out = rg.p.add ("audio_out", 200, 0)->id;
        rg.p.connect (nz, 0, rv, 0); rg.p.connect (rv, 0, out, 0);
        rg.set (rv, "Mix", 1.0f); rg.set (rv, "Decay", 30.0f); rg.set (rv, "Shimmer", iv < 0 ? 0.0f : 1.0f); rg.set (rv, "Shimmer Pitch", (float) std::max (0, iv)); rg.set (rv, "Low Cut", 10.0f);
        auto y = rg.run (69, 0.5f);
        rg.set (nz, "Level", 0.0f);
        auto t = rg.run (69, 20.0f);
        double e[8] = {}; bool fin = true;
        for (int q = 0; q < 8; ++q) for (size_t i = (size_t) ((0.1 + q * 0.5) * SR); i < (size_t) ((0.3 + q * 0.5) * SR); ++i) { if (! std::isfinite (t[i])) fin = false; e[q] += (double) t[i] * t[i]; }
        std::printf ("  worst case interval %d: level every 0.5 s:", iv); for (double v : e) std::printf (" %.1f", 10 * std::log10 (v + 1e-30)); std::printf (" dB\n");
        // a shimmer tail blooms (energy reappears at new octaves), but it may never get louder than when the input stopped
        bool grows = false; for (int q = 1; q < 8; ++q) if (e[q] > e[0]) grows = true;
        check (fin && ! grows, "shimmer 1 + decay 30 s, interval " + std::to_string (iv) + ": the tail never exceeds its level when the input stops");
    }
    check (r[1][1] - r[1][0] > r[0][1] - r[0][0] + 10.0 && r[1][2] - r[1][0] > r[0][2] - r[0][0] + 10.0, "shimmer moves tail energy up to the octaves (880 / 1760 Hz relative to 440 Hz, +10 dB or more)");
}

// energy away from the FM lines fc + k fm (k any integer, |f| folded at 0) relative to energy on them (dB)
static double fmAliasDb (const std::vector<float>& y, double fc, double fmod)
{
    const int N = 32768; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[y.size() - N + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    fft (b); double h = 0, a = 0;
    for (int k = 2; k < N / 2; ++k)
    {
        const double f = k * SR / N;
        double best = 1e9; for (int q = -60; q <= 60; ++q) best = std::min (best, std::abs (f - std::abs (fc + q * fmod)));
        (best < 12 ? h : a) += std::norm (b[(size_t) k]);
    }
    return 10 * std::log10 (a / h);
}
static void fmTest()
{
    std::printf ("FM (modulator ratio 3.17 into the carrier's PM input; PM index in cycles)\n");
    for (auto [index, note] : { std::pair<float,int> { 0.2f, 81 }, { 0.6f, 81 }, { 0.2f, 93 }, { 0.6f, 93 }, { 2.0f, 93 } })
    {
        const double fc = 440.0 * std::exp2 ((note - 69) / 12.0);
        double res[2];
        for (int aa = 0; aa < 2; ++aa)
        {
            Rig r;
            const int mod = r.p.add ("fm_op", 0, 0)->id, car = r.p.add ("fm_op", 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
            r.p.connect (mod, 0, car, 1); r.p.connect (car, 0, out, 0);
            r.set (mod, "Ratio", 3.17f); r.set (mod, "Level", 1.0f);
            r.set (car, "PM Index", index); r.set (car, "Anti-alias", (float) aa);
            const auto y = r.run (note, 1.0f);
            res[aa] = fmAliasDb (y, fc, fc * 3.17);
        }
        std::printf ("  FM Operator, carrier %.0f Hz, index %.1f: alias/signal Off %.1f dB, ADAA %.1f dB\n", fc, index, res[0], res[1]);
        if (index < 1.0f && res[0] > -55.0) check (res[1] < res[0] - 6.0, "FM Operator " + std::to_string ((int) fc) + " Hz index " + std::to_string (index).substr (0, 3) + ": ADAA at least 6 dB cleaner");
    }
    {
        double res[2];
        for (int aa = 0; aa < 2; ++aa)
        {
            Rig r;
            const int mod = r.p.add ("sine", 0, 0)->id, car = r.p.add ("sine", 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
            r.p.connect (mod, 0, car, 1); r.p.connect (car, 0, out, 0);
            r.set (mod, "Tune", 19.97f); r.set (mod, "Level", 1.0f); r.set (car, "PM Anti-alias", (float) aa);
            r.p.find (car)->node->setInAmount (1, 1.0f);
            const auto y = r.run (93, 1.0f);
            res[aa] = fmAliasDb (y, 1760.0, 1760.0 * std::exp2 (19.97 / 12.0));
        }
        std::printf ("  Sine PM input: alias/signal Off %.1f dB, ADAA %.1f dB\n", res[0], res[1]);
        check (res[1] < res[0] - 6.0, "Sine PM input: ADAA at least 6 dB cleaner");
    }
}

static void peaks (const std::vector<float>& y)
{
    const int N = 32768; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[y.size() - N + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    fft (b); std::vector<std::pair<double,int>> v; for (int k = 2; k < N / 2; ++k) v.push_back ({ std::norm (b[(size_t) k]), k });
    std::sort (v.rbegin(), v.rend()); for (int i = 0; i < 6; ++i) std::printf (" %.1fHz(%.0fdB)", v[(size_t) i].second * SR / N, 10 * std::log10 (v[(size_t) i].first)); std::printf ("\n");
}
int main (int argc, char** argv)
{
    if (argc > 2 && std::string (argv[1]) == "dbgsync") { Rig r; const int lead = r.p.add ("saw", 0, 0)->id, fol = r.p.add ("saw", 100, 0)->id, out = r.p.add ("audio_out", 200, 0)->id;
        r.p.connect (lead, 0, fol, 2); r.p.connect (fol, 0, out, 0); r.set (fol, "Tune", 16.0f); r.set (fol, "Sync Mode", (float) atoi (argv[2])); auto y = r.run (84, 1.0f); peaks (y);
        for (int i = 40000; i < 40060; i += 3) std::printf ("%.2f ", y[(size_t) i]); std::printf ("\n"); return 0; }
    if (argc > 1 && std::string (argv[1]) == "dbg") { Rig r; const int lead = r.p.add ("saw", 0, 0)->id, out = r.p.add ("audio_out", 200, 0)->id; r.p.connect (lead, 0, out, 0); auto y = r.run (84, 1.0f); peaks (y); std::printf ("plain saw alias metric %.1f dB\n", aliasDb (y, 1046.5));
        std::vector<double> ed; for (size_t i = 20000; i < 40000; ++i) if (y[i] > 0 && y[i - 1] <= 0) ed.push_back ((double) i - 1 + -y[i - 1] / (y[i] - y[i - 1]));
        for (size_t k = 1; k < 8; ++k) std::printf ("%.3f ", ed[k] - ed[k - 1]); std::printf ("\n"); return 0; }
    const std::string only = argc > 1 ? argv[1] : "";
    if (only.empty() || only == "sync") syncTest();
    if (only.empty() || only == "adaa") adaaTest();
    if (only.empty() || only == "filters") filterStress (argc > 2);
    if (only.empty() || only == "shimmer") shimmerTest();
    if (only.empty() || only == "fm") fmTest();
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
