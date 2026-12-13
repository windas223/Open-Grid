// v27 tests: ADAA Warp Osc, exact (minBLEP) hard sync, free draw on every oscillator
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <set>
#include <string>
#include <functional>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

struct Osc
{
    std::unique_ptr<Node> n; GlobalInfo gi; float sr;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Osc (const std::string& id, float rate = SR) : sr (rate)
    {
        n = Registry::get().create (id); n->prepare (sr); n->setVoiceReserve (1); gi.sampleRate = sr;
        ib.assign (n->spec.ins.size() * 2, std::vector<float> (64)); ob.assign (n->spec.outs.size() * 2, std::vector<float> (64));
        for (auto& b : ib) ip.push_back (b.data());
        for (auto& b : ob) op.push_back (b.data());
    }
    int param (const char* name) const { for (size_t i = 0; i < n->spec.params.size(); ++i) if (n->spec.params[i].name == name) return (int) i; return -1; }
    int input (const char* name) const { for (size_t i = 0; i < n->spec.ins.size(); ++i) if (n->spec.ins[i].name == name) return (int) i; return -1; }
    Osc& set (const char* name, float v) { const int i = param (name); if (i >= 0) { n->setParam (i, v); n->snapSmoothing(); n->collectGarbage(); } return *this; }
    std::vector<float> play (float note, int N, std::function<float (int, int)> extra = nullptr)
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
                    float v = p == 0 ? note : ps.type == SigType::Gate ? 1.0f : ps.param >= 0 ? n->p (ps.param) : ps.defValue;   // unconnected = linked knob
                    if (extra && p > 0) v += extra ((int) p, o + i);
                    ib[p * 2][(size_t) i] = ib[p * 2 + 1][(size_t) i] = v;
                }
            }
            Ctx c; c.n = 64; c.sr = sr; c.voice = 0; c.gi = &gi; c.perVoice = true;
            n->beginBlock (gi);
            n->process (c, ip.data(), op.data());
            y.insert (y.end(), ob[0].begin(), ob[0].end());
        }
        return y;
    }
    void draw (const std::vector<float>& cyc)
    {
        if (auto* t = dynamic_cast<DrawnWaveTarget*> (n.get())) t->setDrawnCycle (cyc);
        set ("Wave Source", 1.0f);                                       // what the editor's applyDrawnWave does
        n->collectGarbage();
    }
};
static double amp (const std::vector<float>& y, double f, int a, int b)
{
    double c = 0, s = 0;
    for (int i = a; i < b; ++i) { const double w = 2.0 * M_PI * f * i / SR; c += y[(size_t) i] * std::cos (w); s += y[(size_t) i] * std::sin (w); }
    return 2.0 * std::sqrt (c * c + s * s) / (b - a);
}
// inharmonic power vs total over exactly 1 s (dB, lower = cleaner); integer f -> exact bins
static double harmonicDb (const std::vector<float>& y, double f, int from)
{
    double mean = 0, tot = 0, h = 0;
    for (int i = from; i < from + 48000; ++i) mean += y[(size_t) i];
    mean /= 48000;
    for (int i = from; i < from + 48000; ++i) tot += (y[(size_t) i] - mean) * (y[(size_t) i] - mean);
    tot /= 48000;
    for (int k = 1; k * f < 24000; ++k) { const double a = amp (y, k * f, from, from + 48000); h += 0.5 * a * a; }
    return 10.0 * std::log10 (std::max (1e-30, tot - h) / std::max (1e-30, tot));
}
static double rms (const std::vector<float>& y, int a)
{
    double s = 0; for (size_t i = (size_t) a; i < y.size(); ++i) s += (double) y[i] * y[i];
    return std::sqrt (s / std::max<size_t> (1, y.size() - (size_t) a));
}
static bool finite (const std::vector<float>& y) { for (float v : y) if (! std::isfinite (v) || std::abs (v) > 50.0f) return false; return true; }
static float noteOf (double hz) { return (float) (69.0 + 12.0 * std::log2 (hz / 440.0)); }

int main()
{
    std::vector<float> cyc (512);                                          // drawn test wave: harmonic 1 + harmonic 3 at half level
    for (int i = 0; i < 512; ++i) { const double x = 2.0 * M_PI * i / 512; cyc[(size_t) i] = (float) (std::sin (x) + 0.5 * std::sin (3 * x)); }

    std::printf ("[free draw coverage]\n");
    {
        const std::set<std::string> other = { "spectral_osc", "phase_dist", "additive", "noise", "sampler", "macro_osc", "ml_osc" };
        int drawable = 0, missing = 0;
        for (auto& t : Registry::get().all())
        {
            if (t->spec.cat != Category::Osc) continue;
            auto n = t->make (t->spec);
            if (dynamic_cast<DrawnWaveTarget*> (n.get())) ++drawable;
            else if (! other.count (t->spec.id)) { ++missing; std::printf ("        no free draw: %s\n", t->spec.id.c_str()); }
        }
        CHECK (missing == 0, "%d oscillators take a drawn wave, %d without (besides the ones with their own drawing)", drawable, missing);
    }

    std::printf ("[drawn wave on each oscillator]\n");
    for (auto& t : Registry::get().all())
    {
        if (t->spec.cat != Category::Osc && t->spec.id != "modal") continue;
        { auto probe = t->make (t->spec); if (! dynamic_cast<DrawnWaveTarget*> (probe.get())) continue; }
        Osc a (t->spec.id), b (t->spec.id);
        const auto ya = a.play (57, 24000);
        b.draw (cyc);
        const auto yb = b.play (57, 24000);
        double diff = 0; for (size_t i = 0; i < ya.size(); ++i) diff += std::abs (ya[i] - yb[i]);
        const bool ok = finite (yb) && rms (yb, 4800) > 1e-4 && diff > 1e-3;
        CHECK (ok, "%-16s drawn: finite, audible (rms %.3f), differs from built-in", t->spec.id.c_str(), rms (yb, 4800));
    }

    std::printf ("[drawn harmonics]\n");
    for (const char* id : { "fm_op", "adaa_warp_osc", "complex_osc", "supersaw" })
    {
        Osc o (id);
        o.set ("Amount", 0.0f).set ("Detune", 0.0f).set ("Mix", 0.0f).set ("Timbre", 0.0f).set ("LPG", 0.0f).set ("Drift", 0.0f);
        o.draw (cyc);
        const auto y = o.play (57, 72000);
        const double r = amp (y, 660, 12000, 60000) / std::max (1e-9, amp (y, 220, 12000, 60000));
        std::printf ("        %-14s h3/h1 = %.3f\n", id, r);
        if (std::string (id) == "fm_op" || std::string (id) == "adaa_warp_osc") CHECK (r > 0.4 && r < 0.6, "%s plays the drawn spectrum (h3/h1 %.3f, drawn 0.5)", id, r);
    }

    std::printf ("[exact hard sync: output periodic at the sync rate]\n");
    for (const char* id : { "adaa_warp_osc", "fm_op", "wavefolder_osc", "crossmod", "fm3", "supersaw" })
    {
        if (! Registry::get().find (id)) { std::printf ("        (%s not registered)\n", id); continue; }
        Osc o (id);
        const int sp = o.input ("Sync");
        if (sp < 0) { std::printf ("        (%s has no Sync input)\n", id); continue; }
        o.set ("Detune", 0.0f).set ("Drift", 0.0f);
        const auto y = o.play (noteOf (742.0), 62400, [sp] (int p, int i) { return p == sp ? (float) std::sin (2.0 * M_PI * 200.0 * i / SR) : 0.0f; });
        const double db = harmonicDb (y, 200.0, 9600);
        CHECK (finite (y) && db < -30.0, "%-14s sync 200 Hz / osc 742 Hz: inharmonic %.1f dB", id, db);
    }

    std::printf ("[ADAA Warp Osc aliasing, no oversampling]\n");
    {
        Osc o ("adaa_warp_osc");
        o.set ("Wave", 2).set ("Amount", 0.0f);
        const auto y = o.play (noteOf (1760.0), 62400);
        const double db = harmonicDb (y, 1760.0, 9600);
        CHECK (db < -25.0, "saw 1760 Hz: inharmonic %.1f dB", db);
        Osc w ("adaa_warp_osc");
        w.set ("Wave", 0).set ("Mode", 0).set ("Amount", 1.0f);
        const auto yw = w.play (noteOf (1760.0), 62400);
        const double dw = harmonicDb (yw, 1760.0, 9600);
        CHECK (dw < -35.0, "warped sine 1760 Hz: inharmonic %.1f dB", dw);
    }

    std::printf ("[fuzz: rates x pitches x drawn]\n");
    {
        int bad = 0, runs = 0;
        for (float rate : { 44100.0f, 96000.0f })
            for (const char* id : { "adaa_warp_osc", "fm_op", "fm3", "crossmod", "wavefolder_osc", "complex_osc", "vector_synth", "pulsar", "phase_shaper" })
            {
                if (! Registry::get().find (id)) continue;
                for (float note : { 10.0f, 60.0f, 120.0f })
                {
                    Osc o (id, rate); o.draw (cyc);
                    const int sp = o.input ("Sync");
                    const auto y = o.play (note, 9600, [sp] (int p, int i) { return p == sp ? (float) std::sin (0.013 * (double) ((i * 7919) % 4801)) : 0.0f; });
                    ++runs; if (! finite (y)) { ++bad; std::printf ("        bad: %s %.0f Hz note %.0f\n", id, rate, note); }
                }
            }
        CHECK (bad == 0, "%d runs finite and bounded", runs);
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
