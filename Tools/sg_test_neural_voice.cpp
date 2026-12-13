// v44: Neural Voice - the .ognn runtime matches the NumPy reference, the model plugs into the engine, and the
//      analysis mode (no model) shifts pitch and formants of a voice
#include "SGNeuralVoice.h"
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <fstream>
#include <sstream>
using namespace sg;
using namespace sg::neural;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const float sr = 48000;
#ifndef OG_TOOLS_DIR
#define OG_TOOLS_DIR "."
#endif

static std::vector<uint8_t> readFile (const std::string& p) { std::ifstream f (p, std::ios::binary); return { std::istreambuf_iterator<char> (f), {} }; }

static std::vector<float> vowel (double secs, double f0, double F1, double F2, double noise = 0.0)
{
    std::vector<float> x ((size_t) (secs * sr));
    auto reson = [] (double f, double bw) { const double r = std::exp (-kPiD * bw / sr), th = kTwoPiD * f / sr; return std::array<double, 2> { 2 * r * std::cos (th), -r * r }; };
    const auto a = reson (F1, 90), b = reson (F2, 110);
    double ph = 0, y1 = 0, y2 = 0, z1 = 0, z2 = 0; uint32_t s = 5;
    for (size_t i = 0; i < x.size(); ++i)
    {
        ph += f0 / sr; double e = 0; if (ph >= 1) { ph -= 1; e = 1; }
        s = s * 1664525u + 1013904223u; e += noise * ((s >> 8) * (1.0 / 8388608.0) - 1.0);
        const double y = e + a[0] * y1 + a[1] * y2; y2 = y1; y1 = y;
        const double z = y + b[0] * z1 + b[1] * z2; z2 = z1; z1 = z;
        x[i] = (float) (z * 0.02);
    }
    return x;
}
static std::vector<float> run (Voice& v, const std::vector<float>& x, float ratio, float formant, bool model = false)
{
    std::vector<float> y (x.size()), yr (x.size());
    for (size_t i = 0; i < x.size(); i += 128)
    {
        const int n = (int) std::min<size_t> (128, x.size() - i);
        v.process (x.data() + i, x.data() + i, y.data() + i, yr.data() + i, n, ratio, formant, 1.0f, 1.0f, 1.0f, model);
    }
    return y;
}
static double envPeak (const std::vector<float>& y, size_t a, double lo, double hi)
{
    const int N = 8192; std::vector<std::complex<float>> X ((size_t) N);
    for (int i = 0; i < N; ++i) X[(size_t) i] = { y[a + (size_t) i] * (0.5f - 0.5f * (float) std::cos (kTwoPiD * i / N)), 0 };
    FFT::get (N).perform (X.data(), false);
    double best = 0, bf = 0;
    for (int k = (int) (lo * N / sr); k < (int) (hi * N / sr); ++k)
    {
        double s = 0; for (int j = -14; j <= 14; ++j) s += std::abs (X[(size_t) (k + j)]);
        if (s > best) { best = s; bf = k * sr / N; }
    }
    return bf;
}
static double rms (const std::vector<float>& y, size_t a, size_t n) { double e = 0; for (size_t i = a; i < a + n; ++i) e += (double) y[i] * y[i]; return std::sqrt (e / n); }

int main()
{
    // ---- runtime == NumPy reference (Dense + GRU + exp-sigmoid), state carried across frames
    {
        const auto bytes = readFile (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ognn");
        std::string err;
        auto w = load (bytes.data(), bytes.size(), err);
        CHECK (w != nullptr, "model loads (%s)", err.empty() ? "ok" : err.c_str());
        if (w)
        {
            Runner r; r.bind (w);
            std::ifstream ref (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ref");
            std::string line; double worst = 0; int frames = 0;
            while (std::getline (ref, line))
            {
                std::istringstream is (line); std::vector<float> x, yw; std::string t; bool out = false;
                while (is >> t) { if (t == "|") { out = true; continue; } (out ? yw : x).push_back (std::stof (t)); }
                std::vector<float> y (w->nOut);
                r.run (x.data(), y.data());
                for (size_t k = 0; k < y.size(); ++k) worst = std::max (worst, (double) std::abs (y[k] - yw[k]) / (1e-3 + std::abs (yw[k])));
                ++frames;
            }
            CHECK (frames == 20 && worst < 2e-4, "C++ runtime matches the NumPy reference over %d frames (worst rel. error %.2g)", frames, worst);
        }
        // corrupt files are refused, never crash
        auto bad = bytes; if (bad.size() > 100) bad.resize (bad.size() / 2);
        CHECK (load (bad.data(), bad.size(), err) == nullptr, "truncated model refused (%s)", err.c_str());
        const uint8_t junk[16] = { 'O', 'G', 'N', 'N', 9 };
        CHECK (load (junk, sizeof (junk), err) == nullptr, "wrong version refused (%s)", err.c_str());
    }
    // ---- analysis mode (no model): pitch moves, formants stay / move
    const auto x = vowel (3.0, 150.0, 700.0, 1800.0, 0.02);   // breathy voice, ~14 dB voice-to-noise
    {
        Voice v; v.prepare (sr);
        const auto y = run (v, x, 1.0f, 1.0f);
        const double l = rms (y, 60000, 30000) / rms (x, 60000, 30000);
        CHECK (l > 0.7 && l < 1.4, "ratio 1: level %.2f", l);
    }
    for (float st : { 7.0f, -7.0f, 12.0f, -12.0f })
    {
        const float r = std::exp2 (st / 12.0f);
        Voice v; v.prepare (sr);
        const auto y = run (v, x, r, 1.0f);
        const auto p = cycle::yin (y, 60000, sr);
        const double F1 = envPeak (y, 60000, 450, 1100), F1x = envPeak (x, 60000, 450, 1100);
        CHECK (std::abs (p.f0 / (150.0 * r) - 1.0) < 0.01, "%+3.0f st: pitch %.1f Hz (want %.1f)", st, p.f0, 150.0 * r);
        CHECK (std::abs (F1 / F1x - 1.0) < 0.15, "%+3.0f st: formant stays (%.0f Hz, source %.0f Hz)", st, F1, F1x);
        const double l = rms (y, 60000, 30000) / rms (x, 60000, 30000);
        CHECK (l > 0.5 && l < 2.0, "%+3.0f st: level %.2f", st, l);
    }
    for (float fs : { 1.3f, 0.77f })
    {
        Voice v; v.prepare (sr);
        const auto y = run (v, x, 1.0f, fs);
        const auto p = cycle::yin (y, 60000, sr);
        const double F2x = envPeak (x, 60000, 1400, 2400), F2 = envPeak (y, 60000, F2x * fs * 0.8, F2x * fs * 1.25);
        CHECK (std::abs (p.f0 - 150.0) < 1.5, "formant x%.2f: pitch stays %.1f Hz", fs, p.f0);
        CHECK (std::abs (F2 / (F2x * fs) - 1.0) < 0.15, "formant x%.2f: formant at %.0f Hz (want %.0f)", fs, F2, F2x * fs);
    }
    {   // breath / consonants: noise keeps its level
        std::vector<float> nz ((size_t) sr * 2); uint32_t s = 3; for (auto& v : nz) { s = s * 1664525u + 1013904223u; v = ((s >> 8) * (1.0f / 8388608.0f) - 1.0f) * 0.2f; }
        Voice v; v.prepare (sr);
        const auto y = run (v, nz, 1.5f, 1.0f);
        const double l = rms (y, 30000, 30000) / rms (nz, 30000, 30000);
        CHECK (l > 0.6 && l < 1.5, "unvoiced noise passes through the noise model (level %.2f)", l);
    }
    {   // a glide stays continuous (no clicks from frame changes)
        std::vector<float> g ((size_t) (sr * 2)); double ph = 0;
        for (size_t i = 0; i < g.size(); ++i) { const double f = 150 + 100.0 * i / g.size(); ph += f / sr; ph -= std::floor (ph); double y = 0; for (int h = 1; h <= 20; ++h) y += std::sin (kTwoPiD * h * ph) / h; g[i] = (float) (0.2 * y); }
        Voice v; v.prepare (sr);
        const auto y = run (v, g, std::exp2 (5.0f / 12.0f), 1.0f);
        double worst = 0, ref = 0;
        for (size_t i = 30000; i + 2 < y.size(); ++i) { worst = std::max (worst, (double) std::abs (y[i + 2] - 2 * y[i + 1] + y[i])); }
        for (size_t i = 30000; i + 2 < g.size(); ++i) ref = std::max (ref, (double) std::abs (g[i + 2] - 2 * g[i + 1] + g[i]));
        CHECK (worst < ref * 3.0, "glide +5 st: continuous output (2nd diff %.4f, source %.4f)", worst, ref);
    }
    // ---- NEURAL mode: the random model drives the synthesiser (finite, bounded, follows the pitch)
    {
        const auto bytes = readFile (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ognn");
        std::string err; auto w = load (bytes.data(), bytes.size(), err);
        Voice v; v.prepare (sr); v.setModel (w);
        const auto y = run (v, x, std::exp2 (3.0f / 12.0f), 1.0f, true);
        bool finite = true; float pk = 0; for (float s : y) { finite &= std::isfinite (s); pk = std::max (pk, std::abs (s)); }
        const auto p = cycle::yin (y, 60000, sr);
        CHECK (finite && pk < 50.0f && v.hasModel(), "model drives the synthesiser (peak %.2f)", pk);
        CHECK (std::abs (p.f0 / (150.0 * std::exp2 (0.25)) - 1.0) < 0.02 || p.clarity < 0.5f, "neural output follows the shifted pitch (%.1f Hz, clarity %.2f)", p.f0, p.clarity);
    }
    // ---- the Pitch Shifter module in Neural Voice mode (through the engine), model loaded the way a preset does
    {
        Engine e; e.prepare (sr, 256); Patch p;
        const int ai = p.add ("audio_in", 0, 0)->id, mid = p.add ("pitch_shifter", 100, 0)->id, ao = p.add ("audio_out", 300, 0)->id;
        auto* m = p.find (mid); m->global = true;
        p.connect (ai, 0, mid, 0);
        auto idx = [&] (const char* nm) { for (int i = 0; i < m->node->numParams(); ++i) if (m->node->spec.params[(size_t) i].name == nm) return i; return -1; };
        m->node->setParam (idx ("Mode"), 2); m->node->setParam (idx ("Pitch"), 5);
        p.connect (mid, 0, ao, 0);
        const auto& rep = e.rebuild (p);
        (void) rep;
        std::vector<float> L (256), R (256), z (256, 0.0f); float* o[2] { L.data(), R.data() };
        std::vector<float> y; y.reserve (x.size());
        for (size_t i = 0; i + 256 <= x.size(); i += 256)
        {
            const float* in[2] { x.data() + i, x.data() + i };
            e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
            y.insert (y.end(), L.begin(), L.end());
        }
        const auto q = cycle::yin (y, 60000, sr);
        CHECK (std::abs (q.f0 / (150.0 * std::exp2 (5.0 / 12.0)) - 1.0) < 0.01, "Pitch Shifter module, Neural Voice mode (no model): +5 st -> %.1f Hz", q.f0);
        // a model stored in the preset (base64) loads back
        ExtraData d; d.strings["neuralModel"] = toBase64 (readFile (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ognn")); d.strings["neuralModelName"] = "random";
        m->node->loadExtra (d);
        ExtraData back; m->node->saveExtra (back);
        CHECK (back.strings["neuralModel"] == d.strings["neuralModel"] && back.strings["neuralModelName"] == "random", "model is saved with the module (base64, %d bytes)", (int) back.strings["neuralModel"].size());
        const auto rt = fromBase64 (d.strings["neuralModel"]);
        CHECK (rt == readFile (std::string (OG_TOOLS_DIR) + "/neural/testdata/random.ognn"), "base64 round trip is exact");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
