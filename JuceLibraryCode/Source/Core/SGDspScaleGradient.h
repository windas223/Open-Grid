#pragma once

#include "SGDspDiscovery.h"

namespace sg::discovery
{
struct Tangent { double value = 0, slope = 0; };
enum class Continuous { scale, drive, feedback, none };
inline constexpr size_t continuousCount = 3 + 2 * Program::size;
using GraphGradient = std::array<double, continuousCount>;

inline Tangent applyTangent (Op op, Tangent a, Tangent b, Tangent old = {})
{
    Tangent z;
    const auto sign = [](double z) { return double ((z > 0) - (z < 0)); };
    z.value = apply (op, a.value, b.value, old.value);
    switch (op)
    {
        case Op::sum: z.slope = a.slope + b.slope; break;
        case Op::difference: z.slope = a.slope - b.slope; break;
        case Op::product: z.slope = a.slope * b.value + a.value * b.slope; break;
        case Op::saturate: z.slope = (1 - z.value * z.value) * a.slope; break;
        case Op::sine: z.slope = std::cos (a.value) * a.slope; break;
        case Op::magnitude: z.slope = sign (a.value) * a.slope; break;
        case Op::divide:
        {
            const double denominator = 0.25 + b.value * b.value;
            z.slope = a.slope * b.value / denominator
                + a.value * (0.25 - b.value * b.value) * b.slope / (denominator * denominator);
            break;
        }
        case Op::logarithm: z.slope = sign (a.value) * a.slope / (1 + std::abs (a.value)); break;
        case Op::exponential:
            z.slope = std::abs (a.value) < 4 ? (z.value + 1) * a.slope : 0;
            break;
        case Op::fold:
        {
            const double xFold = (a.value + 1) * 0.25;
            const double f = xFold - std::floor (xFold);
            z.slope = f == 0 ? 0 : -sign (f - 0.5) * a.slope;
            break;
        }
        case Op::phaseWrap: z.slope = z.value == 0 ? 0 : a.slope; break;
        case Op::phaseSine: z.slope = 6.283185307179586 * std::cos (6.283185307179586 * a.value) * a.slope; break;
        case Op::delay: z.slope = old.slope; break;
        case Op::differenceTime: z.slope = a.slope - old.slope; break;
        case Op::leaky:
        {
            const double amount = 0.02 + 0.90 * std::clamp (std::abs (b.value), 0.0, 1.0);
            const double change = std::abs (b.value) < 1 ? 0.90 * sign (b.value) * b.slope : 0;
            z.slope = old.slope + amount * (a.slope - old.slope) + change * (a.value - old.value);
            break;
        }
        case Op::count: break;
    }
    return z;
}

// Differentiate the DSP recurrence with respect to its output scaling
// coefficient. Each state carries its own tangent across the probe.
inline Tangent scaleSample (const Program& p, double x, Tangent& feedback,
                            std::array<Tangent, Program::size>& states, Continuous derivative = Continuous::scale,
                            int edge = -1)
{
    const double driven = x * p.drive;
    std::array<Tangent, Program::size + 4> r {
        Tangent { std::clamp (driven, -1.0, 1.0), derivative == Continuous::drive && std::abs (driven) < 1 ? x : 0 },
        feedback, Tangent { 0.5 }, Tangent { -0.5 } };
    for (int i = 0; i < Program::size; ++i)
    {
        const auto& g = p.graph[i];
        const auto ar = r[g.a], br = r[g.b], old = states[i];
        const Tangent a { ar.value * g.weightA, ar.slope * g.weightA + (edge == 2 * i ? ar.value : 0) };
        const Tangent b { br.value * g.weightB, br.slope * g.weightB + (edge == 2 * i + 1 ? br.value : 0) };
        auto& z = r[i + 4];
        z = applyTangent (g.op, a, b, old);
        if (stateful (g.op))
        {
            const auto update = g.op == Op::leaky ? z : a;
            states[i] = { std::clamp (update.value, -4.0, 4.0), std::abs (update.value) < 4 ? update.slope : 0 };
        }
    }
    const auto selected = r[p.output];
    const double scaled = p.scale * selected.value;
    const Tangent out { std::clamp (scaled, -1.0, 1.0),
        std::abs (scaled) < 1 ? (derivative == Continuous::scale ? selected.value : 0) + p.scale * selected.slope : 0 };
    feedback = { p.feedback * out.value,
        p.feedback * out.slope + (derivative == Continuous::feedback ? out.value : 0) };
    return out;
}

inline Tangent levelObjective (const Program& p, std::span<const double> signal, double desiredEnergy,
                               Continuous derivative = Continuous::scale, int edge = -1)
{
    if (signal.empty()) return {};
    Tangent feedback, measured;
    std::array<Tangent, Program::size> states {};
    for (double x : signal)
    {
        const auto y = scaleSample (p, x, feedback, states, derivative, edge);
        measured.value += y.value * y.value;
        measured.slope += 2 * y.value * y.slope;
    }
    const double error = measured.value / signal.size() - desiredEnergy;
    return { error * error, 2 * error * measured.slope / signal.size() };
}

// Reverse accumulation through a fixed-size tape. Values persist across
// windows; only the adjoints are detached at a truncation boundary.
inline GraphGradient reverseLevel (const Program& p, std::span<const double> signal,
                                           double desiredEnergy, size_t truncation = 64)
{
    constexpr size_t statesCount = Program::size + 1, total = statesCount + continuousCount;
    struct Step
    {
        double output = 0;
        std::array<double, total> outputJacobian {};
        std::array<std::array<double, statesCount>, total> stateJacobian {};
    };
    GraphGradient gradient {};
    if (signal.empty()) return gradient;
    truncation = std::clamp<size_t> (truncation, 1, 128);
    std::vector<Step> tape (truncation);
    Tangent feedback;
    std::array<Tangent, Program::size> states {};
    double energy = 0;
    for (size_t start = 0; start < signal.size(); start += truncation)
    {
        const size_t count = std::min (truncation, signal.size() - start);
        for (size_t i = 0; i < count; ++i)
        {
            auto& step = tape[i];
            const double x = signal[start + i];
            for (size_t axis = 0; axis < total; ++axis)
            {
                auto f = feedback;
                auto s = states;
                if (axis == 0) f.slope = 1;
                else if (axis < statesCount) s[axis - 1].slope = 1;
                const auto param = axis < statesCount || axis >= statesCount + 3
                    ? Continuous::none : static_cast<Continuous> (axis - statesCount);
                const int edge = axis < statesCount + 3 ? -1 : int (axis - statesCount - 3);
                const auto y = scaleSample (p, x, f, s, param, edge);
                step.outputJacobian[axis] = y.slope;
                step.stateJacobian[axis][0] = f.slope;
                for (size_t k = 1; k < statesCount; ++k)
                    step.stateJacobian[axis][k] = s[k - 1].slope;
            }
            const auto y = scaleSample (p, x, feedback, states, Continuous::none);
            step.output = y.value;
            energy += y.value * y.value;
        }
        std::array<double, statesCount> adjoints {};
        for (size_t i = count; i-- > 0;)
        {
            std::array<double, statesCount> previous {};
            const auto& step = tape[i];
            for (size_t axis = 0; axis < total; ++axis)
            {
                double slope = 2 * step.output * step.outputJacobian[axis];
                for (size_t k = 0; k < statesCount; ++k) slope += adjoints[k] * step.stateJacobian[axis][k];
                if (axis < statesCount) previous[axis] = slope;
                else gradient[axis - statesCount] += slope;
            }
            adjoints = previous;
        }
    }
    const double count = double (signal.size());
    for (auto& g : gradient) g *= 2 * (energy / count - desiredEnergy) / count;
    return gradient;
}

inline void refineLevel (Program& p, std::span<const double> signal, const std::array<double, 3>* external = nullptr)
{
    if (signal.empty()) return;
    constexpr double desiredEnergy = 0.12;
    auto score = levelObjective (p, signal, desiredEnergy);
    auto slopes = reverseLevel (p, signal, desiredEnergy);
    if (external) std::copy (external->begin(), external->end(), slopes.begin());
    if (std::any_of (slopes.begin(), slopes.end(), [](double value) { return ! std::isfinite (value); })) return;
    for (double step = 0.4; step >= 0.025; step *= 0.5)
    {
        auto candidate = p;
        candidate.scale = std::clamp (p.scale - std::clamp (slopes[0], -1.0, 1.0) * step, 0.125, 2.0);
        candidate.drive = std::clamp (p.drive - std::clamp (slopes[1], -1.0, 1.0) * step, 0.5, 1.5);
        candidate.feedback = std::clamp (p.feedback - std::clamp (slopes[2], -0.6, 0.6) * step, 0.0, 0.45);
        for (int i = 0; i < Program::size; ++i)
        {
            auto& g = candidate.graph[i];
            g.weightA = std::clamp (g.weightA - std::clamp (slopes[3 + i * 2], -1.0, 1.0) * step, -2.0, 2.0);
            if (binary (g.op))
                g.weightB = std::clamp (g.weightB - std::clamp (slopes[4 + i * 2], -1.0, 1.0) * step, -2.0, 2.0);
        }
        if (levelObjective (candidate, signal, desiredEnergy).value < score.value)
        {
            p = candidate;
            break;
        }
    }
}
}
