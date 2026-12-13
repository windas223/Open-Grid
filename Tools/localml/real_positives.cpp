// Real-audio training rows for the onset model: onset candidates of real loops that sit on the detected 16th grid
// (within 12 ms) are written as positives (silver labels). Off-grid candidates are NOT written as negatives: in real
// music they may be swing, flams or ghost notes.
//   ./realpos out.csv a.f32:stereo b.f32:mono ...
#include "SGStretch.h"
#include "SGLocalML.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace sg;
int main (int argc, char** argv)
{
    FILE* fo = fopen (argv[1], "w"); int n = 0;
    ml::enabled() = false;
    for (int a = 2; a < argc; ++a)
    {
        std::string spec = argv[a]; const auto c = spec.find (':'); const bool st = spec.substr (c + 1) == "stereo";
        FILE* f = fopen (spec.substr (0, c).c_str(), "rb"); if (! f) continue;
        std::vector<float> x; float b[4096]; size_t k; while ((k = fread (b, 4, 4096, f)) > 0) x.insert (x.end(), b, b + k); fclose (f);
        std::vector<float> L, R;
        if (st) for (size_t i = 0; i + 1 < x.size(); i += 2) { L.push_back (x[i]); R.push_back (x[i + 1]); } else { L = x; R = x; }
        auto A = stretch::Analysis::analyze (L.data(), R.data(), (int) L.size(), 44100, nullptr, 60, false);
        std::vector<float> mono (L.size()); for (size_t i = 0; i < L.size(); ++i) mono[i] = 0.5f * (L[i] + R[i]);
        const double per = A->beat.period / 4.0, fb = A->beat.firstBeat;
        for (size_t i = 0; i < A->onsets.size(); ++i)
        {
            const double p = A->onsets[i];
            if (per <= 1 || std::abs (p - (fb + std::round ((p - fb) / per) * per)) >= 0.012 * 44100) continue;
            float fe[ml::kOnsetFeatures];
            ml::onsetFeatures (mono.data(), (int) mono.size(), p, 44100, A->onsetStrength[i], fe);
            for (float v : fe) fprintf (fo, "%g,", v);
            fprintf (fo, "1\n"); ++n;
        }
    }
    fclose (fo); printf ("%d real positives\n", n);
}
