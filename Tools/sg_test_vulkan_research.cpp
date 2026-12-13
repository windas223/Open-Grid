#include "SGVulkanNeural.h"
#include "SGVulkanTypedGraph.h"
#include <cstdio>

int main()
{
    using namespace sg;
    for (int kernel = 0; kernel < int (vulkan::Kernel::count); ++kernel)
    {
        const auto code = vulkan::equationShader (static_cast<vulkan::Kernel> (kernel));
        if (code.size() <= 5 || code[0] != spv::MagicNumber || code[1] != 0x00010000) return 1;
        for (size_t offset = 5; offset < code.size();)
        {
            const auto count = code[offset] >> 16;
            if (count == 0 || count > code.size() - offset) return 2;
            offset += count;
        }
    }

    namespace tg = discovery::graph;
    tg::Genome graph;
    graph.inputs = { discovery::Domain::signal };
    graph.parameters = {{0.5,0,1}};
    const auto weight = tg::append(graph,{tg::Kind::parameter,discovery::Op::sum,discovery::Domain::signal,0});
    graph.outputs = {tg::append(graph,{tg::Kind::operation,discovery::Op::product,discovery::Domain::signal,0,weight})};
    std::vector<uint32_t> packed;
    if(!vulkan::typedCompatible(graph)) return 40;
    vulkan::packTyped(packed,graph);
    if(packed.size()!=vulkan::typedRecord || packed[0]!=vulkan::typedInputs+1) return 41;
    auto largeGraph=graph;
    for (size_t i=0;i<120;++i)
        largeGraph.outputs={tg::append(largeGraph,{tg::Kind::operation,discovery::Op::saturate,discovery::Domain::signal,largeGraph.outputs[0]})};
    if (!vulkan::typedCompatible(largeGraph)) return 43;
    std::vector<uint32_t> largePacked;
    vulkan::packTyped(largePacked,largeGraph);
    if(largePacked.size()!=vulkan::typedRecord) return 44;
    auto recurrentGraph=graph;
    recurrentGraph.outputs={tg::append(recurrentGraph,{tg::Kind::history,discovery::Op::sum,discovery::Domain::signal,graph.outputs[0]})};
    if(vulkan::typedCompatible(recurrentGraph)) return 42;
    std::vector<uint32_t> recurrentPacked;
    vulkan::packTyped (recurrentPacked, recurrentGraph, true);
    if (recurrentPacked.size() != vulkan::typedRecord || recurrentPacked[11] != 14
        || recurrentPacked[15] != vulkan::typedInputs + 1) return 45;
    std::vector<discovery::Program> programs;
    for (int i = 0; i < discovery::statelessOps; ++i)
    {
        discovery::Program p {};
        p.graph[0] = { static_cast<discovery::Op> (i), 0, 2 };
        p.output = 4;
        if (p.graph[0].op == discovery::Op::phaseSine)
        {
            p.graph[0] = { discovery::Op::phaseWrap, 0, 0 };
            p.graph[1] = { discovery::Op::phaseSine, 4, 0 };
            p.output = 5;
        }
        programs.push_back (p);
    }
    discovery::Program recursive {};
    recursive.graph[0] = { discovery::Op::sum, 0, 1 };
    recursive.output = 4;
    if (vulkan::compatible (recursive)
        || ! std::all_of (programs.begin(), programs.end(), vulkan::compatible)) return 3;
    auto delay = recursive;
    delay.graph[0] = { discovery::Op::delay, 0, 0 };
    if (vulkan::compatible (delay)) return 16;
    programs.push_back (recursive);
    const auto signals = research::scoutSignals (48000, 13, research::Objective::dynamics);
    const auto sequential = vulkan::evaluateCpu (recursive, signals);
    const auto delayed = vulkan::evaluateCpu (delay, signals);
    for (size_t i = 0; i < sequential.size(); ++i)
    {
        const double state = i % research::scoutFrames == 0 ? 0 : sequential[i - 1] * 0.25;
        if (std::abs (sequential[i] - std::clamp (signals[i] + state, -1.0, 1.0)) > 1e-12) return 4;
        if (delayed[i] != (i % research::scoutFrames == 0 ? 0 : signals[i - 1])) return 17;
    }
    vulkan::Research gpu;
    vulkan::Budget config;
    config.backend = vulkan::Backend::cpu;
    const auto active = [] { return false; };
    if (! gpu.rank (programs, signals, config, active).empty() || ! gpu.info().device.empty()) return 5;
    config.backend = vulkan::Backend::vulkan;
    if (! gpu.rank (programs, signals, config, [] { return true; }).empty()) return 6;
    if (! gpu.detect())
    {
        std::printf ("Vulkan hardware test unavailable: %s\n", gpu.info().status.c_str());
        return gpu.info().device.empty() ? 77 : 7;
    }
    auto trainable = graph;
    const auto history = tg::append (trainable, { tg::Kind::history });
    const auto mixed = tg::append (trainable, { tg::Kind::operation, discovery::Op::sum,
                                             discovery::Domain::signal, 0, history });
    const auto output = tg::append (trainable, { tg::Kind::operation, discovery::Op::product,
                                              discovery::Domain::signal, mixed, weight });
    trainable.outputs = { output };
    trainable.instructions[history - trainable.inputs.size()].a = output;
    std::array<double, vulkan::samples> desired {};
    double previous = 0;
    for (size_t t = 0; t < desired.size(); ++t)
        desired[t] = previous = 0.3 * (signals[t] + previous);
    if (!vulkan::refineRecurrent (gpu.workerContext(), trainable, signals, desired, config, active)
        || !(trainable.parameters.front().value < 0.5)) return 46;
    const auto measured = gpu.rank (programs, signals, config, active, true);
    if (measured.size() != programs.size() || gpu.lastBatch().gpuCount != programs.size() - 1
        || ! std::isnan (measured.back())) return 8;
    for (size_t i = 0; i + 1 < programs.size(); ++i)
    {
        const auto cpu = vulkan::evaluateCpu (programs[i], signals);
        const auto score = research::scoreScout (signals, [&] (int j, double) { return cpu[j]; });
        if (! std::isfinite (measured[i]) || std::abs (measured[i] - score) > 0.002) return 9;
    }
    discovery::Program differentiable {};
    differentiable.graph[0] = { discovery::Op::saturate, 0, 0 };
    differentiable.output = 4;
    differentiable.drive = 1.3;
    differentiable.graph[0].weightA = 0.7;
    const std::array gradientPrograms { differentiable, recursive };
    const auto gradients = gpu.gradients (gradientPrograms, signals, config, active);
    if (gradients.size() != 2 || ! gradients[0] || gradients[1]) return 18;
    for (int i = 0; i < 2; ++i)
        if (std::abs ((*gradients[0])[i] - discovery::levelObjective (differentiable, signals, 0.12,
            static_cast<discovery::Continuous> (i)).slope) > 0.0007) return 19;
    vulkan::NeuralCompute neural (gpu.workerContext(), config, active);
    std::array<neuraldiscovery::TrainingSample, vulkan::samples> batch {};
    for (size_t i = 0; i < batch.size(); ++i)
        batch[i] = { signals[i], i >= 4 ? signals[i - 4] : 0, 0.18 * signals[i] };
    neuraldiscovery::Model model;
    model.shape = { 2, 4, false };
    model.weights = { 1.2, 0.3, -0.1, 0.8, -0.7, 0.1, 0.2, 0.1 };
    std::array<double, vulkan::samples> predictions;
    for (const bool periodic : { false, true })
    {
        model.shape.periodic = periodic;
        neuraldiscovery::Weights gradient {};
        if (! neural.gradient (model, batch, gradient) || ! neural.infer (model, batch, predictions)) return 10;
        const auto reference = neuraldiscovery::gradientCpu (model, batch);
        for (size_t j = 0; j < gradient.size(); ++j)
            if (std::abs (reference[j] - gradient[j]) > 0.001 * (1 + std::abs (reference[j]))) return 11;
        for (size_t i = 0; i < batch.size(); ++i)
            if (std::abs (predictions[i] - neuraldiscovery::residual (model, batch[i].x, batch[i].delayed)) > 0.0002)
                return 12;
    }
    std::array<double, vulkan::samples> tone;
    for (size_t i = 0; i < tone.size(); ++i)
        tone[i] = std::sin (2 * std::numbers::pi * 19 * double (i) / tone.size());
    std::array<std::complex<double>, vulkan::samples> bins;
    if (! neural.fft (tone, bins) || std::abs (bins[19] - std::complex<double> (0, -128)) > 0.005
        || std::abs (bins[tone.size() - 19] - std::complex<double> (0, 128)) > 0.005) return 13;
    for (size_t i = 0; i < bins.size(); ++i)
        if (i != 19 && i != tone.size() - 19 && std::abs (bins[i]) > 0.001) return 14;
    config.bytes = 0;
    return gpu.rank (programs, signals, config, active).empty() && gpu.info().poolBytes == 0 ? 0 : 15;
}
