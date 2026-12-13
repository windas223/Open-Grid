#include "SGFilterLab.h"
#include "SGBench.h"
#include <cstdio>

int main()
{
    using namespace sg::filterlab;
    bool ok = true;
    Svf a;
    Circuit b;
    double error = 0, power = 0;
    for (int i = 0; i < 8192; ++i)
    {
        const double x = std::sin (0.113 * i) + 0.2 * std::sin (1.33 * i);
        const auto ay = a.tick (x, 0.32, 0.9);
        const auto by = b.tick (x, 0.32, 0.9);
        for (int j = 0; j < 3; ++j) { error += (ay[j] - by[j]) * (ay[j] - by[j]); power += ay[j] * ay[j]; }
    }
    const double residual = 10 * std::log10 (error / power);
    std::printf ("FP64 constant-coefficient RLC / independent state-space residual %.2f dBr\n", residual);
    ok &= residual < -130;
    auto test = [&]<Model m> (const char* id)
    {
        double peak = 0;
        for (const double rate : { 44100., 48000., 96000., 192000., 1536000. })
        {
            State s;
            for (int i = 0; i < 32768; ++i)
            {
                const double x = std::sin (i * 0.381);
                const double y = s.process<m> (x, 5 + ((i * 47) % 32171), (i % 100) * 0.01, (i % 73) / 72., rate);
                ok &= std::isfinite (y);
                peak = std::max (peak, std::abs (y));
            }
        }
        ok &= peak < 32;
        const auto report = sg::bench::run ([id] { return sg::Registry::get().create (id); }, { 48000, true });
        ok &= !report.results.empty();
        std::printf ("%s: modulation stress peak %.3f, Bench %s, %.1f ns/sample\n",
                     id, peak, report.headline.c_str(), report.nsPerSample);
    };
    test.operator()<Model::certifiedSvf> ("svf_cqlf");
    test.operator()<Model::rlc> ("wdf_rlc");
    test.operator()<Model::fractal> ("fractal_resonance");
    test.operator()<Model::temporal> ("temporal_morph");
    test.operator()<Model::phase> ("phase_dimension");
    return ok ? 0 : 1;
}
