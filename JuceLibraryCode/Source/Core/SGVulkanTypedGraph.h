#pragma once
#include "SGDspGraphEvolution.h"
#include "SGVulkanResearch.h"

namespace sg::vulkan
{
namespace typed = discovery::graph;
inline bool typedCompatible (const typed::Genome& g)
{
    return g.valid() && g.inputs.size() <= typedInputs && g.instructions.size() <= typedNodes
        && g.outputs.size() == 1 && std::none_of (g.instructions.begin(), g.instructions.end(), [](const auto& n)
        { return n.kind == typed::Kind::history || (n.kind == typed::Kind::operation && discovery::stateful(n.op)); });
}
inline void packTyped (std::vector<uint32_t>& data, const typed::Genome& g, bool recurrent = false)
{
    const auto ref = [&](size_t r) { return uint32_t(r < g.inputs.size() ? r : typedInputs + r - g.inputs.size()); };
    const auto f = [](double x) { return std::bit_cast<uint32_t>(float(x)); };
    data.push_back(ref(g.outputs.front()));
    for (size_t j=0; j<typedNodes; ++j)
    {
        uint32_t op=12,a=0,b=0, historyTarget=0; double lo=0,hi=0;
        if (j<g.instructions.size())
        {
            const auto& n=g.instructions[j];
            switch(n.kind)
            {
                case typed::Kind::constant: lo=n.value; break;
                case typed::Kind::parameter: lo=g.parameters[n.a].value; break;
                case typed::Kind::clamp: op=13; a=ref(n.a); lo=n.value; hi=n.upper; break;
                case typed::Kind::operation: op=uint32_t(n.op); a=ref(n.a); if(discovery::binary(n.op)) b=ref(n.b); break;
                case typed::Kind::history: if (recurrent) { op=14; lo=n.value; historyTarget=ref(n.a); } break;
                default: break;
            }
        }
        data.insert(data.end(),{op,a,b,f(lo),op == 14 ? historyTarget : f(hi)});
    }
}
inline bool recurrentCompatible (const typed::Genome& graph)
{
    return graph.valid() && graph.inputs.size()==1 && graph.outputs.size()==1 && graph.instructions.size()<=typedNodes
        && std::none_of(graph.instructions.begin(),graph.instructions.end(),[](const auto& n)
            { return n.kind==typed::Kind::operation && discovery::stateful(n.op); });
}
inline bool refineRecurrent (Context& context, typed::Genome& graph, std::span<const double> input,
    std::span<const double> target, Budget budget, const std::function<bool()>& stop)
{
    if (budget.backend == Backend::cpu || !recurrentCompatible(graph) || input.empty()
        || input.size() > samples || input.size() != target.size() || graph.parameters.empty()) return false;
    const auto capacity = std::min<size_t> ({ 256, budget.maxBatch, size_t (budget.bytes / 4 > 1 + samples
        ? (budget.bytes / 4 - 1 - samples) / (typedRecord + samples) : 0) });
    if (capacity < 2) return false;
    const auto loss = [&](const typed::Genome& g, std::span<const uint32_t> gpu = {}) -> std::optional<double>
    {
        typed::Voice voice (g);
        std::array<discovery::Tangent, 1> out;
        double error = 0;
        for (size_t t = 0; t < input.size(); ++t)
        {
            if (stop() || !voice.step (g, std::array { input[t] }, out)) return {};
            if (!gpu.empty() && (!std::isfinite (std::bit_cast<float> (gpu[t]))
                || std::abs (out[0].value - std::bit_cast<float> (gpu[t])) > 0.0005)) return {};
            const auto delta = out[0].value - target[t];
            error += delta * delta;
        }
        return error / input.size();
    };
    const auto baseline = loss (graph);
    if (! baseline) return false;
    auto candidate = graph;
    std::vector<double> gradient (graph.parameters.size());
    for (size_t first = 0; first < gradient.size();)
    {
        const auto axes = std::min (gradient.size() - first, capacity / 2);
        std::vector<uint32_t> packed { uint32_t (2 * axes) };
        for (size_t t = 0; t < samples; ++t)
            packed.push_back (std::bit_cast<uint32_t> (float (t < input.size() ? input[t] : 0)));
        std::vector<double> widths (axes);
        for (size_t k = 0; k < axes; ++k)
        {
            auto& p = candidate.parameters[first + k];
            const double center = p.value;
            p.value = std::max (p.minimum, center - 0.002);
            const double low = p.value;
            packTyped (packed, candidate, true);
            p.value = std::min (p.maximum, center + 0.002);
            widths[k] = p.value - low;
            packTyped (packed, candidate, true);
            p.value = center;
        }
        std::vector<uint32_t> output (2 * axes * samples);
        if (stop() || !context.evaluateTyped (packed, output, packed[0], budget.bytes, stop, true)) return false;
        auto& control = candidate.parameters[first];
        const double center = control.value;
        control.value = std::max (control.minimum, center - 0.002);
        const auto agreement = loss (candidate, std::span (output).first (samples));
        control.value = center;
        if (!agreement) return false;
        for (size_t k = 0; k < axes; ++k)
        {
            double change = 0;
            for (size_t t = 0; t < input.size(); ++t)
            {
                const double lo = std::bit_cast<float> (output[(2 * k) * samples + t]);
                const double hi = std::bit_cast<float> (output[(2 * k + 1) * samples + t]);
                if (!std::isfinite (lo) || !std::isfinite (hi)) return false;
                change += (hi - lo) * (hi + lo - 2 * target[t]);
            }
            if (widths[k] > 0) gradient[first + k] = change / (widths[k] * input.size());
        }
        first += axes;
    }
    for (double step = 0.25; step >= 0.015625 && !stop(); step *= 0.5)
    {
        for (size_t i = 0; i < gradient.size(); ++i)
        {
            const auto& base = graph.parameters[i];
            candidate.parameters[i].value = std::clamp (base.value - step * std::clamp (gradient[i], -1.0, 1.0),
                                                       base.minimum, base.maximum);
        }
        const auto updated = loss (candidate);
        if (updated && *updated < *baseline)
        {
            graph.parameters = std::move (candidate.parameters);
            return true;
        }
    }
    return false;
}
inline std::vector<std::optional<typed::Fingerprint>> scoreTyped (Context& context,
    std::span<const typed::Individual> population, const research::ScoutSignals& signal,
    Budget budget, const std::function<bool()>& stop,
    const std::function<typed::Fingerprint(std::vector<double>)>& oscillatorFitness = {},
    size_t verifyEvery = 1)          // 1: every row compared with the CPU (previous behavior); N: rows 0, N, 2N ... of a batch
{
    std::vector<std::optional<typed::Fingerprint>> result(population.size());
    if(budget.backend==Backend::cpu || stop()) return result;
    const auto capacity=std::min<size_t>({256,budget.maxBatch, size_t(budget.bytes/4 > 1+samples ? (budget.bytes/4-1-samples)/(typedRecord+samples):0)});
    if(!capacity) return result;
    for(int pass=0;pass<(oscillatorFitness?2:1);++pass)
    {
        const bool recurrent=pass==1;
    for(size_t start=0;start<population.size() && !stop();)
    {
        std::vector<size_t> rows; std::vector<uint32_t> input{0};
        for(double x:signal) input.push_back(std::bit_cast<uint32_t>(float(x)));
        while(start<population.size() && rows.size()<capacity)
        {
            const auto i=start++;
            const auto& graph=population[i].graph;
            const bool stateless=typedCompatible(graph);
            const bool compatible=recurrent ? !stateless && recurrentCompatible(graph) : stateless;
            if(compatible && (budget.backend!=Backend::hybrid || i%4!=0))
            { rows.push_back(i); packTyped(input,graph,recurrent); }
        }
        if(rows.empty()) continue;
        input[0]=uint32_t(rows.size()); std::vector<uint32_t> output(rows.size()*samples);
        if(!context.evaluateTyped(input,output,input[0],budget.bytes,stop,recurrent)) break;
        // selective verification: sampled rows are compared with the CPU reference; one mismatch discards the
        // unverified rows of this batch (they fall back to the caller's CPU path)
        bool batchTrusted=true;
        std::vector<size_t> unverified;
        for(size_t r=0;r<rows.size() && !stop();++r)
        {
            const bool verify=verifyEvery<=1 || r%verifyEvery==0;
            if(!verify) unverified.push_back(rows[r]);
            const auto& g=population[rows[r]].graph;
            typed::Voice voice(g); std::vector<double> frame(g.inputs.size()); std::array<discovery::Tangent,1> ref;
            std::vector<double> cycle;
            if(oscillatorFitness) cycle.reserve(samples);
            std::array<double,2> in{},out{}; double prior=0; typed::Fingerprint m; bool ok=true;
            for(size_t i=0;i<samples;++i)
            {
                const double y=std::bit_cast<float>(output[r*samples+i]);
                if(!std::isfinite(y)||std::abs(y)>(oscillatorFitness?8:2)) {ok=false;break;}
                if(verify && (recurrent || i%17==0))
                {
                    for(size_t p=0;p<frame.size();++p) frame[p]=signal[(i+19*p)%samples];
                    if(!voice.step(g,frame,ref)||std::abs(ref[0].value-y)>0.0005) {ok=false;batchTrusted=false;break;}
                }
                if(oscillatorFitness) cycle.push_back(y);
                const auto w=i/research::scoutFrames; in[w]+=signal[i]*signal[i]; out[w]+=y*y;
                m.movement+=std::abs(y-prior); prior=y;
            }
            if(!ok) continue;
            if(oscillatorFitness) { result[rows[r]]=oscillatorFitness(std::move(cycle)); continue; }
            m.energy=(out[0]+out[1])/samples; m.movement/=samples;
            if(std::min(out[0],out[1])>=0.002 && in[0]>0 && in[1]>0)
            {m.contrast=std::min(24.0,std::abs(10*std::log10(out[0]*in[1]/(out[1]*in[0]))));m.valid=true;}
            result[rows[r]]=m;
        }
        if(!batchTrusted) for(size_t row:unverified) result[row].reset();
    }
    }
    return result;
}
}
