// SGBeatNet vs the classic DSP tracker on held-out generated music (gen_data ... dir) - beat F (+-70 ms),
// downbeat F, tempo accuracy (steady clips), median timing error at matched beats.
#include "SGStretch.h"
#include <cstdio>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
using namespace sg::stretch;
static double fmeasure (const std::vector<double>& est, const std::vector<double>& ref, double tol, std::vector<double>* err = nullptr)
{
    if (ref.empty()) return est.empty() ? 1.0 : 0.0;
    std::vector<bool> used (ref.size(), false); int tp = 0;
    for (double e : est)
    {
        int bi = -1; double bd = tol;
        for (size_t i = 0; i < ref.size(); ++i) if (! used[i] && std::abs (e - ref[i]) <= bd) { bd = std::abs (e - ref[i]); bi = (int) i; }
        if (bi >= 0) { used[(size_t) bi] = true; ++tp; if (err) err->push_back (std::abs (e - ref[(size_t) bi])); }
    }
    const double p = est.empty() ? 0 : (double) tp / est.size(), r = (double) tp / ref.size();
    return p + r > 0 ? 2 * p * r / (p + r) : 0.0;
}
int main (int argc, char** argv)
{
    const std::string dir = argv[1]; const int n = atoi (argv[2]);
    const float sr = 44100.0f;
    for (int mode = 0; mode < 2; ++mode)
    {
        neuralBeats() = mode == 1;
        double F = 0, Fd = 0, tAcc = 0; int nSteady = 0, nd = 0, kinds[3] = {}; double Fk[3] = {}, m3 = 0; int n3 = 0;
        std::vector<double> errs;
        for (int c = 0; c < n; ++c)
        {
            char nm[512]; std::snprintf (nm, sizeof nm, "%s/clip%04d.f32", dir.c_str(), c);
            std::FILE* f = std::fopen (nm, "rb"); if (! f) continue;
            std::fseek (f, 0, SEEK_END); const long bytes = std::ftell (f); std::fseek (f, 0, SEEK_SET);
            std::vector<float> x ((size_t) bytes / 4); std::fread (x.data(), 4, x.size(), f); std::fclose (f);
            std::snprintf (nm, sizeof nm, "%s/clip%04d.txt", dir.c_str(), c);
            f = std::fopen (nm, "r"); int M, kind; double bpm; std::fscanf (f, "%d %d %lf", &M, &kind, &bpm);
            std::vector<double> ref, refD; double t; int p;
            while (std::fscanf (f, "%lf %d", &t, &p) == 2) { ref.push_back (t); if (p == 1) refD.push_back (t); }
            std::fclose (f);
            const auto bi = detectBeats (x.data(), x.data(), (int) x.size(), sr);
            std::vector<double> est; for (double b : bi.beats) est.push_back (b / sr);
            std::vector<double> estD; for (double b : bi.downbeats) estD.push_back (b / sr);
            const double fb = fmeasure (est, ref, 0.07, &errs);
            F += fb; Fk[kind] += fb; ++kinds[kind];
            if (! refD.empty()) { Fd += fmeasure (estD, refD, 0.07); ++nd; }
            if (M == 3) { m3 += bi.beatsPerBar == 3; ++n3; }
            if (kind == 0) { ++nSteady; tAcc += std::abs (bi.bpm / bpm - 1) < 0.02; }
        }
        std::sort (errs.begin(), errs.end());
        std::printf ("%-7s beatF %.3f [steady %.3f ramp %.3f step %.3f]  downbeatF %.3f  3/4 found %d/%d  tempo(steady) %.1f %%  timing median %.1f ms p90 %.1f ms\n",
                     mode ? "NEURAL" : "DSP", F / n, Fk[0] / std::max (1, kinds[0]), Fk[1] / std::max (1, kinds[1]), Fk[2] / std::max (1, kinds[2]),
                     nd ? Fd / nd : 0.0, (int) m3, n3, 100.0 * tAcc / std::max (1, nSteady),
                     errs.empty() ? 0 : 1000 * errs[errs.size() / 2], errs.empty() ? 0 : 1000 * errs[errs.size() * 9 / 10]);
    }
}
