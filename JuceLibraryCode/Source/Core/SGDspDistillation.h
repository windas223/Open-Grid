#pragma once

#include "SGDspScaleGradient.h"
#include "SGDspGraphGenome.h"
#include <numeric>
#include <optional>

namespace sg::discovery
{
struct Approximation
{
    Program program;
    int before = 0, after = 0;
    double trainingError = 0, validationError = 0;
};

inline auto distillationProbe (unsigned seed, bool validate)
{
    std::array<double, 768> signal {};
    std::mt19937 rng (seed);
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double t = double (i);
        const double n = (double (rng() & 65535u) / 32767.5 - 1) * (validate ? 0.21 : 0.13);
        const double a = validate ? 0.29 : 0.11, b = validate ? 0.51 : 0.27;
        const double envelope = 0.2 + 0.8 * double (i % 173) / 172;
        signal[i] = envelope * (0.50 * std::sin (a * t + 0.00012 * t * t) + 0.22 * std::cos (b * t) + n);
        if (i % 191 == 0) signal[i] = (i % 2 == 0 ? 1 : -1);
    }
    return signal;
}

template <size_t N>
std::array<double, N> renderProbe (const Program& p, const std::array<double, N>& input)
{
    std::array<double, N> output {};
    State local {};
    double feedback = 0;
    for (size_t i = 0; i < N; ++i)
    {
        output[i] = std::clamp (p.scale * sample (p, input[i], feedback, &local), -1.0, 1.0);
        feedback = p.feedback * output[i];
    }
    return output;
}

inline int operators (const Program& p)
{
    const auto used = active (p);
    return int (std::count (used.begin() + 4, used.end(), true));
}

inline void discoverControls (Program& p, unsigned seed)
{
    const auto probe = distillationProbe (seed ^ 0x7c391ee1u, false);
    const auto confirm = distillationProbe (seed ^ 0x631bc421u, true);
    const auto compare = [](const auto& a, const auto& b)
    {
        double aa = 0, bb = 0, ab = 0;
        size_t clipped = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            if (! std::isfinite (a[i]) || ! std::isfinite (b[i])) return -1.0;
            aa += a[i] * a[i]; bb += b[i] * b[i]; ab += a[i] * b[i];
            clipped += std::abs (a[i]) >= 0.999 || std::abs (b[i]) >= 0.999;
        }
        if (std::min (aa, bb) < a.size() * 1e-5 || clipped > a.size() / 2) return -1.0;
        return std::sqrt (std::clamp (1 - ab * ab / (aa * bb), 0.0, 1.0));
    };
    auto low = p, high = p;
    low.drive = 0.5; high.drive = 1.5;
    p.exposeDrive = compare (renderProbe (low, probe), renderProbe (high, probe)) >= 0.08
        && compare (renderProbe (low, confirm), renderProbe (high, confirm)) >= 0.08;
    low = p; high = p;
    low.feedback = 0; high.feedback = 0.45;
    p.exposeFeedback = active (p)[1]
        && compare (renderProbe (low, probe), renderProbe (high, probe)) >= 0.05
        && compare (renderProbe (low, confirm), renderProbe (high, confirm)) >= 0.05;
    if (p.exposeDrive && p.exposeFeedback)
        for (double drive : { 0.5, 1.5 })
        {
            low.drive = high.drive = drive;
            if (compare (renderProbe (low, confirm), renderProbe (high, confirm)) < 0.0)
                p.exposeFeedback = false;
        }
    p.exposedEdges.fill (false);
    const auto used = active (p);
    std::vector<std::pair<double, int>> ranked;
    for (int edge = 0; edge < 2 * Program::size; ++edge)
    {
        if (! used[edge / 2 + 4] || (edge % 2 && ! binary (p.graph[edge / 2].op))) continue;
        low = high = p;
        edgeWeight (low, edge) = -2; edgeWeight (high, edge) = 2;
        const auto novelty = std::min (compare (renderProbe (low, probe), renderProbe (high, probe)),
                                        compare (renderProbe (low, confirm), renderProbe (high, confirm)));
        if (novelty >= 0.08) ranked.emplace_back (novelty, edge);
    }
    std::sort (ranked.rbegin(), ranked.rend());
    for (const auto& entry : ranked)
    {
        const int edge = entry.second;
        bool safe = true;
        for (int other = 0; other < 2 * Program::size && safe; ++other)
            if (p.exposedEdges[other])
                for (double endpoint : { -2.0, 2.0 })
                {
                    low = high = p;
                    edgeWeight (low, edge) = -2; edgeWeight (high, edge) = 2;
                    edgeWeight (low, other) = edgeWeight (high, other) = endpoint;
                    safe &= compare (renderProbe (low, confirm), renderProbe (high, confirm)) >= 0;
                }
        if (safe) p.exposedEdges[edge] = true;
        if (std::count (p.exposedEdges.begin(), p.exposedEdges.end(), true) == 2) break;
    }
}

template <class Stop>
std::optional<Approximation> distill (const Program& original, unsigned seed, Stop stop, int attempts = 96)
{
    const int originalSize = operators (original);
    if (originalSize < 2 || stop()) return {};
    const auto training = distillationProbe (seed ^ 0x0c195e21u, false);
    const auto selection = distillationProbe (seed ^ 0xf0f35ba1u, false);
    const auto validation = distillationProbe (seed ^ 0x8c1be40fu, true);
    const auto trainTarget = renderProbe (original, training);
    const auto selectionTarget = renderProbe (original, selection);
    const auto validationTarget = renderProbe (original, validation);
    const auto error = [] (const auto& render, const auto& target)
    {
        double energy = 0, residual = 0, peak = 0;
        for (size_t i = 0; i < target.size(); ++i)
        {
            if (! std::isfinite (render[i]) || ! std::isfinite (target[i]))
                return std::pair { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() };
            const double e = render[i] - target[i];
            residual += e * e;
            energy += target[i] * target[i];
            peak = std::max (peak, std::abs (e));
        }
        return std::pair { std::sqrt (residual / std::max (energy, 1e-10)), peak };
    };
    std::array<std::optional<Approximation>, Program::size> frontier;
    std::array<double, Program::size> merit;
    merit.fill (std::numeric_limits<double>::infinity());
    std::set<std::string> seen;
    std::mt19937 rng (seed);
    for (int attempt = 0; attempt < std::clamp (attempts, 24, 144) && ! stop(); ++attempt)
    {
        auto candidate = original;
        if (attempt < Program::size + 4) candidate.output = attempt;
        else
        {
            const auto used = active (original);
            const int reg = 4 + int (rng() % Program::size);
            if (! used[reg]) continue;
            const int bypass = int (rng() % reg);
            for (int i = reg - 3; i < Program::size; ++i)
            {
                if (candidate.graph[i].a == reg) candidate.graph[i].a = bypass;
                if (candidate.graph[i].b == reg) candidate.graph[i].b = bypass;
            }
            if (candidate.output == reg) candidate.output = bypass;
            if (attempt % 3 == 0) mutate (candidate, rng);
        }
        repair (candidate);
        simplify (candidate);
        const int size = operators (candidate);
        if (size == 0 || size >= originalSize || ! active (candidate)[0]
            || ! seen.insert (source (candidate)).second) continue;

        auto cost = error (renderProbe (candidate, training), trainTarget).first;
        auto unit = candidate;
        unit.scale = 1;
        const auto unscaled = renderProbe (unit, training);
        const double norm = std::inner_product (unscaled.begin(), unscaled.end(), unscaled.begin(), 0.0);
        if (norm > 1e-10)
        {
            unit.scale = std::clamp (std::inner_product (unscaled.begin(), unscaled.end(), trainTarget.begin(), 0.0) / norm,
                                     0.125, 2.0);
            const double adjusted = error (renderProbe (unit, training), trainTarget).first;
            if (adjusted < cost) { candidate = unit; cost = adjusted; }
        }
        for (double step : { 0.20, 0.08, 0.035, 0.012 })
        {
            const double start = candidate.scale;
            double best = start;
            for (double direction : { -1.0, 1.0 })
            {
                candidate.scale = std::clamp (start + direction * step, 0.125, 2.0);
                const double trial = error (renderProbe (candidate, training), trainTarget).first;
                if (trial < cost) { cost = trial; best = candidate.scale; }
            }
            candidate.scale = best;
        }
        const auto [residual, peak] = error (renderProbe (candidate, selection), selectionTarget);
        if (residual > 0.015 || peak > 0.035 || residual >= merit[size]) continue;
        merit[size] = residual;
        frontier[size] = Approximation { candidate, originalSize, size, cost };
    }
    if (stop()) return {};
    // Keep only nondominated size/error points, then freeze one hypothesis
    // before consulting the independent validation probe.
    double bestError = std::numeric_limits<double>::infinity(), bestScore = bestError;
    std::optional<Approximation> selected;
    for (int size = 1; size < originalSize; ++size)
        if (frontier[size] && merit[size] < bestError)
        {
            bestError = merit[size];
            const double score = bestError + 0.002 * size;
            if (score < bestScore) { selected = frontier[size]; bestScore = score; }
        }
    if (! selected) return {};
    auto lowered = graph::migrate (selected->program);
    if (graph::refine (lowered.graph, training, trainTarget, 64, stop))
    {
        auto tuned = selected->program;
        const auto value = [&](size_t index) { return lowered.graph.parameters[lowered.parameters[index]].value; };
        tuned.scale = std::clamp (value (0), 0.125, 2.0);
        tuned.drive = value (1);
        tuned.feedback = value (2);
        for (int edge = 0; edge < 2 * Program::size; ++edge)
            if (lowered.parameters[3 + edge] != size_t (-1)) edgeWeight (tuned, edge) = value (3 + edge);
        const auto fitted = error (renderProbe (tuned, selection), selectionTarget);
        if (fitted.first <= 0.015 && fitted.second <= 0.035
            && fitted.first < error (renderProbe (selected->program, selection), selectionTarget).first)
            selected->program = tuned;
    }
    if (stop()) return {};
    const auto [residual, peak] = error (renderProbe (selected->program, validation), validationTarget);
    if (residual > 0.015 || peak > 0.035) return {};
    selected->validationError = residual;
    return selected;
}
}
