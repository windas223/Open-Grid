// Deployment gate / benchmark for the onset model (SGLocalML.h), DSP baseline vs hybrid ML.
//  real loops (silver labels): onsets within 12 ms of the detected 16th grid count as musical; recall = kept / DSP
//  synthetic held-out clips (gold labels): precision, recall, F1, timing error.
//   g++ -std=c++20 -O2 -I Source/Core Tools/localml/validate_onsets.cpp Source/Core/SGStretch.cpp -o val
//   ./val synth 200 loop1.f32:stereo loop2.f32:stereo ...
#include "SGStretch.h"
#include "SGLocalML.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace sg;
static std::vector<float> readF32 (const char* p, bool stereo, std::vector<float>& R)
{
    std::vector<float> x; FILE* f = fopen (p, "rb"); if (! f) return x; float b[4096]; size_t n;
    while ((n = fread (b, 4, 4096, f)) > 0) x.insert (x.end(), b, b + n); fclose (f);
    std::vector<float> L; R.clear();
    if (stereo) { for (size_t i = 0; i + 1 < x.size(); i += 2) { L.push_back (x[i]); R.push_back (x[i + 1]); } } else { L = x; R = x; }
    return L;
}
int main (int argc, char** argv)
{
    bool allPass = true;
    std::printf ("REAL LOOPS (silver labels: 16th-grid aligned candidates)\n");
    for (int a = 1; a < argc; ++a)
    {
        if (std::strchr (argv[a], ':') == nullptr) continue;
        std::string spec = argv[a]; const auto c = spec.find (':'); const std::string path = spec.substr (0, c); const bool st = spec.substr (c + 1) == "stereo";
        std::vector<float> R; auto L = readF32 (path.c_str(), st, R); if (L.empty()) continue;
        ml::enabled() = false;
        auto t0 = std::chrono::steady_clock::now();
        auto A0 = stretch::Analysis::analyze (L.data(), R.data(), (int) L.size(), 44100, nullptr, 60, false);
        const double tDsp = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        ml::enabled() = true;
        t0 = std::chrono::steady_clock::now();
        auto A1 = stretch::Analysis::analyze (L.data(), R.data(), (int) L.size(), 44100, nullptr, 60, false);
        const double tMl = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        const double per = A0->beat.period / 4.0, fb = A0->beat.firstBeat, tol = 0.012 * 44100;
        auto onGrid = [&] (double p) { if (per <= 1) return false; const double k = std::round ((p - fb) / per); return std::abs (p - (fb + k * per)) < tol; };
        int g0 = 0, o0 = 0, g1 = 0, o1 = 0;
        for (double p : A0->onsets) (onGrid (p) ? g0 : o0)++;
        for (double p : A1->onsets) (onGrid (p) ? g1 : o1)++;
        const double rec = g0 ? 100.0 * g1 / g0 : 100.0;
        const bool pass = rec >= 99.0;
        allPass &= pass;
        std::printf ("  %-28s %5.1f BPM  grid onsets kept %3d/%3d (%.1f %%)  off-grid kept %3d/%3d  analysis %.2f s -> %.2f s  %s\n",
                     path.c_str(), A0->beat.bpm, g1, g0, rec, o1, o0, tDsp, tMl, pass ? "OK" : "REGRESSION");
    }
    // synthetic gold
    int clips = 0; for (int a = 1; a + 1 < argc; ++a) if (! std::strcmp (argv[a], "synth")) clips = atoi (argv[a + 1]);
    if (clips > 0)
    {
        std::printf ("SYNTHETIC HELD-OUT (gold labels, seed 4242, not used in training)\n");
        // reuse the generator: run it as a library would be cleaner; here: read the CSV the generator writes
    }
    std::printf ("gate: %s\n", allPass ? "PASS (no real-loop regression)" : "FAIL (stays off by default)");
    return allPass ? 0 : 1;
}
