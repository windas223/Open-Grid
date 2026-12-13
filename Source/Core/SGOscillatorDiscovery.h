#pragma once

#include "SGDspDiscoveryModes.h"
#include "SGDspProduct.h"
#include "SGOscTools.h"
#include <map>

namespace sg::discovery::graph::oscillator
{
constexpr double tau = 6.2831853071795864769;
inline bool recurrent(const Genome &g)
{
    return std::any_of(g.instructions.begin(), g.instructions.end(), [](const Instruction &n)
                       { return n.kind == Kind::history || (n.kind == Kind::operation && stateful(n.op)); });
}

// Distil a cycle from two registered modules. The first drives the audio inputs
// of the second. Its output is projected onto phase-domain Cartesian genes.
inline Genome moduleSeed(std::mt19937 &rng, const std::vector<std::string> &sources,
                         const std::vector<lab::Operation> &catalog, std::set<std::string> &dependencies)
{
    if (sources.empty() || catalog.empty())
        return {};
    const auto &sourceId = sources[rng() % sources.size()];
    auto sourceNode = Registry::get().create(sourceId);
    if (!sourceNode)
        return {};
    constexpr int period = 128, frames = 16 * period;
    bench::detail::Rig carrier(std::move(sourceNode), 440.0f * period);
    carrier.noteOn(69);
    carrier.render(frames, {});
    std::vector<std::vector<float>> buses{std::move(carrier.L)};
    dependencies.insert("Module: " + sourceId);
    // Each stage may tap any earlier output. Add and ring modulation
    // allow parallel branches as well as serial signal flow.
    const size_t stages = 1 + rng() % lab::maximumOperations;
    for (size_t stage = 0; stage < stages; ++stage)
    {
        const auto &operation = catalog[rng() % catalog.size()];
        auto processor = Registry::get().create(operation.type);
        if (!processor)
            return {};
        for (int i = 0; i < processor->numParams(); ++i)
        {
            const auto &param = processor->spec.params[size_t(i)];
            if (!param.isChoice() && !param.isInt && rng() % 4 == 0)
                processor->setParam(i, param.fromNorm(float(rng() % 1001) / 1000));
        }
        bench::detail::Rig shape(std::move(processor), carrier.sr);
        shape.noteOn(69);
        shape.outPort = operation.output;
        const auto &a = buses.back();
        const auto &b = buses[rng() % buses.size()];
        const auto mode = rng() % 3;
        shape.render(frames,
                     [&](int64_t t)
                     {
                         const auto i = size_t(t);
                         return mode == 0 ? a[i] : mode == 1 ? 0.5f * (a[i] + b[i]) : a[i] * b[i];
                     });
        dependencies.insert("Module: " + operation.type);
        buses.push_back(std::move(shape.L));
    }
    const auto &wave = buses.back();
    double inputPower = 0, outputPower = 0, cross = 0, drift = 0;
    for (int t = frames - period; t < frames; ++t)
    {
        double x = buses.front()[size_t(t)], y = wave[size_t(t)];
        inputPower += x * x;
        outputPower += y * y;
        cross += x * y;
        drift += std::pow(y - wave[size_t(t - period)], 2);
    }
    if (outputPower < 1e-6 || drift > 0.02 * outputPower || cross * cross > 0.998 * inputPower * outputPower)
        return {};
    Genome g;
    g.inputs = {Domain::signal}; // phase in turns
    const auto constant = [&](double value)
    { return append(g, {Kind::constant, Op::sum, Domain::signal, 0, 0, value}); };
    const auto op = [&](Op f, size_t a, size_t b = 0) { return append(g, {Kind::operation, f, Domain::signal, a, b}); };
    size_t sum = constant(0);
    double represented = 0;
    for (int k = 1; k <= 32; ++k)
    {
        double real = 0, imag = 0;
        for (int t = 0; t < period; ++t)
        {
            const double x = wave[size_t(frames - period + t)];
            if (!std::isfinite(x))
                return {};
            real += x * std::cos(tau * k * t / period);
            imag += x * std::sin(tau * k * t / period);
        }
        const double magnitude = 2 * std::hypot(real, imag) / period;
        if (magnitude < 0.001)
            continue;
        represented += 0.5 * period * magnitude * magnitude;
        const auto angle = op(Op::sum, op(Op::product, 0, constant(tau * k)), constant(std::atan2(real, imag)));
        sum = op(Op::sum, sum, op(Op::product, constant(magnitude), op(Op::sine, angle)));
    }
    if (represented < 0.99 * outputPower)
        return {};
    g.outputs = {sum};
    return g;
}

// Two delayed quadratures form a damped rotating mode. The excitation
// equation and the observed projection are inherited and mutated as normal genes.
inline Genome resonantSeed(std::mt19937 &rng)
{
    auto g = scratchSeed(rng);
    const auto drive = g.outputs.front();
    const auto x = append(g, {Kind::history}), y = append(g, {Kind::history});
    const auto weight = [&](double value, double lo, double hi)
    {
        const auto i = g.parameters.size();
        g.parameters.push_back({value, lo, hi});
        return append(g, {Kind::parameter, Op::sum, Domain::signal, i});
    };
    const auto op = [&](Op f, size_t a, size_t b = 0) { return append(g, {Kind::operation, f, Domain::signal, a, b}); };
    const auto angle = weight(0.01 + 0.001 * (rng() % 250), 0.002, 0.4);
    const auto quarter = append(g, {Kind::constant, Op::sum, Domain::signal, 0, 0, tau / 4});
    const auto c = op(Op::sine, op(Op::sum, angle, quarter)), s = op(Op::sine, angle);
    const auto loss = weight(0.91 + 0.001 * (rng() % 80), 0.75, 0.998);
    const auto strike = op(Op::product, drive, weight(0.04, 0.01, 0.10));
    const auto nx =
        op(Op::sum, strike, op(Op::product, loss, op(Op::difference, op(Op::product, c, x), op(Op::product, s, y))));
    const auto ny = op(Op::product, loss, op(Op::sum, op(Op::product, s, x), op(Op::product, c, y)));
    g.instructions[x - g.inputs.size()].a = nx;
    g.instructions[y - g.inputs.size()].a = ny;
    g.outputs = {op(Op::saturate, op(Op::sum, drive, rng() % 2 ? nx : ny))};
    return g;
}

struct Spectrum
{
    std::vector<double> cosine, sine;
    double rms = 0, brightness = 0, residual = 0;
};

using Transform = std::function<bool(std::span<const double>, std::span<std::complex<double>>)>;
inline std::optional<Spectrum> spectrumOf(std::vector<double> cycle, const Transform &accelerated = {})
{
    const int frames = int(cycle.size());
    if (frames < 128 || frames > 16384 || (frames & (frames - 1)) != 0)
        return {};
    Spectrum result;
    double mean = std::accumulate(cycle.begin(), cycle.end(), 0.0);
    mean /= frames;
    double energy = 0, reconstructed = 0, weighted = 0;
    for (double &x : cycle)
    {
        x -= mean;
        energy += x * x / frames;
    }
    if (!std::isfinite(energy) || energy < 1e-6)
        return {};
    result.rms = std::sqrt(energy);
    std::vector<std::complex<double>> bins(static_cast<size_t>(frames));
    if (!accelerated || !accelerated(cycle, bins))
    {
        std::vector<std::complex<float>> scratch(cycle.size());
        for (int t = 0; t < frames; ++t)
            scratch[size_t(t)] = float(cycle[size_t(t)]);
        FFT::get(frames).perform(scratch.data(), false);
        std::copy(scratch.begin(), scratch.end(), bins.begin());
    }
    for (int k = 1; k <= 48; ++k)
    {
        const double c = 2.0 * bins[size_t(k)].real() / frames;
        const double s = -2.0 * bins[size_t(k)].imag() / frames;
        const double power = (c * c + s * s) * 0.5;
        result.cosine.push_back(c);
        result.sine.push_back(s);
        reconstructed += power;
        weighted += power * std::log2(double(k));
    }
    result.brightness = weighted / energy;
    result.residual = std::max(0.0, 1.0 - reconstructed / energy);
    return result;
}

inline std::optional<Spectrum> analyse(const Genome &g, int frames)
{
    if (!g.valid() || g.inputs.size() != 1 || g.outputs.size() != 1 || frames < 128)
        return {};
    Voice voice(g);
    std::array<Tangent, 1> out;
    std::vector<double> cycle(size_t(frames), 0.0);
    for (int t = 0; t < frames; ++t)
    {
        if (!voice.step(g, std::array{double(t) / frames}, out) || std::abs(out[0].value) > 8)
            return {};
        cycle[size_t(t)] = out[0].value;
    }
    return spectrumOf(std::move(cycle));
}

// Conventional periodic spectra serve only as exclusion references.
inline bool conventional(const Spectrum &s)
{
    for (int reference = 0; reference < 4; ++reference)
    {
        double dot = 0, energy = 0, norm = 0;
        for (size_t j = 0; j < s.cosine.size(); ++j)
        {
            const double k = double(j + 1), mag = std::hypot(s.cosine[j], s.sine[j]);
            const double ref = reference == 0   ? double(j == 0)
                               : reference == 1 ? 1 / k
                                                : (j % 2 == 0 ? (reference == 2 ? 1 / k : 1 / (k * k)) : 0);
            dot += ref * mag;
            energy += mag * mag;
            norm += ref * ref;
        }
        if (energy > 0 && dot * dot > 0.998 * energy * norm)
            return true;
    }
    return false;
}

inline Fingerprint spectralFitness(const std::optional<Spectrum> &s)
{
    if (!s || s->brightness < 0.015)
        return {};
    return {s->rms * s->rms, s->brightness / 4, std::min(24.0, 4 + 8 * s->brightness) / (1 + 8 * s->residual), true};
}

inline Fingerprint fitness(const Genome &g, const research::ScoutSignals &)
{
    return spectralFitness(analyse(g, 2 * research::scoutFrames));
}

struct Product
{
    std::string script, cpp, title, documentation;
    std::vector<int> controls;
};

inline std::string architecture(const Genome &g)
{
    const auto reg = [](size_t index) { return "r" + std::to_string(index + 1); };
    std::string description = "r1 is phase in turns. ";
    for (size_t i = 0; i < g.instructions.size(); ++i)
    {
        const auto &n = g.instructions[i];
        const auto state = "memory" + std::to_string(i + 1);
        description += reg(g.inputs.size() + i) + " = ";
        switch (n.kind)
        {
        case Kind::constant:
            description += number(n.value);
            break;
        case Kind::parameter:
            description +=
                "coefficient " + std::to_string(n.a + 1) + " (default " + number(g.parameters[n.a].value) + ")";
            break;
        case Kind::history:
            description += "previous " + reg(n.a) + " (initial " + number(n.value) + ")";
            break;
        case Kind::clamp:
            description += "clamp(" + reg(n.a) + "," + number(n.value) + "," + number(n.upper) + ")";
            break;
        case Kind::operation:
            description += expression(n.op, reg(n.a), reg(n.b), false, state);
            break;
        }
        description += ". ";
        if (n.kind == Kind::operation && stateful(n.op))
            description += state + " stores the bounded previous " +
                           (n.op == Op::leaky ? reg(g.inputs.size() + i) : reg(n.a)) + ". ";
    }
    return description + "Output is " + reg(g.outputs.front()) + ".";
}

inline std::optional<Product> harmonicProduct(const Genome &g, const std::string &fingerprint)
{
    const auto spectrum = analyse(g, 1024);
    if (!spectrum || spectrum->residual > 0.008 || spectrum->brightness < 0.025 || conventional(*spectrum) ||
        recurrent(g))
        return {};
    Product p;
    const auto &c = spectrum->cosine;
    const auto &s = spectrum->sine;
    std::optional<Spectrum> alternate;
    double strongest = 0.025;
    size_t morphAxis = 0;
    double morphValue = 0;
    for (size_t axis = 0; axis < g.parameters.size(); ++axis)
        for (double endpoint : {g.parameters[axis].minimum, g.parameters[axis].maximum})
        {
            auto other = g;
            other.parameters[axis].value = endpoint;
            const auto response = analyse(other, 1024);
            if (!response || response->residual > 0.008)
                continue;
            double distance = 0;
            for (size_t j = 0; j < c.size(); ++j)
            {
                const double base = std::hypot(c[j], s[j]) / spectrum->rms;
                const double changed = std::hypot(response->cosine[j], response->sine[j]) / response->rms;
                distance += (base - changed) * (base - changed);
            }
            if (distance > strongest)
            {
                strongest = distance;
                alternate = response;
                morphAxis = axis;
                morphValue = endpoint;
            }
        }
    double bound = 0;
    std::vector<size_t> partials;
    for (size_t j = 0; j < c.size(); ++j)
    {
        const double magnitude =
            std::max(std::hypot(c[j], s[j]), alternate ? std::hypot(alternate->cosine[j], alternate->sine[j]) : 0.0);
        if (magnitude > spectrum->rms * 0.0003)
        {
            partials.push_back(j);
            bound += magnitude;
        }
    }
    if (partials.size() < 2 || bound <= 0)
        return {};
    p.title = (spectrum->brightness > 1 ? "Bright Partial Lattice " : "Harmonic Phase Lattice ") + fingerprint;
    p.documentation = "A phase equation is distilled into " + std::to_string(partials.size()) +
                      " complex Fourier components. Each voice advances a phase accumulator. Harmonics tilts upper "
                      "partial amplitudes; "
                      "FM adds hertz, PM adds turns, and a rising Sync edge restarts phase. Partial gains fade "
                      "approaching Nyquist using the local phase increment. "
                      "Use sustained MIDI notes for pitched layers. Fast PM and hard resets can introduce sidebands. "
                      "Unrepresented spectral energy fraction before coefficient pruning: " +
                      number(spectrum->residual) + ".";
    const bool minPhase = partials.size() > 6;
    p.documentation += minPhase ? " Reset uses a minimum-phase BLEP." : " Reset uses a sample-aligned polynomial BLEP.";
    p.documentation += " A polynomial BLAMP corrects the change in estimated waveform slope at reset. PhaseOut "
                       "supplies phase in turns.";
    p.controls = {1};
    if (alternate)
    {
        p.controls.push_back(2);
        p.documentation +=
            " Morph interpolates complex harmonic coefficients from the default phase equation to coefficient " +
            std::to_string(morphAxis + 1) + " at " + number(morphValue) + ".";
    }
    for (bool cpp : {false, true})
    {
        auto &code = cpp ? p.cpp : p.script;
        code = cpp ? "SG_NAME (\"" + p.title + "\")\nSG_DC_OFF\n" : "@name \"" + p.title + "\"\n@dc off\n";
        code += "// " + p.documentation + "\n";
        code += cpp ? "SG_INPUT (pitch, Pitch)\nSG_INPUT (audio, FM)\nSG_INPUT (audio, PM)\nSG_INPUT (mod, "
                      "Sync)\nSG_OUTPUT (audio, Out)\nSG_OUTPUT (mod, PhaseOut)\nSG_PARAM (Trim, 0, 2, 1)\nSG_PARAM "
                      "(Harmonics, 0, 1, 0.8)\nstruct Voice { double ph=0, sync=0, env=0, previous=0, older=0, pm=0; "
                      "BLEPFIELDS };\nvoid process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, "
                      "const Params& p, int n) {\nfor (int i=0;i<n;++i) {\n"
                    : "in pitch Pitch\nin audio FM\nin audio PM\nin mod Sync\nout audio Out\nout mod PhaseOut\nparam "
                      "Trim 0 2 1\nparam Harmonics 0 1 0.8\nvar ph, lastSync, ampEnv, previous, older, "
                      "oldPM;\nBLEPFIELDS\n@sample\n";
        if (alternate)
        {
            const auto where = code.find(cpp ? "struct Voice" : "var ph");
            code.insert(where, cpp ? "SG_PARAM (Morph, 0, 1, 0)\n" : "param Morph 0 1 0\n");
        }
        std::string blepFields;
        for (int i = 0; minPhase && i < MinBlep::kLen; ++i)
            blepFields += (cpp ? "double tail" : "var tail") + std::to_string(i) + (cpp ? "=0;\n" : ";\n");
        code.replace(code.find("BLEPFIELDS"), std::string("BLEPFIELDS").size(), blepFields);
        code +=
            cpp ? "const double "
                  "inc=std::clamp((440.0*std::exp2((in.Pitch[i]-69.0)/12.0)+in.FM[i])/"
                  "ctx.sampleRate,-0.49,0.49);\nconst bool reset=in.Sync[i]>0 && "
                  "v.sync<=0;\nv.ph=reset?0:v.ph+inc;\nv.sync=in.Sync[i];\nv.ph-=std::floor(v.ph);\nconst double "
                  "a=6.283185307179586*(v.ph+in.PM[i]);\nv.env+=std::min(1.0,150.0/"
                  "ctx.sampleRate)*(ctx.gate*ctx.velocity-v.env);\nconst double stepWidth=std::abs(inc+in.PM[i]-v.pm); "
                  "v.pm=in.PM[i];\ndouble partialSum=0, waveSlope=0;\n"
                : "inc=clamp((mtof(Pitch)+FM)/"
                  "srate,-0.49,0.49);\nedgeReset=(Sync>0)*(lastSync<=0);\nph=(ph+inc)*(1-edgeReset);\nlastSync=Sync;"
                  "\nph=ph-floor(ph);\na=6.283185307179586*(ph+PM);\nampEnv=ampEnv+min(1,150/"
                  "srate)*(gate*vel-ampEnv);\nstepWidth=abs(inc+PM-oldPM);\noldPM=PM;\npartialSum=0;\nwaveSlope=0;\n";
        for (const auto j : partials)
        {
            const auto k = std::to_string(j + 1);
            const auto angle = "(" + k + "*a)";
            const std::string math = cpp ? "std::" : "";
            const std::string tilt = cpp ? "p.Harmonics" : "Harmonics";
            const auto rolloff =
                cpp ? "std::clamp((0.5-stepWidth*" + k + ")*32.0,0.0,1.0)" : "clamp((0.5-stepWidth*" + k + ")*32,0,1)";
            const auto coefficient = [&](double base, double target)
            {
                const auto initial = number(base / bound);
                return alternate ? "(" + initial + "+(" + number((target - base) / bound) + ")*" +
                                       (cpp ? "p.Morph" : "Morph") + ")"
                                 : initial;
            };
            const auto real = coefficient(c[j], alternate ? alternate->cosine[j] : c[j]);
            const auto imag = coefficient(s[j], alternate ? alternate->sine[j] : s[j]);
            const auto gain = rolloff + "/(1+" + number(0.3 * j) + "*(1-" + tilt + "))";
            code += "partialSum=partialSum+(" + real + "*" + math + "cos" + angle + "+(" + imag + ")*" + math + "sin" +
                    angle + ")*" + gain + ";\n";
            code += "waveSlope=waveSlope+((" + imag + ")*" + math + "cos" + angle + "-(" + real + ")*" + math + "sin" +
                    angle + ")*" + gain + "*" + number(tau * (j + 1)) + "*inc;\n";
        }
        code += cpp ? "const double jump=reset?(partialSum-2*v.previous+v.older):0;\nconst double "
                      "corner=reset?(waveSlope-v.previous+v.older)/6.0:0;\nv.older=v.previous; v.previous=partialSum;\n"
                    : "jump=edgeReset*(partialSum-2*previous+older);\ncorner=edgeReset*(waveSlope-previous+older)/"
                      "6;\nolder=previous;\nprevious=partialSum;\n";
        if (minPhase)
        {
            const std::string prefix = cpp ? "v.tail" : "tail";
            code += "partialSum=partialSum+corner+" + prefix + "0+jump*(" + number(MinBlep::residual(0)) + ");\n";
            for (int i = 0; i < MinBlep::kLen - 1; ++i)
                code += prefix + std::to_string(i) + "=" + prefix + std::to_string(i + 1) + "+jump*(" +
                        number(MinBlep::residual(i + 1)) + ");\n";
        }
        else
            code += "partialSum=partialSum+corner-0.5*jump;\n";
        code += cpp ? "out.PhaseOut[i]=v.ph;\n" : "PhaseOut=ph;\n";
        code += cpp ? "out.Out[i]=0.48*p.Trim*v.env*partialSum;\n}\n}\n" : "Out=0.48*Trim*ampEnv*partialSum;\n";
    }
    return p;
}

inline int substeps(const Genome &g)
{
    const bool sharp = std::any_of(g.instructions.begin(), g.instructions.end(),
                                   [](const auto &n)
                                   {
                                       return n.kind == Kind::clamp ||
                                              (n.kind == Kind::operation &&
                                               (n.op == Op::fold || n.op == Op::phaseWrap || n.op == Op::magnitude));
                                   });
    return sharp ? 4 : 2;
}

inline std::vector<double> decimator(int factor)
{
    std::vector<double> taps(size_t(16 * factor - 1), 0.0);
    double sum = 0;
    for (size_t j = 0; j < taps.size(); ++j)
    {
        const int offset = int(j) - int(taps.size() / 2);
        const double t = double(j) / (taps.size() - 1);
        const double window = 0.42 - 0.5 * std::cos(tau * t) + 0.08 * std::cos(2 * tau * t);
        taps[j] = window * (offset ? std::sin(tau * (0.42 / factor) * offset) / (0.5 * tau * offset) : 0.84 / factor);
        sum += taps[j];
    }
    for (auto &coefficient : taps)
        coefficient /= sum;
    return taps;
}

// Estimate out-of-band residual after the actual decimation filter. This
// metric also applies to aperiodic signals without classifying sidebands as aliases.
inline std::optional<double> foldingPower(const Genome &g, const std::function<bool()> &stop)
{
    const int factor = substeps(g);
    const auto taps = decimator(factor);
    constexpr int n = 4096;
    std::vector<std::complex<float>> response(n);
    for (size_t j = 0; j < taps.size(); ++j)
        response[j] = float(taps[j]);
    FFT::get(n).perform(response.data(), false);
    double worst = 0;
    for (double increment : {0.0039, 0.071, 0.197})
    {
        Voice voice(g);
        std::array<Tangent, 1> y;
        std::vector<float> samples(n);
        double ph = 0;
        for (int t = 0; t < 3 * n; ++t)
        {
            if (t % 128 == 0 && stop())
                return {};
            ph += increment / factor;
            ph -= std::floor(ph);
            if (!voice.step(g, std::array{ph}, y) || std::abs(y[0].value) > 8)
                return {};
            if (t >= 2 * n)
                samples[size_t(t - 2 * n)] = float(y[0].value);
        }
        const auto power = bench::detail::power(samples, 0, n);
        double retained = 0, folded = 0;
        for (size_t k = 1; k < power.size(); ++k)
        {
            const double filtered = power[k] * std::norm(response[k]);
            (k > size_t(n / (2 * factor)) ? folded : retained) += filtered;
        }
        if (retained < 1e-10)
            return {};
        worst = std::max(worst, folded / retained);
    }
    return worst;
}

// Execute a causal genome at four substeps and decimate after all state
// updates. Unrolling also gives Script and C++ the same state schedule.
inline std::optional<Product> liveProduct(const Genome &g, const std::string &fingerprint,
                                          const research::ScoutSignals &training,
                                          const research::ScoutSignals &validation)
{
    if (!g.valid() || g.inputs.size() != 1 || g.outputs.size() != 1 || g.outputs[0] < g.inputs.size() || !recurrent(g))
        return {};
    Product p;
    p.title = "Recurrent Phase Network " + fingerprint;
    p.documentation =
        "A periodic phase ramp excites a causal register graph at an internal oversampled rate. "
        "History reads precede feedback commits. A low-pass decimator suppresses images, followed by DC removal. "
        "FM is linear in hertz, PM is in turns, and Sync restarts the phase on a rising edge. "
        "Previous feedback state survives phase reset. Try evolving textures or sustained bass notes. "
        "Coefficients are discrete-time; timbre can vary with sample rate.";
    std::vector<std::string> names(g.parameters.size());
    const auto selected = salientParameters(g, training, validation);
    std::map<std::string, int> usedNames;
    for (const int index : selected)
    {
        auto low = g, high = g;
        const auto &parameter = g.parameters[size_t(index)];
        low.parameters[size_t(index)].value = parameter.minimum;
        high.parameters[size_t(index)].value = parameter.maximum;
        const auto a = analyse(low, 256), b = analyse(high, 256);
        const auto c = analyse(low, 512), d = analyse(high, 512);
        if (!a || !b || !c || !d)
            continue;
        const auto shapeDistance = [](const Spectrum &x, const Spectrum &y)
        {
            double change = 0;
            for (size_t k = 0; k < x.sine.size(); ++k)
            {
                const double left = std::hypot(x.sine[k], x.cosine[k]) / x.rms;
                const double right = std::hypot(y.sine[k], y.cosine[k]) / y.rms;
                change += (left - right) * (left - right);
            }
            return change;
        };
        if (std::min(shapeDistance(*a, *b), shapeDistance(*c, *d)) < 0.015)
            continue;
        const double first = b->brightness - a->brightness, second = d->brightness - c->brightness;
        const std::string role = std::min(first, second) > 0.08    ? "Brightness"
                                 : std::max(first, second) < -0.08 ? "Darken"
                                                                   : "Shape";
        const int suffix = ++usedNames[role];
        names[size_t(index)] = role + (suffix == 1 ? std::string{} : std::to_string(suffix));
        p.controls.push_back(int(p.controls.size()) + 1);
    }
    const int factor = substeps(g);
    const auto terminal = g.instructions[g.outputs[0] - g.inputs.size()];
    const bool adaa = terminal.kind == Kind::operation &&
                      (terminal.op == Op::saturate || terminal.op == Op::magnitude || terminal.op == Op::sine);
    const auto taps = decimator(factor);
    p.documentation +=
        " The decimator uses " + std::to_string(taps.size()) + " taps at " + std::to_string(factor) + "x.";
    if (adaa)
        p.documentation += " A first antiderivative averages the terminal nonlinearity over each input interval.";
    for (size_t i = 0; i < names.size(); ++i)
        if (!names[i].empty())
            p.documentation += " " + names[i] + " controls coefficient " + std::to_string(i + 1) + " over " +
                               number(g.parameters[i].minimum) + " to " + number(g.parameters[i].maximum) + ".";

    for (bool cpp : {false, true})
    {
        const auto raw = source(g, cpp, false, false, &names);
        if (!raw)
            return {};
        const std::string begin = cpp ? "const double r1 = in.In1[i];\n" : "r1 = In1;\n";
        const std::string end = cpp ? "out.Out1[i] = " : "Out1 = ";
        const auto first = raw->find(begin), last = raw->rfind(end);
        if (first == std::string::npos || last == std::string::npos || last < first + begin.size())
            return {};
        const auto body = raw->substr(first + begin.size(), last - first - begin.size());
        auto &code = cpp ? p.cpp : p.script;
        code = raw->substr(0, first);
        const auto replace = [&](const std::string &oldText, const std::string &newText)
        {
            const auto at = code.find(oldText);
            if (at == std::string::npos)
                return false;
            code.replace(at, oldText.size(), newText);
            return true;
        };
        if (!replace("Research graph", p.title) ||
            !replace(cpp ? "SG_INPUT (audio, In1)" : "in audio In1",
                     cpp ? "SG_INPUT (pitch, Pitch)\nSG_INPUT (audio, FM)\nSG_INPUT (audio, PM)\nSG_INPUT (mod, Sync)"
                         : "in pitch Pitch\nin audio FM\nin audio PM\nin mod Sync"))
            return {};
        std::string fields = cpp ? "SG_PARAM (Trim, 0, 2, 1)\nstruct Voice {\ndouble ph=0, sync=0, dc=0, env=0;\n"
                                 : "param Trim 0 2 1\nvar ph, prevSync, dc, env;\n";
        // Keep Trim first in the public parameter list.
        const auto firstParam = code.find(cpp ? "SG_PARAM" : "param ");
        const std::string trim = cpp ? "SG_PARAM (Trim, 0, 2, 1)\n" : "param Trim 0 2 1\n";
        if (firstParam != std::string::npos)
        {
            code.insert(firstParam, trim);
            fields.erase(0, trim.size());
        }
        const auto delay = [&](int j) { return std::string(cpp ? "v.dl" : "dl") + std::to_string(j); };
        if (adaa)
            fields += cpp ? "double adaaLast=0;\n" : "var adaaLast;\n";
        for (int j = 0; j < int(taps.size()) - 1; ++j)
            fields += (cpp ? "double dl" : "var dl") + std::to_string(j) + (cpp ? "=0;\n" : ";\n");
        if (!replace(cpp ? "struct Voice {" : "@init", fields + (cpp ? "" : "@init")))
            return {};
        code = "// " + p.documentation + "\n" + code;
        code += cpp ? "const double "
                      "inc=std::clamp((440.0*std::exp2((in.Pitch[i]-69.0)/12.0)+in.FM[i])/ctx.sampleRate,-0.49,0.49)/"
                      "FACTOR;\nif(in.Sync[i]>0 && v.sync<=0) v.ph=0;\nv.sync=in.Sync[i];\ndouble decimated=0;\n"
                    : "inc=clamp((mtof(Pitch)+FM)/srate,-0.49,0.49)/"
                      "FACTOR;\nph=ph*(1-(Sync>0)*(prevSync<=0));\nprevSync=Sync;\n";
        if (!replace("FACTOR", std::to_string(factor)))
            return {};
        for (int sub = 0; sub < factor; ++sub)
        {
            code += cpp ? "{\nv.ph+=inc; v.ph-=std::floor(v.ph);\nconst double shifted=v.ph+in.PM[i];\nconst double "
                          "r1=shifted-std::floor(shifted);\n"
                        : "ph=ph+inc;\nph=ph-floor(ph);\nshifted=ph+PM;\nr1=shifted-floor(shifted);\n";
            code += body;
            auto value = "r" + std::to_string(g.outputs[0] + 1);
            if (adaa)
            {
                const auto x = "r" + std::to_string(terminal.a + 1);
                const std::string prev = cpp ? "v.adaaLast" : "adaaLast", math = cpp ? "std::" : "";
                const auto primitive = [&](const std::string &v)
                {
                    if (terminal.op == Op::magnitude)
                        return "(0.5*" + v + "*" + math + "abs(" + v + "))";
                    if (terminal.op == Op::sine)
                        return "(-" + math + "cos(" + v + "))";
                    const auto mag = math + "abs(" + v + ")";
                    return "(" + mag + "+" + math + "log(1+" + math + "exp(-2*" + mag + ")))";
                };
                const auto delta = "(" + x + "-" + prev + ")";
                if (cpp)
                    code += "const double smooth=std::abs(" + delta + ")>1e-5?(" + primitive(x) + "-" +
                            primitive(prev) + ")/" + delta + ":" + value + ";\n";
                else
                    code += "smooth=" + value + ";\nif(abs(" + delta + ")>0.00001){smooth=(" + primitive(x) + "-" +
                            primitive(prev) + ")/" + delta + ";}\n";
                code += prev + "=" + x + ";\n";
                value = "smooth";
            }
            if (sub == factor - 1)
            {
                code += "decimated=" + number(taps[0]) + "*" + value;
                for (int j = 1; j < int(taps.size()); ++j)
                    code += "+(" + number(taps[size_t(j)]) + ")*" + delay(j - 1);
                code += ";\n";
            }
            for (int j = int(taps.size()) - 2; j > 0; --j)
                code += delay(j) + "=" + delay(j - 1) + ";\n";
            code += delay(0) + "=" + value + ";\n";
            if (cpp)
                code += "}\n";
        }
        code += cpp ? "v.dc+=std::min(1.0,12.0/ctx.sampleRate)*(decimated-v.dc);\nv.env+=std::min(1.0,150.0/"
                      "ctx.sampleRate)*(ctx.gate*ctx.velocity-v.env);\nout.Out1[i]=0.32*p.Trim*v.env*(decimated-v.dc);"
                      "\n}\n}\n"
                    : "dc=dc+min(1,12/srate)*(decimated-dc);\nenv=env+min(1,150/"
                      "srate)*(gate*vel-env);\nOut1=0.32*Trim*env*(decimated-dc);\n";
    }
    return p;
}

inline bool sustainedModulation(const bench::Factory &factory, float rate, const std::function<bool()> &stop)
{
    auto a = factory(), b = factory();
    if (!a || !b)
        return false;
    bench::detail::Rig modulated(std::move(a), rate), dry(std::move(b), rate);
    modulated.noteOn(48);
    dry.noteOn(48);
    double response = 0, energy = 0;
    for (int frames = 0; frames < int(8 * rate); frames += 512)
    {
        if (stop())
            return false;
        modulated.render(
            512, [&](int64_t t) { return float(0.13 * std::sin(t * tau * 197 / rate)); }, {},
            [](int64_t t, int) { return float(t % 1229 == 0); });
        dry.render(512, {});
        for (size_t t = 0; t < modulated.L.size(); ++t)
        {
            const double x = modulated.L[t], y = dry.L[t];
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1 || std::abs(y) > 1)
                return false;
            response += (x - y) * (x - y);
            energy += x * x + y * y;
        }
    }
    return energy > 1e-4 && response > energy * 1e-5;
}

struct Measurement
{
    research::Behavior behavior;
    double dc = 0, peak = 0, aliasFraction = 0, nanosecondsPerSample = 0, pitchCents = 0, spectralChange = 0;
};

inline Measurement measure(const bench::Factory &factory, float rate, unsigned seed, bool periodic,
                           const std::function<bool()> &stop)
{
    Measurement m;
    double movement = 0, richness = 0;
    for (int probe = 0; probe < 4; ++probe)
    {
        if (stop())
            return {};

        const int bin = (probe == 0 ? 7 : probe == 1 ? 31 : probe == 2 ? 157 : 263) + int(seed % 5);
        constexpr int window = 4096;
        const double hz = double(bin) * rate / window;

        // Fractional MIDI pitches are not retained by all runtime contexts.
        // Set the reference sample rate to centre an integer MIDI note instead.
        const int note = int(std::round(69 + 12 * std::log2(hz / 440)));
        const float aligned = float(440 * std::exp2((note - 69) / 12.0) * window / bin);
        auto exact = factory();
        if (!exact)
            return {};
        bench::detail::Rig test(std::move(exact), aligned);
        test.noteOn(float(note));
        const auto started = std::chrono::steady_clock::now();
        test.render(window * 4, {});
        m.nanosecondsPerSample +=
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - started).count() /
            (16 * window);
        double sum = 0, energy = 0, delta = 0;
        for (size_t t = 0; t < test.L.size(); ++t)
        {
            const double x = test.L[t];
            if (!std::isfinite(x) || !std::isfinite(test.R[t]) || std::abs(x) > 1 || std::abs(test.R[t]) > 1)
                return {};
            if (t < 3 * window)
                continue;
            m.peak = std::max(m.peak, std::abs(x));
            sum += x;
            energy += x * x;
            delta += std::abs(x - test.L[t - 1]);
        }
        const double rms = std::sqrt(energy / window);
        m.dc = std::max(m.dc, std::abs(sum / window));
        if (rms < 0.002 || std::abs(sum / window) > 0.1 * rms)
            return {};
        const auto power = bench::detail::power(test.L, 3 * window, window);
        double total = 0, off = 0, weighted = 0;
        for (int j = 1; j < int(power.size()); ++j)
        {
            total += power[size_t(j)];
            if (std::min(j % bin, bin - j % bin) > 4 || j < bin - 4)
                off += power[size_t(j)];
            weighted += power[size_t(j)] * std::log2(std::max(1.0, double(j) / bin));
        }
        if (total < 1e-12)
            return {};
        const auto early = bench::detail::power(test.L, window, window);
        const double earlyPower = std::accumulate(early.begin(), early.end(), 0.0);
        if (earlyPower > 1e-12)
        {
            double change = 0;
            for (size_t k = 1; k < power.size(); ++k)
                change += std::abs(early[k] / earlyPower - power[k] / total);
            m.spectralChange = std::max(m.spectralChange, change * 0.5);
        }
        if (periodic)
        {
            const auto peak = std::max_element(power.begin() + 1, power.end() - 1);
            const auto k = size_t(peak - power.begin());
            const double left = std::log(std::max(1e-30, power[k - 1])), centre = std::log(std::max(1e-30, *peak));
            const double right = std::log(std::max(1e-30, power[k + 1])), curvature = left - 2 * centre + right;
            const double fraction = curvature < -1e-10 ? std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5) : 0;
            const double harmonic = std::max(1.0, std::round((k + fraction) / bin));
            const double cents = 1200 * std::abs(std::log2((k + fraction) / (bin * harmonic)));
            if (cents > 8)
                return {};
            m.pitchCents = std::max(m.pitchCents, cents);
        }
        m.aliasFraction = std::max(m.aliasFraction, off / total);
        if (periodic && off / total > 0.0001)
            return {};
        movement += delta / (window * rms);
        richness += weighted / total + (periodic ? 0 : off / total);
        // Exercise FM/PM and sync together on a held note, then the release.
        test.render(
            window, [](int64_t t) { return float(0.25 * std::sin(t * 0.037)); }, {},
            [](int64_t t, int) { return t % 257 == 0 ? 1.0f : 0.0f; });
        for (float x : test.L)
            if (!std::isfinite(x) || std::abs(x) > 1)
                return {};
        test.vi.gate = false;
        test.render(int(aligned * 0.12), {});
        if (!std::isfinite(test.L.back()) || std::abs(test.L.back()) > 0.001)
            return {};
    }
    m.behavior = {std::min(0.99, movement / 4), std::min(24.0, 6 * richness / 4), richness > 0.08};
    return m;
}
} // namespace sg::discovery::graph::oscillator
