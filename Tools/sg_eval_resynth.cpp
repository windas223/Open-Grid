// ResynthX fidelity bench: a wide corpus (synthetic, acoustic-like, noisy, mixtures), resynthesised at the original
// pitch and compared with a multi-resolution STFT log-spectral distance (the DDSP-style loss) and per-band level error.
// usage: sg_eval_resynth [Param=value ...]
#include "SGEngine.h"
#include "SGResynthX.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <random>
#include <complex>
#include <functional>
using namespace sg;
static const float sr = 48000;
using Sig = std::vector<float>;
static const double TP = 6.283185307179586;

struct Rig
{
    Engine e; Patch p; int id = -1;
    ResynthXNode* node = nullptr;
    Rig()
    {
        e.prepare (sr, 256);
        id = p.add ("resynth_x", 0, 0)->id;
        const int out = p.add ("audio_out", 200, 0)->id;
        p.connect (id, 0, out, 0);
        node = dynamic_cast<ResynthXNode*> (p.find (id)->node.get());
    }
    void set (const std::string& name, float v)
    { for (int i = 0; i < node->numParams(); ++i) if (node->spec.params[(size_t) i].name == name) { node->setParam (i, v); return; } std::printf ("(no param %s)\n", name.c_str()); }
    Sig play (int note, float secs)
    {
        e.rebuild (p);
        Sig y; std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        const int blocks = (int) (secs * sr / 256) + 1;
        for (int b = 0; b < blocks; ++b)
        {
            MidiEv ev { 0, 0x90, (uint8_t) note, 100 };
            e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0);
            for (int i = 0; i < 256; ++i) y.push_back (0.5f * (l[(size_t) i] + r[(size_t) i]));
        }
        return y;
    }
};

// ---------------------------------------------------------------- corpus
struct BQ { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double tick (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
static BQ bandpass (double f, double q) { BQ b; const double w = TP * f / sr, al = std::sin (w) / (2 * q), a0 = 1 + al;
    b.b0 = al / a0; b.b1 = 0; b.b2 = -al / a0; b.a1 = -2 * std::cos (w) / a0; b.a2 = (1 - al) / a0; return b; }
static BQ highpass (double f, double q) { BQ b; const double w = TP * f / sr, al = std::sin (w) / (2 * q), cw = std::cos (w), a0 = 1 + al;
    b.b0 = (1 + cw) / 2 / a0; b.b1 = -(1 + cw) / a0; b.b2 = (1 + cw) / 2 / a0; b.a1 = -2 * cw / a0; b.a2 = (1 - al) / a0; return b; }
static BQ lowpass (double f, double q) { BQ b; const double w = TP * f / sr, al = std::sin (w) / (2 * q), cw = std::cos (w), a0 = 1 + al;
    b.b0 = (1 - cw) / 2 / a0; b.b1 = (1 - cw) / a0; b.b2 = (1 - cw) / 2 / a0; b.a1 = -2 * cw / a0; b.a2 = (1 - al) / a0; return b; }
static void norm (Sig& s, float peak = 0.5f) { float m = 1e-9f; for (float x : s) m = std::max (m, std::abs (x)); for (auto& x : s) x *= peak / m; }

struct Item { std::string name, kind; Sig s; };
static std::vector<Item> corpus()
{
    std::vector<Item> c; std::mt19937 rng (11); std::normal_distribution<double> nd (0, 1);
    const int N = (int) (sr * 1.6);
    auto mk = [&] (const char* name, const char* kind, std::function<double (int)> f) { Sig s ((size_t) N); for (int i = 0; i < N; ++i) s[(size_t) i] = (float) f (i); norm (s); c.push_back ({ name, kind, s }); };
    { double ph = 0; BQ lp = lowpass (800, 2.0);
      mk ("saw + filter sweep", "synth", [&] (int i) { ph += 110.0 / sr; ph -= std::floor (ph); if (i % 64 == 0) lp = [&] { BQ b = lowpass (400 + 5000.0 * i / N, 3.0); b.z1 = lp.z1; b.z2 = lp.z2; return b; }();
          return lp.tick (2 * ph - 1); }); }
    { mk ("square 220", "synth", [&] (int i) { double x = 0; for (int h = 1; h < 60; h += 2) x += std::sin (TP * 220 * h * i / sr) / h; return x; }); }
    { mk ("FM bell", "synth", [&] (int i) { const double t = i / sr; return std::exp (-2.5 * t) * std::sin (TP * 440 * t + 3.0 * std::exp (-1.5 * t) * std::sin (TP * 440 * 1.4 * t)); }); }
    { double ph[7] {}; mk ("supersaw chord", "synth", [&] (int i) { double x = 0; const double f[3] = { 130.81, 164.81, 196.0 };
          for (int n = 0; n < 3; ++n) for (int d = 0; d < 7; ++d) { const int k = n * 7 + d; (void) k; }
          for (int d = 0; d < 7; ++d) { ph[d] += f[d % 3] * std::exp2 ((d - 3) * 0.004) / sr; ph[d] -= std::floor (ph[d]); x += 2 * ph[d] - 1; } return x; }); }
    { BQ bp = bandpass (500, 6); mk ("resonant noise sweep", "synth", [&] (int i) { if (i % 64 == 0) { BQ b = bandpass (300 * std::pow (20.0, (double) i / N), 6); b.z1 = bp.z1; b.z2 = bp.z2; bp = b; } return bp.tick (nd (rng)); }); }
    { // Karplus-Strong pluck
      const int L = (int) (sr / 196.0); std::vector<double> d ((size_t) L); for (auto& x : d) x = nd (rng); int p = 0; double prev = 0;
      mk ("plucked string", "acoustic", [&] (int) { const double y = d[(size_t) p]; const double nx = 0.996 * 0.5 * (y + prev); prev = y; d[(size_t) p] = nx; p = (p + 1) % L; return y; }); }
    { // piano-like: stretched partials, two-stage decay, hammer thump
      BQ hb = bandpass (2500, 1.0);
      mk ("piano-like", "acoustic", [&] (int i) { const double t = i / sr; double x = 0; const double f0 = 130.81, B = 0.0004;
          for (int n = 1; n <= 30; ++n) { const double fn = f0 * n * std::sqrt (1 + B * n * n); if (fn > 18000) break;
              x += std::pow (n, -1.1) * (0.7 * std::exp (-t * (1.5 + 0.25 * n)) + 0.3 * std::exp (-t * 0.4)) * std::sin (TP * fn * t + n); }
          return x + (i < 900 ? 0.6 * hb.tick (nd (rng)) * (1 - i / 900.0) : 0.0); }); }
    { // flute: few harmonics, vibrato, breath noise
      BQ b1 = bandpass (2000, 0.8); double ph = 0;
      mk ("flute + breath", "acoustic", [&] (int i) { const double t = i / sr; ph += 523.25 * (1 + 0.006 * std::sin (TP * 5.2 * t)) / sr;
          double x = std::sin (TP * ph) + 0.25 * std::sin (2 * TP * ph) + 0.12 * std::sin (3 * TP * ph) + 0.04 * std::sin (4 * TP * ph);
          return x * std::min (1.0, t * 12) + 0.18 * b1.tick (nd (rng)) * (0.6 + 0.4 * std::sin (TP * ph)); }); }
    { // bowed string: saw through body resonances, vibrato, bow noise
      double ph = 0; BQ r1 = bandpass (450, 3), r2 = bandpass (1100, 3), r3 = bandpass (2800, 2.5), bn = highpass (3000, 0.7);
      mk ("bowed string", "acoustic", [&] (int i) { const double t = i / sr; ph += 293.66 * (1 + 0.004 * std::sin (TP * 6 * t)) / sr; ph -= std::floor (ph);
          const double s = 2 * ph - 1; return r1.tick (s) + 0.8 * r2.tick (s) + 0.6 * r3.tick (s) + 0.06 * bn.tick (nd (rng)); }); }
    { // voice 'ah': glottal pulses (jitter), formants, aspiration
      BQ f1 = bandpass (730, 9), f2 = bandpass (1090, 10), f3 = bandpass (2440, 12), asp = bandpass (3000, 0.7); double gp = 0, per = 1;
      mk ("voice ah", "acoustic", [&] (int) { gp += 1.0 / (sr / 147.0) * per; double pulse = 0; if (gp >= 1) { gp -= 1; pulse = 1; per = 1 + 0.01 * nd (rng); }
          const double a = 0.05 * asp.tick (nd (rng)); return f1.tick (pulse + a) + 0.6 * f2.tick (pulse + a) + 0.4 * f3.tick (pulse + a); }); }
    { BQ nb = bandpass (3500, 0.6);
      mk ("snare", "drum", [&] (int i) { const double t = std::fmod (i / sr, 0.4); return std::exp (-t * 30) * std::sin (TP * 185 * t) * 0.8 + std::exp (-t * 18) * nb.tick (nd (rng)); }); }
    { BQ hp = highpass (7000, 0.7);
      mk ("hi-hat", "drum", [&] (int i) { const double t = std::fmod (i / sr, 0.2); return std::exp (-t * 35) * hp.tick (nd (rng)); }); }
    { BQ f1 = bandpass (600, 4), f2 = bandpass (1700, 5), f3 = bandpass (2600, 5);
      mk ("whisper", "noise", [&] (int) { const double n = nd (rng); return f1.tick (n) + f2.tick (n) + 0.7 * f3.tick (n); }); }
    { mk ("white noise", "noise", [&] (int) { return nd (rng); }); }
    { // mixture: pluck + hat + pad
      const int L = (int) (sr / 110.0); std::vector<double> d ((size_t) L); for (auto& x : d) x = nd (rng); int p = 0; double prev = 0; BQ hp = highpass (8000, 0.7);
      mk ("mix: pluck+hat+pad", "mix", [&] (int i) { const double t = i / sr; const double y = d[(size_t) p]; d[(size_t) p] = 0.995 * 0.5 * (y + prev); prev = y; p = (p + 1) % L;
          const double hat = std::exp (-std::fmod (t, 0.25) * 40) * hp.tick (nd (rng));
          const double pad = 0.3 * (std::sin (TP * 220 * t) + std::sin (TP * 277.18 * t) + std::sin (TP * 329.63 * t));
          return y + 0.5 * hat + pad; }); }
    return c;
}

// ---------------------------------------------------------------- metrics
static void stft (const Sig& s, int n, int from, int to, std::vector<std::vector<float>>& out)
{
    FFT f (n); std::vector<std::complex<float>> b ((size_t) n); out.clear();
    for (int st = from; st + n <= to; st += n / 4)
    {
        for (int i = 0; i < n; ++i) b[(size_t) i] = { s[(size_t) (st + i)] * (0.5f - 0.5f * std::cos (6.2831853f * i / n)), 0.0f };
        f.perform (b.data(), false);
        std::vector<float> m ((size_t) n / 2); for (int k = 0; k < n / 2; ++k) m[(size_t) k] = std::abs (b[(size_t) k]);
        out.push_back (m);
    }
}
struct Score { double lsd = 0, sc = 0; };
static Score compare (const Sig& x, const Sig& y)
{
    Score r; int cnt = 0;
    const int from = (int) (0.05 * sr), to = (int) std::min (x.size(), y.size()) - 1;
    for (int n : { 256, 1024, 4096 })
    {
        std::vector<std::vector<float>> X, Y; stft (x, n, from, to, X); stft (y, n, from, to, Y);
        float mx = 1e-9f; for (auto& f : X) for (float v : f) mx = std::max (mx, v);
        double l = 0, num = 0, den = 0; long c = 0;
        for (size_t f = 0; f < X.size() && f < Y.size(); ++f)
            for (size_t k = 1; k < X[f].size(); ++k)
            {
                const double a = X[f][k], b = Y[f][k];
                num += (a - b) * (a - b); den += a * a;
                if (a < mx * 1e-4) continue;                                // only where the source has content (-80 dB)
                l += std::abs (20 * std::log10 ((a + mx * 1e-5) / (b + mx * 1e-5))); ++c;
            }
        r.lsd += l / std::max (1L, c); r.sc += std::sqrt (num / std::max (1e-20, den)); ++cnt;
    }
    r.lsd /= cnt; r.sc /= cnt;
    return r;
}

int main (int argc, char** argv)
{
    auto items = corpus();
    double tl = 0, ts = 0;
    std::printf ("%-24s %-9s %10s %8s\n", "sound", "kind", "LSD (dB)", "SpecConv");
    for (auto& it : items)
    {
        Rig r;
        r.node->loadAudio (it.s, sr, it.name); r.node->waitReady (120000);
        r.set ("Stereo", 0.0f); r.set ("Neural", 0.0f);
        const float root = r.node->modelA()->rootPitch; const int note = (int) std::lround (root);
        r.set ("Fine", (root - (float) note) * 100.0f);                     // play back at exactly the source pitch
        for (int a = 1; a < argc; ++a) { const std::string kv = argv[a]; const auto e = kv.find ('='); if (e != std::string::npos) r.set (kv.substr (0, e), std::stof (kv.substr (e + 1))); }
        auto y = r.play (note, (float) it.s.size() / sr);
        const auto s = compare (it.s, y);
        if (std::getenv ("DBG")) { double ex = 0, ey = 0; for (size_t i = 4800; i < it.s.size(); ++i) { ex += it.s[i] * it.s[i]; ey += y[i] * y[i]; }
            std::vector<std::vector<float>> X, Y; stft (it.s, 8192, 4800, 4800 + 8192, X); stft (y, 8192, 4800, 4800 + 8192, Y);
            int bx = 1, by = 1; for (int k = 1; k < 4096; ++k) { if (X[0][k] > X[0][bx]) bx = k; if (Y[0][k] > Y[0][by]) by = k; }
            std::printf ("   level x %.1f y %.1f dB | peak x %.1f Hz y %.1f Hz | root %.2f\n", 10*std::log10(ex+1e-20), 10*std::log10(ey+1e-20), bx*sr/8192, by*sr/8192, r.node->modelA()->rootPitch); }
        tl += s.lsd; ts += s.sc;
        std::printf ("%-24s %-9s %10.2f %8.3f\n", it.name.c_str(), it.kind.c_str(), s.lsd, s.sc);
        std::fflush (stdout);
    }
    std::printf ("%-24s %-9s %10.2f %8.3f\n", "MEAN", "", tl / items.size(), ts / items.size());
}
