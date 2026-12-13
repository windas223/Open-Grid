#include "SGDspNeuralDiscovery.h"
#include "SGCppNode.h"
#include <cstdio>
#include <fstream>
#include <random>

int main (int argc, char** argv)
{
    using namespace sg::inverse;
    std::mt19937 rng (197);
    std::vector<float> x (12000), y (x.size());
    for (auto& sample : x) sample = float (int (rng() % 2049) - 1024) / 3072;
    const Coefficients fixture { 0.28, -0.12, 0.66 };
    double older = 0, previous = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        older = fixture[0] * x[i] + fixture[1] * previous + fixture[2] * older;
        previous = x[i];
        y[i] = float (older);
    }
    const Coefficients c { .37, -.08, .58 };
    const auto analytical = evaluate (x, y, c, 40, 1800);
    double largest = 0;
    for (int i = 0; i < 3; ++i)
    {
        auto p = c, m = c;
        p[i] += 1e-6; m[i] -= 1e-6;
        const double finite = (evaluate (x, y, p, 40, 1800).error - evaluate (x, y, m, 40, 1800).error) / 2e-6;
        largest = std::max (largest, std::abs (analytical.gradient[i] - finite) / std::max (1., std::abs (finite)));
    }
    const auto recovered = fit (x, y, [] { return false; });
    std::printf ("Gradient relative error %.3g; IIR held-out residual %.2f -> %.2f dBr\n",
        largest, recovered.baselineDb, recovered.validationDb);
    if (! recovered.valid || recovered.fir || recovered.validationDb > -130 || largest > 1e-7) return 1;
    const auto code = source (recovered, false);
    auto make = [&]() -> std::unique_ptr<sg::Node>
    {
        auto n = sg::Registry::get().create ("script");
        auto* script = dynamic_cast<sg::ScriptNode*> (n.get());
        if (! script || ! script->applySource (code)->ok()) return {};
        return n;
    };
    auto node = make();
    const auto cpp = source (recovered, true);
    const auto declarations = sg::cpp::parse (cpp);
    if (! node || ! declarations.ok()) return 2;
    if (argc > 1) std::ofstream (argv[1], std::ios::binary) << sg::cpp::generate (cpp, declarations, false);
    sg::bench::detail::Rig rig (std::move (node), 48000);
    rig.render (int (x.size()), [&x] (int64_t i) { return x[size_t (i)]; });
    double err = 0, energy = 0;
    for (size_t i = x.size() * 4 / 5; i < x.size(); ++i)
    {
        err += std::pow (double (rig.L[i]) - y[i], 2);
        energy += double (y[i]) * y[i];
    }
    const double scriptedDb = 10 * std::log10 (std::max (1e-30, err / energy));
    const auto bench = sg::bench::run (make, { 48000, true });
    std::printf ("Script held-out residual %.2f dBr; %.1f ns/sample; latency %.1f samples; %s\n",
        scriptedDb, bench.nsPerSample, bench.latency, bench.headline.c_str());
    if (scriptedDb > -125 || bench.fails != 0 || bench.results.empty()) return 3;
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.65f * x[i] - (i ? 0.15f * x[i - 1] : 0);
    const auto simpler = fit (x, y, [] { return false; });
    std::printf ("FIR selected: %d, %.2f dBr; cancellation rejected: %d\n", int (simpler.fir), simpler.validationDb,
        int (! fit (x, y, [] { return true; }).valid));
    if (! simpler.valid || ! simpler.fir || fit (x, y, [] { return true; }).valid) return 4;
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = 0.2f * x[i] + (i >= 12 ? 0.3f * x[i - 12] : 0.0f);
    const auto longer = fit (x, y, [] { return false; });
    if (! longer.valid || longer.finite.terms != 1 || longer.finite.taps != 16 || longer.validationDb > -120) return 5;

    for (size_t i = 0; i < x.size(); ++i)
    {
        const double now = x[i], delayed = i >= 5 ? x[i - 5] : 0.0;
        y[i] = float (0.25 * now - 0.4 * now * now + 0.8 * delayed * delayed * delayed);
    }
    const auto nonlinear = fit (x, y, [] { return false; });
    std::printf ("FIR-%d residual %.2f dBr; Hammerstein %d branches x %d taps, %.2f dBr\n",
                 longer.finite.taps, longer.validationDb, nonlinear.finite.terms,
                 nonlinear.finite.taps, nonlinear.validationDb);
    if (! nonlinear.valid || nonlinear.finite.taps != 8 || nonlinear.finite.terms != 3 || nonlinear.validationDb > -115) return 6;
    const auto nonlinearCpp = sg::cpp::parse (source (nonlinear, true));
    auto fittedNode = sg::Registry::get().create ("script");
    auto* scripted = dynamic_cast<sg::ScriptNode*> (fittedNode.get());
    if (! nonlinearCpp.ok() || scripted == nullptr || ! scripted->applySource (source (nonlinear, false))->ok()) return 7;
    sg::bench::detail::Rig shifted (std::move (fittedNode), 48000);
    shifted.render (int (x.size()), [&x] (int64_t i) { return x[size_t (i)]; });
    double e = 0;
    for (size_t i = 0; i < x.size(); ++i) e = std::max (e, std::abs (double (shifted.L[i]) - y[i]));
    if (e >= 1e-5) return 8;

    using namespace sg::neuraldiscovery;
    Model fixtureNetwork;
    fixtureNetwork.shape = { 2, 4, true };
    fixtureNetwork.base = { 0.18, -0.07, 0.52 };
    fixtureNetwork.weights = { 2.4, 1.15, 0.42, 0.6, 1.7, -1.3, -0.25, -0.28 };
    previous = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        x[i] *= 2.8f;
        const auto& base = fixtureNetwork.base;
        previous = base[0] * x[i] + base[1] * (i > 0 ? x[i - 1] : 0) + base[2] * previous;
        y[i] = float (previous + residual (fixtureNetwork, x[i], i >= 4 ? x[i - 4] : 0.0));
    }

    Weights analyticalResidual;
    residual (fixtureNetwork, 0.2, -0.3, &analyticalResidual);
    for (size_t j = 0; j < 8; ++j)
    {
        auto plus = fixtureNetwork, minus = fixtureNetwork;
        plus.weights[j] += 1e-6;
        minus.weights[j] -= 1e-6;
        const double numerical = (residual (plus, 0.2, -0.3) - residual (minus, 0.2, -0.3)) / 2e-6;
        if (std::abs (numerical - analyticalResidual[j]) > 1e-8) return 9;
    }
    const auto math = fit (x, y, [] { return false; });
    const auto priority = [] (const Architecture&) { return 0.0f; };
    const auto hybrid = discover (x, y, math, [] { return false; }, priority);
    if (! hybrid.valid || discover (x, y, math, [] { return true; }, priority).valid) return 10;

    const auto script = source (hybrid, false);
    const auto native = source (hybrid, true);
    auto module = sg::Registry::get().create ("script");
    auto* programNode = dynamic_cast<sg::ScriptNode*> (module.get());
    if (! sg::cpp::parse (native).ok() || programNode == nullptr || ! programNode->applySource (script)->ok()) return 11;
    sg::bench::detail::Rig network (std::move (module), 48000);
    network.render (int (x.size()), [&x] (int64_t i) { return x[size_t (i)]; });
    auto otherModule = sg::Registry::get().create ("script");
    auto* otherProgram = dynamic_cast<sg::ScriptNode*> (otherModule.get());
    if (otherProgram == nullptr || ! otherProgram->applySource (script)->ok()) return 12;
    sg::bench::detail::Rig otherBlock (std::move (otherModule), 48000);
    otherBlock.B = 17;
    otherBlock.render (int (x.size()), [&x] (int64_t i) { return x[size_t (i)]; });
    double base = 0;
    double worstDifference = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        base = hybrid.base[0] * x[i] + hybrid.base[1] * (i > 0 ? x[i - 1] : 0) + hybrid.base[2] * base;
        const size_t d = size_t (hybrid.shape.dilation);
        const double expected = base + residual (hybrid, x[i], i >= d ? x[i - d] : 0.0);
        worstDifference = std::max (worstDifference, std::abs (expected - network.L[i]));
        if (std::abs (network.L[i] - network.R[i]) > 1e-6f
            || std::abs (network.L[i] - otherBlock.L[i]) > 1e-6f) return 13;
    }
    std::printf ("Hybrid %d units, delay %d, held-out %.2f -> %.2f dBr, Script max error %.3g\n",
        hybrid.shape.units, hybrid.shape.dilation, hybrid.mathDb, hybrid.heldOutDb, worstDifference);
    return worstDifference < 1e-5 ? 0 : 14;
}
