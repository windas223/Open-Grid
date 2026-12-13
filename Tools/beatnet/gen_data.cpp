// Training data for SGBeatNet: generated music with exact beat / downbeat labels.
//   g++ -O2 -std=c++20 -DSG_BEATNET_FEATURES_ONLY -I Source/Core Tools/beatnet/gen_data.cpp -o gen_data
//   ./gen_data out.bin numClips seed
// File: per clip  int32 T, int32 D, float32 feat[T*D], uint8 beat[T], uint8 downbeat[T]
// (beat: 2 = on the frame, 1 = a neighbouring frame; same for downbeat)
#include "SGBeatNet.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#include <cmath>

static const double SR = 44100.0;
struct Rng
{
    std::mt19937 g;
    explicit Rng (uint32_t s) : g (s) {}
    double u() { return std::uniform_real_distribution<double> (0, 1) (g); }
    double r (double a, double b) { return a + (b - a) * u(); }
    int i (int a, int b) { return a + (int) (u() * (b - a + 1)) % (b - a + 1); }
    float n() { return std::normal_distribution<float> (0, 1) (g); }
    bool p (double q) { return u() < q; }
};

struct Kit
{
    double kf0, kf1, kSweep, kDecay, kClick;          // kick
    double sTone, sNoise, sDecay, sHp;                // snare
    double hDecay, hHp, hOpen;                        // hats
    bool clap;
};
static Kit randomKit (Rng& R)
{
    Kit k;
    k.kf0 = R.r (100, 260); k.kf1 = R.r (38, 65); k.kSweep = R.r (15, 60); k.kDecay = R.r (3, 14); k.kClick = R.r (0, 0.6);
    k.sTone = R.r (150, 260); k.sNoise = R.r (0.4, 1.0); k.sDecay = R.r (8, 30); k.sHp = R.r (0.3, 0.9);
    k.hDecay = R.r (25, 90); k.hHp = R.r (0.85, 0.99); k.hOpen = R.r (6, 15); k.clap = R.p (0.4);
    return k;
}
static void kick (std::vector<float>& x, double at, const Kit& k, float g)
{
    double ph = 0;
    const int a = (int) at;
    for (int i = 0; i < (int) (0.5 * SR) && a + i < (int) x.size(); ++i)
    {
        if (a + i < 0) continue;
        const double t = i / SR, f = k.kf1 + (k.kf0 - k.kf1) * std::exp (-t * k.kSweep);
        ph += 2 * M_PI * f / SR;
        x[(size_t) (a + i)] += g * (float) (std::sin (ph) * std::exp (-t * k.kDecay) + k.kClick * std::exp (-t * 800) * std::sin (ph * 7));
    }
}
static void noiseHit (std::vector<float>& x, double at, float g, double decay, double hp, double tone, double toneMix, Rng& R, bool clap = false)
{
    const int a = (int) at; float prev = 0; double ph = 0;
    for (int i = 0; i < (int) (0.6 * SR) && a + i < (int) x.size(); ++i)
    {
        if (a + i < 0) continue;
        const double t = i / SR;
        const float n = R.n(); const float h = n - (float) hp * prev; prev = n;
        double env = std::exp (-t * decay);
        if (clap) env *= (t < 0.03 ? 0.6 + 0.4 * std::cos (t * 2 * M_PI * 100) : 1.0);
        ph += 2 * M_PI * tone / SR;
        x[(size_t) (a + i)] += g * (float) (env * ((1 - toneMix) * h + toneMix * std::sin (ph) * std::exp (-t * decay)));
    }
}
static void note (std::vector<float>& x, double at, double dur, double f, float g, int wave, double att, double dec, double cutoff)
{
    const int a = (int) at; double ph = 0; float lp = 0;
    const float al = (float) std::min (1.0, 2 * M_PI * cutoff / SR);
    for (int i = 0; i < (int) ((dur + 0.15) * SR) && a + i < (int) x.size(); ++i)
    {
        if (a + i < 0) continue;
        const double t = i / SR;
        ph += f / SR; ph -= std::floor (ph);
        double v = wave == 0 ? std::sin (2 * M_PI * ph) : wave == 1 ? 2 * ph - 1 : (ph < 0.5 ? 1 : -1);
        double env = std::min (1.0, t / std::max (1e-4, att)) * std::exp (-t * dec);
        if (t > dur) env *= std::exp (-(t - dur) * 40);
        lp += al * ((float) v - lp);
        x[(size_t) (a + i)] += g * (float) env * lp;
    }
}

int main (int argc, char** argv)
{
    if (argc < 4) { std::fprintf (stderr, "usage: gen_data out.bin clips seed\n"); return 1; }
    const int clips = std::atoi (argv[2]);
    Rng R ((uint32_t) std::atoi (argv[3]));
    std::FILE* f = std::fopen (argv[1], "wb");
    for (int c = 0; c < clips; ++c)
    {
        const double secs = R.r (8, 14);
        const int len = (int) (secs * SR);
        std::vector<float> x ((size_t) len, 0.0f);
        // stem mode (SEP=1): drums and tonal parts rendered apart -> exact percussive share per band / frame
        const bool sep = std::getenv ("SEP") != nullptr;
        std::vector<float> xdv, xtv;
        if (sep) { xdv.assign ((size_t) len, 0.0f); xtv.assign ((size_t) len, 0.0f); }
        std::vector<float>& xd = sep ? xdv : x;
        std::vector<float>& xt = sep ? xtv : x;
        // tempo curve
        double bpm0 = R.r (62, 195);
        const int tempoKind = R.p (0.65) ? 0 : R.p (0.5) ? 1 : 2;   // steady, ramp, step
        const double bpm1 = tempoKind == 0 ? bpm0 : bpm0 * R.r (0.88, 1.12);
        const int M = R.p (0.8) ? 4 : 3;
        const int style = R.i (0, 6);   // 0 four-floor, 1 breakbeat, 2 trap (half-time snare), 3 dnb, 4 dembow, 5 no drums, 6 sparse/percussive
        const double swing = R.p (0.3) ? R.r (0.05, 0.2) : 0.0;
        const Kit kit = randomKit (R);
        const bool drums = style != 5;
        const bool bass = R.p (0.7) || style == 5, chords = R.p (0.6) || style == 5, arp = R.p (0.35), lead = R.p (0.3);
        const float gD = (float) R.r (0.3, 1.0), gB = (float) R.r (0.15, 0.6), gC = (float) R.r (0.05, 0.3), gA = (float) R.r (0.05, 0.25);
        // beats: start before 0 so the clip starts anywhere in a bar
        std::vector<double> beats; std::vector<int> pos;
        {
            double t = -R.r (0, M) * 60.0 / bpm0 * SR; int b = 0;
            const double stepAt = R.r (0.3, 0.7) * len;
            while (t < len + SR)
            {
                beats.push_back (t); pos.push_back (b % M);
                const double frac = std::clamp (t / len, 0.0, 1.0);
                const double bpm = tempoKind == 1 ? bpm0 + (bpm1 - bpm0) * frac : tempoKind == 2 ? (t < stepAt ? bpm0 : bpm1) : bpm0;
                t += 60.0 / bpm * SR; ++b;
            }
        }
        const double root = 40 * std::pow (2.0, R.i (0, 11) / 12.0);
        static const int scale[7] = { 0, 2, 3, 5, 7, 8, 10 };
        for (size_t k = 0; k + 1 < beats.size(); ++k)
        {
            const double t = beats[k], T = beats[k + 1] - beats[k];
            const int p = pos[k];
            auto sub = [&] (double frac) { double q = frac; if (std::fmod (frac * 2, 1.0) > 0.4 && std::fmod (frac * 2, 1.0) < 0.6) q += swing; return t + q * T; };
            if (drums)
            {
                switch (style)
                {
                    case 0: kick (xd, t, kit, gD); if (p % 2 == 1) noiseHit (xd, t, 0.5f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.3, R, kit.clap);
                            noiseHit (xd, sub (0.5), 0.2f * gD, kit.hOpen, kit.hHp, 0, 0, R); break;
                    case 1: if (p == 0 || (R.p (0.35))) kick (xd, t + (R.p (0.3) ? 0.5 * T : 0), kit, gD);
                            if (p % 2 == 1) noiseHit (xd, t, 0.55f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.3, R);
                            for (double q : { 0.0, 0.5 }) noiseHit (xd, sub (q), 0.12f * gD, kit.hDecay, kit.hHp, 0, 0, R); break;
                    case 2: if (p == 0 || R.p (0.3)) kick (xd, t + (R.p (0.4) ? 0.75 * T : 0), kit, gD);
                            if (p == 2 || (M == 3 && p == 1)) noiseHit (xd, t, 0.6f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.2, R, kit.clap);
                            for (int s = 0; s < (R.p (0.2) ? 8 : 4); ++s) noiseHit (xd, t + s * T / (R.p (0.2) ? 8 : 4), 0.08f * gD, kit.hDecay * 1.5, kit.hHp, 0, 0, R); break;
                    case 3: if (p == 0 || (p == 2 && R.p (0.5))) kick (xd, t + (p == 2 ? 0.5 * T : 0), kit, gD);
                            if (p % 2 == 1) noiseHit (xd, t, 0.6f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.3, R);
                            for (double q : { 0.0, 0.25, 0.5, 0.75 }) noiseHit (xd, sub (q), 0.07f * gD, kit.hDecay, kit.hHp, 0, 0, R); break;
                    case 4: kick (xd, t, kit, gD); noiseHit (xd, t + 0.75 * T, 0.4f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.3, R);
                            if (p % 2 == 1) noiseHit (xd, t + 0.5 * T, 0.35f * gD, kit.sDecay, kit.sHp, kit.sTone, 0.3, R); break;
                    case 6: if (R.p (0.6)) noiseHit (xd, t, 0.3f * gD, R.r (10, 40), R.r (0, 0.8), R.r (200, 900), 0.7, R);
                            if (R.p (0.3)) noiseHit (xd, sub (0.5), 0.2f * gD, R.r (10, 40), R.r (0, 0.8), R.r (200, 900), 0.7, R); break;
                }
            }
            const double deg = root * std::pow (2.0, scale[R.i (0, 6)] / 12.0);
            if (bass && (p == 0 || R.p (0.5)))
            {
                const int nn = R.p (0.4) ? 2 : 1;
                for (int s = 0; s < nn; ++s) note (xt, sub (s * 0.5), T / nn * R.r (0.4, 0.95), (p == 0 ? root : deg), gB, R.i (0, 2), 0.003, R.r (1, 6), R.r (200, 1500));
            }
            if (chords && p == 0)
                for (int v = 0; v < 3; ++v) note (xt, t, M * T * 0.95, deg * 2 * std::pow (2.0, (v * 3 + v) / 12.0), gC, R.i (0, 1), R.r (0.002, 0.1), R.r (0.2, 2), R.r (800, 5000));
            if (arp) for (int s = 0; s < 4; ++s) note (xt, sub (s * 0.25), T * 0.2, deg * 4 * std::pow (2.0, scale[R.i (0, 6)] / 12.0), gA, R.i (0, 2), 0.002, 12, R.r (1500, 8000));
            if (lead && R.p (0.5)) note (xt, sub (R.p (0.5) ? 0 : 0.5), T * R.r (0.3, 1.5), deg * 8, gA, R.i (0, 2), R.r (0.005, 0.05), 2, 4000);
        }
        if (sep) for (int i = 0; i < len; ++i) x[(size_t) i] = xd[(size_t) i] + xt[(size_t) i];
        // mix processing: filter, noise, gain
        {
            const double lpf = R.p (0.3) ? R.r (800, 6000) : 20000, hpf = R.p (0.2) ? R.r (100, 600) : 10;
            const float al = (float) std::min (1.0, 2 * M_PI * lpf / SR), ah = (float) std::min (1.0, 2 * M_PI * hpf / SR);
            float l = 0, h = 0; const float nl = (float) (R.p (0.5) ? std::pow (10.0, R.r (-4, -1.5)) : 0.0);
            float pk = 1e-9f;
            if (sep)
                for (auto* st : { &xdv, &xtv })
                {
                    float l2 = 0, h2 = 0;
                    for (auto& v : *st) { l2 += al * (v - l2); h2 += ah * (l2 - h2); v = l2 - h2; }
                }
            for (auto& v : x) { l += al * (v - l); h += ah * (l - h); v = l - h + nl * R.n(); pk = std::max (pk, std::abs (v)); }
            const float g = (float) (R.r (0.1, 0.9) / pk);
            for (auto& v : x) v = std::tanh (v * g * 1.2f) / 1.2f;
            if (sep) for (auto* st : { &xdv, &xtv }) for (auto& v : *st) v *= g;
        }
        if (sep)
        {   // T, D, features, then T x B uint8 percussive share and uint8 weight (log energy)
            int T = 0, T1 = 0, T2 = 0;
            const auto feat = sg::beatnet::features (x.data(), len, SR, T);
            const auto md = sg::beatnet::bandMags (xdv.data(), len, SR, T1), mt = sg::beatnet::bandMags (xtv.data(), len, SR, T2);
            const int B = sg::beatnet::numBands();
            std::vector<uint8_t> mk ((size_t) T * B), wt ((size_t) T * B);
            for (size_t i = 0; i < mk.size(); ++i)
            {
                const double a = md[i], b = mt[i];
                mk[i] = (uint8_t) std::lround (255.0 * (a + b > 1e-12 ? a / (a + b) : 0.0));
                wt[i] = (uint8_t) std::lround (std::clamp (std::log1p (1000.0 * (a + b)) / 6.0, 0.0, 1.0) * 255.0);
            }
            const int32_t D = sg::beatnet::numFeatures();
            std::fwrite (&T, 4, 1, f); std::fwrite (&D, 4, 1, f);
            std::fwrite (feat.data(), 4, feat.size(), f);
            std::fwrite (mk.data(), 1, mk.size(), f); std::fwrite (wt.data(), 1, wt.size(), f);
            if (c % 200 == 0) std::fprintf (stderr, "%d/%d\n", c, clips);
            continue;
        }
        int T = 0;
        const auto feat = sg::beatnet::features (x.data(), len, SR, T);
        std::vector<uint8_t> lb ((size_t) T, 0), ld ((size_t) T, 0);
        for (size_t k = 0; k < beats.size(); ++k)
        {
            const double fr = beats[k] / SR * sg::beatnet::kFps;
            const int i = (int) std::lround (fr);
            for (int j = -1; j <= 1; ++j)
            {
                const int q = i + j; if (q < 0 || q >= T) continue;
                const uint8_t v = j == 0 ? 2 : 1;
                lb[(size_t) q] = std::max (lb[(size_t) q], v);
                if (pos[k] == 0) ld[(size_t) q] = std::max (ld[(size_t) q], v);
            }
        }
        if (argc > 4)
        {   // held-out test material: raw audio + exact beats (seconds, bar position) + meter
            char nm[512];
            std::snprintf (nm, sizeof nm, "%s/clip%04d.f32", argv[4], c); if (std::FILE* g = std::fopen (nm, "wb")) { std::fwrite (x.data(), 4, x.size(), g); std::fclose (g); }
            std::snprintf (nm, sizeof nm, "%s/clip%04d.txt", argv[4], c);
            if (std::FILE* g = std::fopen (nm, "w"))
            {
                std::fprintf (g, "%d %d %.3f\n", M, tempoKind, bpm0);
                for (size_t k = 0; k < beats.size(); ++k) if (beats[k] >= 0 && beats[k] < len) std::fprintf (g, "%.6f %d\n", beats[k] / SR, pos[k] + 1);
                std::fclose (g);
            }
            continue;
        }
        const int32_t D = sg::beatnet::numFeatures();
        std::fwrite (&T, 4, 1, f); std::fwrite (&D, 4, 1, f);
        std::fwrite (feat.data(), 4, feat.size(), f);
        std::fwrite (lb.data(), 1, lb.size(), f); std::fwrite (ld.data(), 1, ld.size(), f);
        if (c % 200 == 0) std::fprintf (stderr, "%d/%d\n", c, clips);
    }
    std::fclose (f);
}
