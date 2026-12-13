#pragma once

#include "SGDspInverse.h"
#include <cstdint>
#include <functional>

namespace sg::neuraldiscovery
{
// Causal temporal projection -> activation -> linear residual, in parallel
// with a stable one-pole section. A unit sees x[n] and x[n - dilation].
struct Architecture
{
    int units, dilation;
    bool periodic;
};

inline constexpr std::array<Architecture, 8> architectures {{
    { 1, 1, false }, { 1, 4, false }, { 2, 1, false }, { 2, 4, false },
    { 4, 1, false }, { 4, 4, false }, { 2, 1, true }, { 2, 4, true }
}};

using Weights = std::array<double, 16>;
inline constexpr size_t batchSize = 256;
struct TrainingSample { double x, delayed, baselineError; };

struct Model
{
    Architecture shape { 0, 1, false };
    inverse::Coefficients base {};
    Weights weights {};
    double trainingDb = 0, selectionDb = 0, heldOutDb = 0, mathDb = 0;
    bool valid = false;
};

inline double residual (const Model& model, double x, double delayed, Weights* derivatives = nullptr)
{
    double y = 0;
    for (int j = 0; j < model.shape.units; ++j)
    {
        const auto* w = model.weights.data() + j * 4;
        const double z = w[0] * x + w[1] * delayed + w[2];
        const double a = model.shape.periodic ? std::sin (z) : std::tanh (z);
        y += w[3] * a;
        if (derivatives != nullptr)
        {
            const double chain = w[3] * (model.shape.periodic ? std::cos (z) : 1 - a * a);
            (*derivatives)[j * 4] = chain * x;
            (*derivatives)[j * 4 + 1] = chain * delayed;
            (*derivatives)[j * 4 + 2] = chain;
            (*derivatives)[j * 4 + 3] = a;
        }
    }
    return y;
}

inline Weights gradientCpu (const Model& model, std::span<const TrainingSample> batch)
{
    Weights gradient {};
    for (const auto& s : batch)
    {
        Weights derivatives {};
        const double error = s.baselineError + residual (model, s.x, s.delayed, &derivatives);
        for (int j = 0; j < model.shape.units * 4; ++j) gradient[j] += error * derivatives[j];
    }
    return gradient;
}

using Gradient = std::function<bool (const Model&, std::span<const TrainingSample>, Weights&)>;

template <class Stop, class Priority>
Model discover (std::span<const float> input, std::span<const float> target,
                const inverse::Fit& math, Stop stop, Priority priority, const Gradient& accelerate = {},
                bool evolve = false)
{
    if (input.size() != target.size() || input.size() < 1024 || math.trainingFrames != input.size() * 3 / 5
        || stop()) return {};

    Model best;
    const size_t count = input.size(), split = math.trainingFrames, selectionEnd = count * 4 / 5;
    std::vector<double> base (count);
    auto coefficients = math.coeff;
    coefficients[2] = std::clamp (coefficients[2], -0.98, 0.98);
    double previous = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if ((i % 512) == 0 && stop()) return {};
        previous = coefficients[0] * input[i] + coefficients[1] * (i > 0 ? input[i - 1] : 0)
                   + coefficients[2] * previous;
        base[i] = previous;
    }

    const auto delayed = [&] (size_t i, int d) { return i >= size_t (d) ? input[i - size_t (d)] : 0.0f; };
    const auto loss = [&] (const Model& model, size_t begin, size_t end)
    {
        inverse::Evaluation result;
        for (size_t i = begin; i < end; ++i)
        {
            const double error = base[i] + residual (model, input[i], delayed (i, model.shape.dilation)) - target[i];
            result.error += error * error;
            result.targetEnergy += double (target[i]) * target[i];
        }
        return result;
    };

    const auto mathSelection = math.finite.taps > 0
        ? inverse::evaluate (input, target, math.finite, split, selectionEnd)
        : inverse::evaluate (input, target, coefficients, split, selectionEnd);
    // Reserve a small margin in favour of conventional, more compact DSP.
    double bestError = mathSelection.error * 0.90;
    std::array<size_t, architectures.size()> order {};
    std::iota (order.begin(), order.end(), size_t (0));
    std::array<float, architectures.size()> priorities {};
    for (size_t i = 0; i < order.size(); ++i)
    {
        const float prediction = priority (architectures[i]);
        priorities[i] = std::isfinite (prediction) ? prediction : 0.0f;
    }
    std::stable_sort (order.begin(), order.end(), [&] (size_t a, size_t b) { return priorities[a] > priorities[b]; });
    std::array<Model, 2> parents {};
    std::array<double, 2> parentError { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() };
    for (size_t trial = 0; trial < order.size() + (evolve ? 4 : 0); ++trial)
    {
        if (stop()) return {};
        Model candidate;
        const auto index = trial < order.size() ? order[trial] : trial;
        if (trial < order.size()) candidate.shape = architectures[index];
        else
        {
            candidate = parents[0];
            candidate.shape.dilation = trial % 2 == 0 ? 2 : 8;
            if (trial % 2 != 0 && parents[1].shape.units > 0)
            {
                const int shared = std::min (candidate.shape.units, parents[1].shape.units);
                for (int j = 0; j < shared * 4; ++j)
                    candidate.weights[j] = 0.65 * candidate.weights[j] + 0.35 * parents[1].weights[j];
            }
            if (trial >= order.size() + 2) candidate.shape.periodic = ! candidate.shape.periodic;
            for (int j = 0; j < candidate.shape.units; ++j) candidate.weights[j * 4 + 1] *= 0.8;
        }
        candidate.base = coefficients;
        const int parameters = candidate.shape.units * 4;
        if (trial < order.size()) for (int j = 0; j < candidate.shape.units; ++j)
        {
            candidate.weights[j * 4] = 0.7 + 0.65 * j;
            candidate.weights[j * 4 + 1] = (j % 2 == 0 ? 0.35 : -0.35);
            candidate.weights[j * 4 + 2] = 0.15 * j;
        }
        Weights mean {}, variance {};
        double beta1 = 1, beta2 = 1;
        const size_t batch = accelerate ? batchSize : batchSize / 2;
        const int updates = trial < order.size() ? 640 : 224;
        // Per-architecture deterministic stream, independent of scheduler order.
        uint32_t random = 0x7f4a7c15u + static_cast<uint32_t> (index);
        for (int t = 0; t < updates; ++t)
        {
            if (stop()) return {};
            Weights gradient {};
            std::array<TrainingSample, batchSize> observations;
            for (size_t k = 0; k < batch; ++k)
            {
                random = 1664525u * random + 1013904223u;
                const size_t i = (uint64_t (random) * split) >> 32;
                observations[k] = { input[i], delayed (i, candidate.shape.dilation), base[i] - target[i] };
            }
            const auto view = std::span<const TrainingSample> (observations.data(), batch);
            if (! accelerate || ! accelerate (candidate, view, gradient))
            {
                if (stop()) return {};
                gradient = gradientCpu (candidate, view);
            }
            beta1 *= 0.9;
            beta2 *= 0.999;
            for (int j = 0; j < parameters; ++j)
            {
                const double g = std::clamp (gradient[j] / batch + 1e-6 * candidate.weights[j], -1.0, 1.0);
                mean[j] = 0.9 * mean[j] + 0.1 * g;
                variance[j] = 0.999 * variance[j] + 0.001 * g * g;
                const double limit = j % 4 == 3 ? 2.0 : 8.0;
                candidate.weights[j] = std::clamp (candidate.weights[j] - 0.012 * (mean[j] / (1 - beta1))
                    / (std::sqrt (variance[j] / (1 - beta2)) + 1e-8), -limit, limit);
            }
        }
        const auto selection = loss (candidate, split, selectionEnd);
        if (selection.error < parentError[0])
        {
            parents[1] = parents[0]; parentError[1] = parentError[0];
            parents[0] = candidate; parentError[0] = selection.error;
        }
        else if (selection.error < parentError[1])
        {
            parents[1] = candidate; parentError[1] = selection.error;
        }
        if (selection.error + 1e-10 * selection.targetEnergy >= bestError) continue;
        bestError = selection.error;
        candidate.selectionDb = selection.residualDb();
        best = candidate;
    }

    if (stop() || best.shape.units == 0) return {};
    const auto heldOut = loss (best, selectionEnd, count);
    best.trainingDb = loss (best, 0, split).residualDb();
    best.heldOutDb = heldOut.residualDb();
    best.mathDb = math.validationDb;
    const auto dry = inverse::evaluate (input, target, inverse::Coefficients { 1, 0, 0 }, selectionEnd, count);
    best.valid = heldOut.targetEnergy > 1e-8 && heldOut.error < dry.error * 0.95
              && best.heldOutDb < best.mathDb - 0.45 && std::isfinite (heldOut.error);
    return best;
}

inline std::string source (const Model& m, bool cpp)
{
    using discovery::number;
    std::string text = cpp ? "SG_NAME (\"Neural residual FX\")\nSG_DC_OFF\nSG_INPUT (audio, In)\nSG_OUTPUT (audio, Out)\n"
                           : "@name \"Neural residual FX\"\n@dc off\nin audio In\nout audio Out\nui scope Out\n";
    const int d = m.shape.dilation;
    const auto memory = [cpp] (int tap) { return (cpp ? "v.z" : "z") + std::to_string (tap); };
    if (cpp)
    {
        text += "struct Voice { double feedback = 0";
        for (int i = 1; i <= d; ++i) text += ", z" + std::to_string (i) + " = 0";
        text += "; };\nvoid process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params&, int n)\n"
                "{\nfor (int i = 0; i < n; ++i) {\nconst double x = in.In[i];\n";
    }
    else
    {
        text += "var feedback;\n";
        for (int i = 1; i <= d; ++i) text += "var " + memory (i) + ";\n";
        text += "@sample\nx = In;\n";
    }
    const std::string feedback = cpp ? "v.feedback" : "feedback";
    text += feedback + " = (" + number (m.base[0]) + ") * x + (" + number (m.base[1])
         + ") * " + memory (1) + " + (" + number (m.base[2]) + ") * " + feedback + ";\n";
    text += (cpp ? "double y = " : "y = ") + feedback + ";\n";
    const std::string activation = m.shape.periodic ? "sin" : "tanh";
    for (int j = 0; j < m.shape.units; ++j)
    {
        const auto* w = m.weights.data() + j * 4;
        text += "y = y + (" + number (w[3]) + ") * " + (cpp ? "std::" : "") + activation + "(("
              + number (w[0]) + ") * x + (" + number (w[1]) + ") * " + memory (d) + " + (" + number (w[2]) + "));\n";
    }
    for (int i = d; i > 1; --i) text += memory (i) + " = " + memory (i - 1) + ";\n";
    text += memory (1) + " = x;\n";
    return text + (cpp ? "out.Out[i] = float (y);\n}\n}\n" : "Out = y;\n");
}
}
