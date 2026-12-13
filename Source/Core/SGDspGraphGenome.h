#pragma once

#include "SGDspScaleGradient.h"
#include <optional>

namespace sg::discovery::graph
{
// References into one register file. A history instruction reads the
// previous sample and commits after the entire instantaneous schedule.
enum class Kind { constant, parameter, operation, history, clamp };
struct Parameter { double value = 0, minimum = 0, maximum = 1; };
struct Instruction
{
    Kind kind = Kind::constant;
    Op op = Op::sum;
    Domain domain = Domain::signal;
    size_t a = 0, b = 0;
    double value = 0, upper = 0;
};
struct Genome
{
    std::vector<Domain> inputs;
    std::vector<Parameter> parameters;
    std::vector<Instruction> instructions;
    std::vector<size_t> outputs;

    std::optional<Domain> domain (size_t reg) const
    {
        if (reg < inputs.size()) return inputs[reg];
        reg -= inputs.size();
        return reg < instructions.size() ? std::optional<Domain> (instructions[reg].domain) : std::nullopt;
    }

    bool valid() const
    {
        if (inputs.empty() || inputs.size() > 32 || outputs.empty() || outputs.size() > 32
            || instructions.size() > 4096 || parameters.size() > 1024) return false;
        const auto typed = [] (Domain d) { return d == Domain::signal || d == Domain::phase; };
        if (! std::all_of (inputs.begin(), inputs.end(), typed)) return false;
        for (const auto& p : parameters)
            if (! std::isfinite (p.value) || ! std::isfinite (p.minimum) || ! std::isfinite (p.maximum)
                || p.minimum > p.value || p.value > p.maximum) return false;
        for (size_t i = 0; i < instructions.size(); ++i)
        {
            const auto& n = instructions[i];
            const auto before = inputs.size() + i;
            const auto signal = [&](size_t ref) { return ref < before && domain (ref) == Domain::signal; };
            if (! typed (n.domain)) return false;
            switch (n.kind)
            {
                case Kind::constant:
                    if (! std::isfinite (n.value)) return false;
                    break;
                case Kind::parameter:
                    if (n.a >= parameters.size() || n.domain != Domain::signal) return false;
                    break;
                case Kind::history:
                    if (domain (n.a) != n.domain || ! std::isfinite (n.value)) return false;
                    break;
                case Kind::clamp:
                    if (! signal (n.a) || n.domain != Domain::signal || ! std::isfinite (n.value)
                        || ! std::isfinite (n.upper) || n.value > n.upper) return false;
                    break;
                case Kind::operation:
                {
                    const bool phaseProduct = n.op == Op::product && n.domain == Domain::phase;
                    if (n.op < Op::sum || n.op >= Op::count || n.a >= before
                        || domain (n.a) != ((n.op == Op::phaseSine || phaseProduct) ? Domain::phase : Domain::signal)
                        || (binary (n.op) && ! signal (n.b))
                        || n.domain != ((n.op == Op::phaseWrap || phaseProduct) ? Domain::phase : Domain::signal)) return false;
                    break;
                }
                default: return false;
            }
        }
        return std::all_of (outputs.begin(), outputs.end(), [&](size_t out) { return domain (out).has_value(); });
    }
};

inline size_t append (Genome& g, Instruction n)
{
    const auto reg = g.inputs.size() + g.instructions.size();
    g.instructions.push_back (n);
    return reg;
}

// Inline a reusable subgraph while preserving tied parameters and local
// histories. Each insertion owns its own parameter and history storage.
inline std::optional<std::vector<size_t>> insert (Genome& host, const Genome& part, std::span<const size_t> arguments)
{
    if (&host == &part || ! part.valid() || arguments.size() != part.inputs.size()
        || host.instructions.size() + part.instructions.size() > 4096
        || host.parameters.size() + part.parameters.size() > 1024) return {};
    for (size_t i = 0; i < arguments.size(); ++i)
        if (host.domain (arguments[i]) != part.inputs[i]) return {};
    const auto parameterBase = host.parameters.size(), first = host.inputs.size() + host.instructions.size();
    const auto map = [&](size_t ref)
    {
        return ref < arguments.size() ? arguments[ref] : first + ref - arguments.size();
    };
    host.parameters.insert (host.parameters.end(), part.parameters.begin(), part.parameters.end());
    for (auto n : part.instructions)
    {
        if (n.kind == Kind::parameter) n.a += parameterBase;
        if (n.kind == Kind::history || n.kind == Kind::clamp || n.kind == Kind::operation) n.a = map (n.a);
        if (n.kind == Kind::operation && binary (n.op)) n.b = map (n.b);
        host.instructions.push_back (n);
    }
    std::vector<size_t> outputs;
    for (size_t ref : part.outputs) outputs.push_back (map (ref));
    return outputs;
}

class Voice
{
public:
    explicit Voice (const Genome& g)
        : regs (g.inputs.size() + g.instructions.size()), history (g.instructions.size())
    {
        for (size_t i = 0; i < history.size(); ++i)
            if (g.instructions[i].kind == Kind::history) history[i].value = g.instructions[i].value;
    }

    void detach()
    {
        for (auto& h : history) h.slope = 0;
    }

    bool step (const Genome& g, std::span<const double> inputs, std::span<Tangent> outputs,
               size_t axis = size_t (-1), std::span<const double> overrides = {})
    {
        if (outputs.size() != g.outputs.size() || inputs.size() != g.inputs.size()
            || regs.size() != inputs.size() + g.instructions.size() || history.size() != g.instructions.size()
            || (! overrides.empty() && overrides.size() != g.parameters.size())) return false;
        for (size_t i = 0; i < inputs.size(); ++i)
        {
            if (! std::isfinite (inputs[i])) return false;
            regs[i] = { inputs[i], 0 };
        }
        for (size_t i = 0; i < g.instructions.size(); ++i)
        {
            const auto& n = g.instructions[i];
            auto& out = regs[inputs.size() + i];
            switch (n.kind)
            {
                case Kind::constant: out = { n.value, 0 }; break;
                case Kind::parameter:
                {
                    const auto& p = g.parameters[n.a];
                    const double v = overrides.empty() ? p.value : overrides[n.a];
                    out = { std::clamp (v, p.minimum, p.maximum),
                            n.a == axis && v > p.minimum && v < p.maximum ? 1.0 : 0.0 };
                    break;
                }
                case Kind::history: out = history[i]; break;
                case Kind::clamp:
                {
                    const auto a = regs[n.a];
                    out = { std::clamp (a.value, n.value, n.upper),
                            a.value > n.value && a.value < n.upper ? a.slope : 0 };
                    break;
                }
                case Kind::operation:
                {
                    const auto a = regs[n.a];
                    out = applyTangent (n.op, a, binary (n.op) ? regs[n.b] : Tangent {}, history[i]);
                    if (stateful (n.op))
                    {
                        const auto update = n.op == Op::leaky ? out : a;
                        history[i] = { std::clamp (update.value, -4.0, 4.0),
                            std::abs (update.value) < 4 ? update.slope : 0 };
                    }
                    break;
                }
            }
            if (! std::isfinite (out.value) || ! std::isfinite (out.slope)) return false;
        }
        for (size_t i = 0; i < g.instructions.size(); ++i)
            if (g.instructions[i].kind == Kind::history) history[i] = regs[g.instructions[i].a];
        for (size_t i = 0; i < outputs.size(); ++i) outputs[i] = regs[g.outputs[i]];
        return true;
    }

private:
    std::vector<Tangent> regs, history;
};

struct Loss { double mse = 0; std::vector<double> gradient; };

// Interleaved ports within a sequence. Each tangent propagates through
// the same temporal schedule as the primal, up to the detach boundary.
inline std::optional<Loss> differentiate (const Genome& g, std::span<const double> input,
    std::span<const double> target, size_t truncation, const std::function<bool()>& stop)
{
    if (! g.valid() || input.empty() || input.size() % g.inputs.size() != 0
        || target.size() / g.outputs.size() != input.size() / g.inputs.size()
        || target.size() % g.outputs.size() != 0) return {};
    Loss result;
    result.gradient.resize (g.parameters.size());
    std::vector<Tangent> output (g.outputs.size());
    const size_t frames = input.size() / g.inputs.size();
    for (size_t axis = 0; axis <= g.parameters.size(); ++axis)
    {
        Voice voice (g);
        for (size_t i = 0; i < frames; ++i)
        {
            if ((i % 64) == 0 && stop()) return {};
            if (truncation && i % truncation == 0) voice.detach();
            if (! voice.step (g, input.subspan (i * g.inputs.size(), g.inputs.size()), output, axis)) return {};
            for (size_t out = 0; out < output.size(); ++out)
            {
                const double error = output[out].value - target[i * output.size() + out];
                if (! std::isfinite (error)) return {};
                if (axis == g.parameters.size()) result.mse += error * error;
                else result.gradient[axis] += 2 * error * output[out].slope;
            }
        }
    }
    result.mse /= double (target.size());
    for (auto& slope : result.gradient) slope /= double (target.size());
    if (! std::isfinite (result.mse)
        || ! std::all_of (result.gradient.begin(), result.gradient.end(), [](double v) { return std::isfinite (v); })) return {};
    return result;
}

inline bool refine (Genome& g, std::span<const double> input, std::span<const double> target,
                    size_t truncation, const std::function<bool()>& stop)
{
    const auto loss = differentiate (g, input, target, truncation, stop);
    if (! loss) return false;
    auto candidate = g;
    for (double step = 0.25; step >= 0.015625 && ! stop(); step *= 0.5)
    {
        for (size_t i = 0; i < g.parameters.size(); ++i)
        {
            const auto& base = g.parameters[i];
            candidate.parameters[i].value = std::clamp (base.value - step * std::clamp (loss->gradient[i], -1.0, 1.0),
                                                       base.minimum, base.maximum);
        }
        const auto trial = differentiate (candidate, input, target, truncation, stop);
        if (trial && trial->mse < loss->mse)
        {
            g.parameters = std::move (candidate.parameters);
            return true;
        }
    }
    return false;
}

struct Migrated
{
    Genome graph;
    std::array<size_t, continuousCount> parameters {};
};

inline Migrated migrate (const Program& old)
{
    Migrated converted;
    converted.parameters.fill (size_t (-1));
    auto& g = converted.graph;
    g.inputs = { Domain::signal };
    const auto parameter = [&](size_t index, double value, double lower, double upper)
    {
        converted.parameters[index] = g.parameters.size();
        g.parameters.push_back ({ value, lower, upper });
        return append (g, { Kind::parameter, Op::sum, Domain::signal, g.parameters.size() - 1 });
    };
    const auto op = [&](Op f, size_t a, size_t b = 0)
    {
        return append (g, { Kind::operation, f, f == Op::phaseWrap ? Domain::phase : Domain::signal, a, b });
    };
    const auto drive = parameter (1, old.drive, 0.5, 1.5);
    const auto x = op (Op::product, 0, drive);
    const auto history = append (g, { Kind::history });
    std::array<size_t, Program::size + 4> r {
        append (g, { Kind::clamp, Op::sum, Domain::signal, x, 0, -1, 1 }), history,
        append (g, { Kind::constant, Op::sum, Domain::signal, 0, 0, 0.5 }),
        append (g, { Kind::constant, Op::sum, Domain::signal, 0, 0, -0.5 }) };
    const auto used = active (old);
    for (int i = 0; i < Program::size; ++i)
    {
        if (! used[i + 4]) continue;
        const auto& n = old.graph[i];
        // A weighted phase remains a phase. A dedicated phase-domain
        // multiplier below retains the original phase-sine semantics.
        const auto wa = parameter (3 + 2 * i, n.weightA, -2, 2);
        const auto wb = parameter (4 + 2 * i, n.weightB, -2, 2);
        const auto a = op (Op::product, r[n.a], wa);
        if (n.op == Op::phaseSine) g.instructions[a - 1].domain = Domain::phase;
        const auto b = binary (n.op) ? op (Op::product, r[n.b], wb) : 0;
        r[i + 4] = op (n.op, a, b);
    }
    const auto scaled = op (Op::product, r[old.output], parameter (0, old.scale, -2, 2));
    const auto y = append (g, { Kind::clamp, Op::sum, Domain::signal, scaled, 0, -1, 1 });
    const auto feedback = parameter (2, old.feedback, 0, 0.45);
    g.instructions[history - 1].a = op (Op::product, y, feedback);
    g.outputs = { y };
    return converted;
}
}
