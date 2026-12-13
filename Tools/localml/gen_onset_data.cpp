// Training / test data for the local onset classifier (SGLocalML.h): synthetic clips with known note starts.
// Every onset candidate the engine's flux detector reports is labelled 1 if it lies within 30 ms of a real hit /
// note start, else 0 (vibrato, tremolo, bow changes, swells, legato pitch moves), and written with its features.
//   g++ -std=c++20 -O2 -I Source/Core Tools/localml/gen_onset_data.cpp Source/Core/SGStretch.cpp -o gen && ./gen 400 train.csv 7
#include "SGStretch.h"
#include "SGLocalML.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
using namespace sg;
struct Rng { uint32_t s; float u() { s = s * 1664525u + 1013904223u; return (float) (s >> 8) / 16777216.0f; } float r (float a, float b) { return a + (b - a) * u(); } };
int main (int argc, char** argv)
{
    const int clips = argc > 1 ? atoi (argv[1]) : 200;
    FILE* fo = fopen (argc > 2 ? argv[2] : "onset.csv", "w");
    Rng rng { (uint32_t) (argc > 3 ? atoi (argv[3]) : 1) };
    const float sr = 44100.0f; const int len = (int) (sr * 4.0f);
    long pos1 = 0, neg = 0;
    for (int c = 0; c < clips; ++c)
    {
        std::vector<float> x ((size_t) len, 0.0f);
        std::vector<double> truth;
        const float noise = std::pow (10.0f, rng.r (-80, -40) / 20.0f);
        // 1) a sustained voice with expressive (non-onset) events
        if (rng.u() < 0.8f)
        {
            const float f0 = rng.r (90, 900), vibD = rng.u() < 0.6f ? rng.r (0.002f, 0.03f) : 0.0f, vibF = rng.r (4.5f, 7.5f);
            const float tremD = rng.u() < 0.4f ? rng.r (0.2f, 0.65f) : 0.0f, tremF = rng.r (3, 9);
            const int nh = (int) rng.r (3, 20); const float amp = rng.r (0.1f, 0.4f);
            const float swell = rng.r (0.08f, 0.5f);
            std::vector<float> bowAt; for (int b = 0; b < 3; ++b) if (rng.u() < 0.5f) bowAt.push_back (rng.r (0.6f, 3.6f));
            float glideAt = rng.u() < 0.5f ? rng.r (0.8f, 3.4f) : -1.0f, glideTo = std::pow (2.0f, rng.r (-5, 5) / 12.0f);
            double ph = 0;
            for (int n = 0; n < len; ++n)
            {
                const float t = n / sr;
                float f = f0 * (1.0f + vibD * std::sin (6.2831853f * vibF * t));
                if (glideAt > 0 && t > glideAt) f *= 1.0f + (glideTo - 1.0f) * std::min (1.0f, (t - glideAt) / 0.04f);
                ph += 6.2831853 * f / sr;
                float y = 0; for (int h = 1; h <= nh; ++h) y += std::sin ((float) (ph * h)) / h;
                float g = amp * std::min (1.0f, t / swell) * (1.0f - tremD * 0.5f * (1.0f + std::sin (6.2831853f * tremF * t)));
                for (float bt : bowAt) { const float d = std::abs (t - bt); if (d < 0.04f) g *= 0.2f + 0.8f * (d / 0.04f); }
                x[(size_t) n] += y * g * 0.3f;
            }
        }
        // 2) real hits: drums, plucks, staccato notes (sometimes over the voice)
        // loop mode (dense drum / percussion patterns on a 16th grid, like real loops) or sparse hits
        const bool loopMode = rng.u() < 0.5f;
        std::vector<double> times;
        if (loopMode)
        {
            const double step = 60.0 / rng.r (80, 170) / 4.0, off = rng.r (0.05f, 0.3f);
            const float density = rng.r (0.35f, 0.9f);
            for (double t = off; t < 3.8; t += step) if (rng.u() < density) times.push_back (t + rng.r (-0.004f, 0.004f));
        }
        else { const int hits = (int) rng.r (0, 9); for (int h = 0; h < hits; ++h) times.push_back (rng.r (0.2f, 3.7f)); }
        for (double at : times)
        {
            bool close = false; for (double t : truth) if (std::abs (t - at * sr) < (loopMode ? 0.05 : 0.12) * sr) close = true;
            if (close) continue;
            truth.push_back (at * sr);
            const int kind = (int) rng.r (0, 3.999f);
            const float a = rng.r (0.05f, 0.6f), f = rng.r (50, 1200), dec = loopMode ? rng.r (0.02f, 0.25f) : rng.r (0.03f, 0.6f), atk = rng.r (0.0002f, 0.008f);
            double ph = 0;
            for (int n = (int) (at * sr); n < std::min (len, (int) ((at + 2.5 * dec + 0.05) * sr)); ++n)
            {
                const float t = (n - (float) (at * sr)) / sr;
                const float e = std::min (1.0f, t / atk) * std::exp (-t / dec);
                ph += 6.2831853 * f * (kind == 0 ? (1.0f + 1.5f * std::exp (-t / 0.02f)) : 1.0f) / sr;
                float y;
                if (kind == 0) y = std::sin ((float) ph) + rng.r (-1, 1) * std::exp (-t / 0.01f);          // drum
                else if (kind == 1) { y = 0; for (int k = 1; k < 12; ++k) y += std::sin ((float) ph * k) * std::exp (-t * k * 3.0f) / k; }   // pluck
                else if (kind == 2) y = rng.r (-1, 1) * std::exp (-t / 0.03f);                              // noise hit / hat
                else { y = 0; for (int k = 1; k < 8; ++k) y += std::sin ((float) ph * k) / k; }             // staccato synth
                x[(size_t) n] += a * e * y;
            }
        }
        for (auto& v : x) v += noise * rng.r (-1, 1);
        // the engine's own candidates
        auto A = stretch::Analysis::analyze (x.data(), x.data(), len, sr, nullptr, 60.0, false);
        if (! A) continue;
        for (size_t i = 0; i < A->onsets.size(); ++i)
        {
            const double p = A->onsets[i];
            int lab = 0; for (double t : truth) if (std::abs (t - p) < 0.03 * sr) lab = 1;
            float f[ml::kOnsetFeatures];
            ml::onsetFeatures (x.data(), len, p, sr, i < A->onsetStrength.size() ? A->onsetStrength[i] : 0.5f, f);
            for (int k = 0; k < ml::kOnsetFeatures; ++k) fprintf (fo, "%g,", f[k]);
            fprintf (fo, "%d\n", lab);
            (lab ? pos1 : neg)++;
        }
        // missed truths (recall of the candidate stage)
        for (double t : truth) { bool hit = false; for (double p : A->onsets) if (std::abs (t - p) < 0.03 * sr) hit = true; if (! hit) fprintf (stderr, ""); }
    }
    fclose (fo);
    printf ("candidates: %ld real onsets, %ld false (vibrato / tremolo / bow / glide / swell)\n", pos1, neg);
}
