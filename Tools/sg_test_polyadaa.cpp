#include "SGPolyADAA.h"
#include "SGBench.h"
#include "SGCppNode.h"
#include "SGEngine.h"

#include <chrono>
#include <complex>
#include <cstdio>
#include <limits>
#include <fstream>

using namespace sg::polyadaa;
constexpr int points = 1024;
constexpr int fundamental = 173;
constexpr double pi = std::numbers::pi;

double db (double amplitude) { return 20.0 * std::log10 (std::max (amplitude, 1e-16)); }
double tone (int n, int factor, int bin, double level)
{
    return level * std::sin (2 * pi * bin * n / (points * factor));
}

double lagrange (const double* x, double t, int first, int last)
{
    double value = 0;
    for (int j = first; j <= last; ++j)
    {
        double basis = 1.0;
        for (int k = first; k <= last; ++k)
            if (k != j) basis *= (t - k) / (j - k);
        value += basis * x[j + 1];
    }
    return value;
}

double reference (int n, Quality quality, Mode mode)
{
    constexpr int subdivisions = 4096;
    double x[5];
    for (int j = 0; j < 5; ++j) x[j] = tone (n - 4 + j, 1, fundamental, 2.0);
    const bool cubic = quality != Quality::quadratic;
    const bool tri = quality == Quality::cubicTriangle;
    const auto left = [&] (double t) { return transfer (lagrange (x, t, -1, cubic ? 2 : 1), 0.25, mode); };
    const auto right = [&] (double t) { return transfer (lagrange (x + 1, t, cubic ? -1 : 0, 2), 0.25, mode); };
    double total = 0;
    for (int j = 0; j < subdivisions; ++j)
    {
        const double t = (j + 0.5) / subdivisions;
        total += tri ? t * left (t) + (1 - t) * right (t)
                     : 0.5 * (left (0.5 + 0.5 * t) + right (0.5 * t));
    }
    return total / subdivisions;
}

struct Metrics { double alias, dc, response, highResponse, cpu; };

Metrics measure (const Kernel& kernel, int sr, int factor, Quality quality, Mode mode, double gain, int toneBin = fundamental)
{
    const int size = points * factor;
    const int bin = int (std::round (toneBin * 48000.0 / sr));
    constexpr int low = 11, high = 461;
    State state, lowState, highState;
    std::vector<double> data (size);
    for (int n = -8; n < 0; ++n)
        state.process (kernel, tone (n, factor, bin, 1), gain, 0.25, 1, mode, quality);
    const auto start = std::chrono::steady_clock::now();
    for (int n = 0; n < size * 16; ++n)
        data[n % size] = state.process (kernel, tone (n % size, factor, bin, 1), gain, 0.25, 1, mode, quality);
    const double cpu = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count() / (points * 16);
    double aliasPower = 0, signalPower = 0, dc = 0;
    // Ideal periodic low-pass decimation: measure only bins below the base-rate Nyquist.
    for (int k = 0; k < points / 2; ++k)
    {
        std::complex<double> sum {};
        const auto step = std::polar (1.0, -2 * pi * k / size);
        std::complex<double> phase { 1, 0 };
        for (double v : data) { sum += phase * v; phase *= step; }
        const double power = std::norm (sum / double (size));
        if (k == 0) dc = std::abs (sum.real() / size);
        else if (k % bin == 0) signalPower += power;
        else aliasPower += power;
    }
    const auto response = [&] (State& s, int b)
    {
        double sine = 0, cosine = 0;
        for (int n = -8; n < size; ++n)
        {
            const double y = s.process (kernel, tone (n, factor, b, 0.001), 1, 0, 1, Mode::polynomial, quality);
            if (n >= 0)
            {
                sine += y * tone (n, factor, b, 1);
                cosine += y * std::cos (2 * pi * b * n / size);
            }
        }
        return db (std::hypot (sine, cosine) * 2000 / size);
    };
    return { db (std::sqrt (aliasPower / std::max (signalPower, 1e-32))), dc, response (lowState, low), response (highState, high), cpu };
}

bool measureMacros()
{
    bool ok = true;
    constexpr int block = 128;
    for (int sr : { 48000, 96000 })
        for (int setting = 1; setting <= 4; ++setting)
        {
            sg::Engine engine (1);
            engine.prepare (sr, block);
            sg::Patch patch;
            const int inId = patch.add ("audio_in", 0, 0)->id;
            const int outId = patch.add ("audio_out", 0, 0)->id;
            auto* group = patch.add ("group", 0, 0);
            const int groupId = group->id;
            group->node->setParam (0, float (setting));
            auto* groupIn = patch.add ("group_in", 0, 0);
            const int gi = groupIn->id;
            groupIn->parent = groupId;
            auto* groupOut = patch.add ("group_out", 0, 0);
            const int go = groupOut->id;
            groupOut->parent = groupId;
            auto* module = patch.add ("polyadaa", 0, 0);
            const int node = module->id;
            module->parent = groupId;
            module->global = true;
            module->node->setParam (2, 0.0f);
            module->node->snapSmoothing();
            patch.refreshGroup (groupId);
            patch.connect (gi, 0, node, 0);
            patch.connect (node, 0, go, 0);
            patch.connect (inId, 0, groupId, 0);
            patch.connect (groupId, 0, outId, 0);
            engine.rebuild (patch);

            std::array<float, block * 32> ir {};
            std::array<float, block> input {}, left {}, right {};
            const float* inputs[] { input.data(), input.data() };
            float* outputs[] { left.data(), right.data() };
            for (int i = 0; i < 32; ++i)
            {
                input[0] = i == 0 ? 0.5f : 0.0f;
                engine.process (outputs, 2, inputs, 2, inputs, 2, block, nullptr, 0);
                std::copy (left.begin(), left.end(), ir.begin() + i * block);
            }
            const int measured = int (std::distance (ir.begin(), std::max_element (ir.begin(), ir.end())));
            const int declared = engine.pathLatency();
            // Engine::pathLatency currently adds node delays without converting Macro sample rates.
            ok &= std::abs (measured - declared) <= latency && ir[measured] > 0.1f;

            patch.find (node)->node->setParam (2, 1.0f);
            patch.find (node)->node->setParam (3, 2.0f);
            patch.find (node)->node->setParam (4, 1.0f);
            const int bin = int (std::round (fundamental * 48000.0 / sr));
            const auto start = std::chrono::steady_clock::now();
            std::array<double, points> signal {};
            constexpr int blocks = 256;
            for (int i = 0; i < blocks; ++i)
            {
                for (int j = 0; j < block; ++j)
                    input[j] = static_cast<float> (tone (i * block + j, 1, bin, 1.0));
                engine.process (outputs, 2, inputs, 2, inputs, 2, block, nullptr, 0);
                for (int j = 0; j < block; ++j)
                    signal[(i * block + j) % points] = left[j];
            }
            const auto ns = std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count()
                          / (blocks * block);
            double inBand = 0.0, alias = 0.0;
            for (int k = 1; k < points / 2; ++k)
            {
                std::complex<double> sum {}, phase { 1, 0 };
                const auto step = std::polar (1.0, -2 * pi * k / points);
                for (double v : signal) { sum += phase * v; phase *= step; }
                if (k % bin == 0) inBand += std::norm (sum);
                else alias += std::norm (sum);
            }
            ok &= std::isfinite (alias) && inBand > 1.0;
            std::printf ("Macro %d Hz %dx: %.1f ns/host frame (stereo graph), alias %.2f dBc, impulse peak %d, reported %d samples\n",
                         sr, 1 << setting, ns, db (std::sqrt (alias / std::max (inBand, 1e-32))), measured, declared);
        }
    return ok;
}

int main (int argc, char** argv)
{
    const Kernel kernel;
    bool ok = true;
    for (auto quality : { Quality::quadratic, Quality::cubic, Quality::cubicTriangle })
    {
        State impulse, steady, stressed;
        for (int i = 0; i < 8; ++i)
            ok &= impulse.process (kernel, i == 0 ? 0.5 : 0.0, 1, 0, 0, Mode::polynomial, quality) == (i == latency ? 0.5 : 0.0);
        for (int i = 0; i < 16; ++i)
        {
            const double y = steady.process (kernel, 0.25 + (i & 1) * 1e-15, 1, 0.25, 1, Mode::polynomial, quality);
            if (i >= 4) ok &= std::abs (y - transfer (0.25, 0.25, Mode::polynomial)) < 1e-13;
        }
        double peak = 0;
        for (int i = 0; i < 24000; ++i)
        {
            const double x = i % 43 == 0 ? std::numeric_limits<double>::infinity() : (i % 3 - 1) * 64.0;
            const double y = stressed.process (kernel, x, i & 1 ? 64 : 0, i % 3 - 1, i & 1,
                                                static_cast<Mode> (i % 4), quality);
            ok &= std::isfinite (y) && std::abs (y) <= 64.0 + 1e-10;
            peak = std::max (peak, std::abs (y));
        }
        std::printf ("quality=%d latency=%d samples modulation peak=%.6f\n", int (quality), latency, peak);
        for (auto mode : { Mode::softClip, Mode::saturation, Mode::fold, Mode::polynomial })
        {
            State s;
            double error = 0;
            for (int n = -8; n < 256; ++n)
            {
                const double y = s.process (kernel, tone (n, 1, fundamental, 1), 2, 0.25, 1, mode, quality);
                if (n >= 0) { const double e = y - reference (n, quality, mode); error += e * e; }
            }
            const double rms = std::sqrt (error / 256);
            ok &= rms < 0.07;
            std::printf ("  mode=%d quadrature error %.2f dBFS\n", int (mode), db (rms));
            for (int sr : { 44100, 48000, 96000, 192000 })
                for (int factor : { 1, 2, 4 })
                {
                    const auto m = measure (kernel, sr, factor, quality, mode, 2);
                    std::printf ("    %d %dx alias %.2f dBc, DC %.3g, response %.3f/%.3f dB, CPU %.1f ns/base sample\n",
                                 sr, factor, m.alias, m.dc, m.response, m.highResponse, m.cpu);
                }
        }
        const auto mild = measure (kernel, 48000, 1, quality, Mode::polynomial, 0.5, 31);
        std::printf ("  mild polynomial alias %.2f dBc\n", mild.alias);
    }
    if (auto native = sg::Registry::get().create ("polyadaa"))
    {
        native->prepare (48000.0f);
        native->setParam (2, 0.0f);
        native->snapSmoothing();
        ok &= native->latencySamples() == latency;
        float left = 1.0f, zero = 0.0f, outL = 0.0f, outR = 0.0f;
        const float* in[] { &left, &zero, &zero, &zero, &zero, &zero, &zero, &zero };
        float* out[] { &outL, &outR };
        sg::Ctx ctx;
        ctx.n = 1;
        for (int i = 0; i < 5; ++i)
        {
            ctx.voice = 0;
            native->process (ctx, in, out);
            ok &= outL == (i == latency ? 1.0f : 0.0f) && outR == 0.0f;
            left = 0.0f;
            ctx.voice = 1;
            native->process (ctx, in, out);
            ok &= outL == 0.0f && outR == 0.0f;
        }
    }
    else ok = false;
    ok &= measureMacros();
    const auto report = sg::bench::run ([] { return sg::Registry::get().create ("polyadaa"); }, { 48000.0f, true });
    std::printf ("Open Grid DSP Test Bench: %s\n", report.text().c_str());
    ok &= !report.results.empty() && !report.generator && std::abs (report.latency - latency) <= 0.5f;
    const std::string src = R"CPP(
SG_NAME ("PolyADAA API test")
SG_INPUT (audio, In)
SG_OUTPUT (audio, Out)
struct Voice { sg::polyadaa::State shape; };
const sg::polyadaa::Kernel kernel;
void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params&, int n)
{
    for (int i = 0; i < n; ++i)
        out.Out[i] = static_cast<float> (v.shape.process (kernel, in.In[i], 1.0, 0.25, 1.0,
            sg::polyadaa::Mode::softClip, sg::polyadaa::Quality::cubic));
}
)CPP";
    const auto generated = sg::cpp::generate (src, sg::cpp::parse (src), false);
    ok &= generated.find ("namespace sg::polyadaa") != std::string::npos;
    if (argc == 2)
        std::ofstream (argv[1], std::ios::binary) << generated;
    return ok ? 0 : 1;
}
