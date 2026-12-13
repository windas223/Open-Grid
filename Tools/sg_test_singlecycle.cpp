// v33: single-cycle resynthesis from samples (pitch detection, steady-region choice, harmonic rebuild), pitch-synchronous
// wavetable frames, and the drop path into an oscillator (a dropped sample becomes its drawn wave)
#include "SGEngine.h"
#include "SGSingleCycle.h"
#include <cstdio>
#include <cmath>
#include <random>
#include <vector>
#include <complex>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    "); else { ++fails; std::printf ("  FAIL  "); } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)
static const double TP = 6.283185307179586;

// harmonic h amplitude of a single cycle (DFT bin h)
static double hAmp (const std::vector<float>& c, int h)
{
    std::complex<double> a; const int n = (int) c.size();
    for (int i = 0; i < n; ++i) a += (double) c[(size_t) i] * std::polar (1.0, -TP * h * i / n);
    return 2.0 * std::abs (a) / n;
}
static std::vector<float> saw (float hz, float secs, float noise, uint32_t seed = 1)
{
    std::mt19937 r (seed); std::normal_distribution<float> nd;
    std::vector<float> x ((size_t) (secs * SR));
    for (size_t i = 0; i < x.size(); ++i)
    {
        double v = 0; for (int h = 1; h * hz < 20000; ++h) v += std::sin (TP * hz * h * i / SR) / h;
        x[i] = (float) (0.4 * v) + noise * nd (r);
    }
    return x;
}

int main()
{
    std::printf ("[single cycle from a sample]\n");
    {
        auto x = saw (110.3f, 2.0f, 0.01f);
        auto r = cycle::extractSingleCycle (x, SR);
        const double h1 = hAmp (r.cycle, 1);
        std::printf ("        saw 110.3 Hz + noise: f0 %.2f Hz, clarity %.3f, h2/h1 %.3f, h3/h1 %.3f, h10/h1 %.3f\n",
                     r.f0, r.clarity, hAmp (r.cycle, 2) / h1, hAmp (r.cycle, 3) / h1, hAmp (r.cycle, 10) / h1);
        CHECK (r.pitched && std::abs (r.f0 / 110.3f - 1.0f) < 0.003f, "pitch found (within 0.3 %%)");
        CHECK (std::abs (hAmp (r.cycle, 2) / h1 - 0.5) < 0.02 && std::abs (hAmp (r.cycle, 3) / h1 - 1.0 / 3) < 0.02 && std::abs (hAmp (r.cycle, 10) / h1 - 0.1) < 0.01,
               "the cycle has the saw's harmonic series (1/h)");
        // the cycle is band-limited and periodic: no energy above the source's bandwidth, wrap-around continuous
        double mean = 0; for (float v : r.cycle) mean += v; mean /= (double) r.cycle.size();
        CHECK (std::abs (mean) < 1e-3 && r.cycle.size() == 2048, "2048-point cycle, DC removed (mean %.5f)", mean);
    }
    {
        std::vector<float> x ((size_t) SR * 2);
        for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.5 * std::sin (TP * 1000.0 * i / SR));
        auto r = cycle::extractSingleCycle (x, SR);
        double rest = 0; for (int h = 2; h < 20; ++h) rest += hAmp (r.cycle, h) * hAmp (r.cycle, h);
        const double thd = 10 * std::log10 (rest / (hAmp (r.cycle, 1) * hAmp (r.cycle, 1)) + 1e-30);
        std::printf ("        sine 1 kHz: f0 %.2f Hz, harmonic distortion of the rebuilt cycle %.1f dB\n", r.f0, thd);
        CHECK (r.pitched && std::abs (r.f0 - 1000.0f) < 2.0f && thd < -80.0, "a sine stays a pure sine (THD < -80 dB)");
    }
    {   // acoustic-like: plucked string (decaying, slightly inharmonic) and a jittery voice
        const int L = (int) (SR / 196.0); std::mt19937 rng (5); std::normal_distribution<double> nd;
        std::vector<double> d ((size_t) L); for (auto& v : d) v = nd (rng);
        std::vector<float> x ((size_t) SR * 2); int p = 0; double prev = 0;
        for (auto& v : x) { const double y = d[(size_t) p]; d[(size_t) p] = 0.997 * 0.5 * (y + prev); prev = y; p = (p + 1) % L; v = (float) y * 0.3f; }
        auto r = cycle::extractSingleCycle (x, SR);
        std::printf ("        plucked string (196 Hz nominal, %.1f Hz loop): f0 %.2f Hz, clarity %.3f\n", SR / (L + 0.5), r.f0, r.clarity);
        CHECK (r.pitched && std::abs (std::log2 (r.f0 / (SR / (L + 0.5f)))) < 0.01f, "plucked string: pitch and a cycle");
    }
    {
        std::mt19937 rng (9); std::normal_distribution<double> nd; std::vector<float> x ((size_t) SR * 2);
        double gp = 0, per = 1, z1 = 0, z2 = 0;
        for (auto& v : x)
        {
            gp += 147.0 / SR * per; double pulse = 0; if (gp >= 1) { gp -= 1; pulse = 1; per = 1 + 0.005 * nd (rng); }
            const double w = TP * 730 / SR, rr = 0.97; const double y = pulse + 2 * rr * std::cos (w) * z1 - rr * rr * z2; z2 = z1; z1 = y; v = (float) (0.05 * y);
        }
        auto r = cycle::extractSingleCycle (x, SR);
        const double h1 = hAmp (r.cycle, 1), h5 = hAmp (r.cycle, 5);
        std::printf ("        voice (147 Hz, jitter, formant 730 Hz): f0 %.2f Hz, formant harmonic h5/h1 %.2f\n", r.f0, h5 / std::max (1e-9, h1));
        CHECK (r.pitched && std::abs (r.f0 / 147.0f - 1.0f) < 0.02f && h5 > h1, "voice: pitch and the formant survive the averaging");
    }
    {
        std::mt19937 rng (3); std::normal_distribution<float> nd; std::vector<float> x ((size_t) SR); for (auto& v : x) v = 0.3f * nd (rng);
        auto r = cycle::extractSingleCycle (x, SR);
        std::printf ("        white noise: clarity %.3f\n", r.clarity);
        CHECK (! r.pitched, "noise is reported as unpitched (caller falls back to a raw window)");
    }

    std::printf ("[pitch-synchronous wavetable frames]\n");
    {
        // 2 s morph saw -> square at 130.81 Hz
        std::vector<float> x ((size_t) SR * 2);
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double t = (double) i / x.size(); double sw = 0, sq = 0;
            for (int h = 1; h * 130.81 < 20000; ++h) { const double s = std::sin (TP * 130.81 * h * i / SR) / h; sw += s; if (h & 1) sq += s; }
            x[i] = (float) (0.35 * ((1 - t) * sw + t * sq));
        }
        float f0 = 0; auto fr = cycle::extractCycleFrames (x, SR, 64, 2048, &f0);
        const auto& a = fr.front(); const auto& b = fr.back();
        std::printf ("        saw -> square: %d frames, f0 %.2f Hz; first h2/h1 %.3f, last h2/h1 %.3f, last h3/h1 %.3f\n",
                     (int) fr.size(), f0, hAmp (a, 2) / hAmp (a, 1), hAmp (b, 2) / hAmp (b, 1), hAmp (b, 3) / hAmp (b, 1));
        CHECK (fr.size() >= 16 && hAmp (a, 2) / hAmp (a, 1) > 0.4 && hAmp (b, 2) / hAmp (b, 1) < 0.1 && std::abs (hAmp (b, 3) / hAmp (b, 1) - 1.0 / 3) < 0.05,
               "frames are true single cycles that follow the timbre");
        double jump = 0; for (size_t i = 1; i < fr.size(); ++i) { double d = 0; for (int k = 0; k < 2048; ++k) d += std::abs (fr[i][(size_t) k] - fr[i - 1][(size_t) k]); jump = std::max (jump, d / 2048); }
        CHECK (jump < 0.1, "neighbouring frames are phase-aligned (largest mean step %.3f)", jump);
    }

    std::printf ("[drop a sample on an oscillator]\n");
    {
        auto x = saw (98.0f, 1.5f, 0.0f);
        auto r = cycle::extractSingleCycle (x, SR);
        { Engine tmp (1); }
        int tried = 0, good = 0;
        for (const char* id : { "fm_op", "adaa_warp_osc", "phase_shaper" })
        {
            auto n = Registry::get().create (id);
            auto* t = dynamic_cast<DrawnWaveTarget*> (n.get());
            if (! t) continue;
            ++tried;
            n->prepare (SR); n->setVoiceReserve (1);
            for (int i = 0; i < n->numParams(); ++i) { const auto& nm = n->spec.params[(size_t) i].name; if (nm == "Amount" || nm == "Index" || nm == "V") n->setParam (i, nm == "V" ? 0.5f : 0.0f); if (nm == "D") n->setParam (i, 0.5f); }
            t->setDrawnCycle (r.cycle);
            for (int i = 0; i < n->numParams(); ++i) if (n->spec.params[(size_t) i].name == "Wave Source" || n->spec.params[(size_t) i].name == "Wave") { if (n->spec.params[(size_t) i].name == "Wave Source") n->setParam (i, 1.0f); }
            n->snapSmoothing(); n->collectGarbage();
            GlobalInfo gi; gi.sampleRate = SR; VoiceInfo vi; vi.gate = true; vi.velocity = 1; n->noteOn (0, vi);
            std::vector<std::vector<float>> ib (n->spec.ins.size() * 2, std::vector<float> (64)), ob (n->spec.outs.size() * 2, std::vector<float> (64));
            std::vector<const float*> ip; std::vector<float*> op; for (auto& v : ib) ip.push_back (v.data()); for (auto& v : ob) op.push_back (v.data());
            std::vector<float> y;
            for (int o = 0; o < 48000; o += 64)
            {
                for (size_t p = 0; p < n->spec.ins.size(); ++p) for (int i = 0; i < 64; ++i)
                {
                    const auto& ps = n->spec.ins[p];
                    ib[p * 2][(size_t) i] = ib[p * 2 + 1][(size_t) i] = p == 0 ? 57.0f : ps.type == SigType::Gate ? 1.0f : ps.param >= 0 ? n->p (ps.param) : ps.defValue;
                }
                Ctx c; c.n = 64; c.sr = SR; c.voice = 0; c.gi = &gi; c.perVoice = true;
                n->beginBlock (gi); n->process (c, ip.data(), op.data());
                y.insert (y.end(), ob[0].begin(), ob[0].end());
            }
            auto amp = [&] (double f) { std::complex<double> a; for (int i = 12000; i < 36000; ++i) a += (double) y[(size_t) i] * std::polar (1.0, -TP * f * i / SR); return 2 * std::abs (a) / 24000; };
            const double r2 = amp (440) / std::max (1e-9, amp (220)), r3 = amp (660) / std::max (1e-9, amp (220));
            std::printf ("        %-14s plays the sampled saw at A3: h2/h1 %.3f, h3/h1 %.3f\n", id, r2, r3);
            good += std::abs (r2 - 0.5) < 0.06 && std::abs (r3 - 1.0 / 3) < 0.06;
        }
        CHECK (tried > 0 && good == tried, "oscillators play the dropped sample's cycle at any note (%d / %d)", good, tried);
    }
    std::printf (fails ? "%d FAILED\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
