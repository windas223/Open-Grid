#pragma once

#include "SGDspNeuralDiscovery.h"
#include "SGVulkanResearch.h"
#include <complex>
#include <numbers>

namespace sg::vulkan
{
class NeuralCompute
{
public:
    NeuralCompute (Context& device, Budget limits, std::function<bool()> stop)
        : context (device), budget (limits), stopped (std::move (stop)) {}

    size_t trainedSamples = 0, inferredSamples = 0, fftCount = 0;
    double trainingMs = 0;

    bool gradient (const neuraldiscovery::Model& model, std::span<const neuraldiscovery::TrainingSample> batch,
                   neuraldiscovery::Weights& destination)
    {
        if (trainingDisabled || budget.backend == Backend::cpu || batch.size() != samples) return false;
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        if (! neural (model, batch, true)) { trainingDisabled = true; return false; }
        neuraldiscovery::Weights sum {};
        for (size_t row = 0; row < batch.size(); ++row)
            for (int j = 0; j < model.shape.units * 4; ++j)
                sum[j] += unpack (output[row * neuralOutput + 1 + j]);
        const auto time = std::chrono::duration<double, std::milli> (Clock::now() - start).count();
        if (budget.backend == Backend::automatic && trainedSamples <= samples)
        {
            const auto cpuStart = Clock::now();
            const auto reference = neuraldiscovery::gradientCpu (model, batch);
            const auto cpuTime = std::chrono::duration<double, std::milli> (Clock::now() - cpuStart).count();
            for (size_t j = 0; j < sum.size(); ++j)
                if (! close (sum[j], reference[j], 0.003))
                {
                    trainingDisabled = true;
                    return false;
                }
            if (trainedSamples == samples && time > cpuTime) trainingDisabled = true;
        }
        destination = sum;
        trainingMs += time;
        trainedSamples += batch.size();
        return true;
    }

    bool infer (const neuraldiscovery::Model& model, std::span<const neuraldiscovery::TrainingSample> batch,
                std::span<double> predictions)
    {
        if (budget.backend == Backend::cpu || predictions.size() != batch.size() || ! neural (model, batch, false)) return false;
        for (size_t i = 0; i < predictions.size(); ++i) predictions[i] = unpack (output[i]);
        inferredSamples += batch.size();
        return true;
    }

    // Radix-2 forward FFT. Stages reuse the same bounded mapped allocation.
    bool fft (std::span<const double> source, std::span<std::complex<double>> bins)
    {
        if (budget.backend == Backend::cpu || source.size() != samples || bins.size() != samples
            || std::any_of (source.begin(), source.end(), [](double v) { return ! std::isfinite (v); })) return false;
        for (uint32_t i = 0; i < samples; ++i)
        {
            uint32_t reversed = 0;
            for (uint32_t bit = 1; bit < samples; bit *= 2) reversed = reversed * 2 + ((i & bit) != 0);
            spectrum[reversed * 2] = pack (source[i]);
            spectrum[reversed * 2 + 1] = 0;
        }
        for (uint32_t half = 1; half < samples; half *= 2)
        {
            input[0] = half;
            std::copy (spectrum.begin(), spectrum.end(), input.begin() + 1);
            for (uint32_t j = 0; j < half; ++j)
            {
                const double angle = -std::numbers::pi * j / half;
                input[1 + samples * 2 + j * 2] = pack (std::cos (angle));
                input[2 + samples * 2 + j * 2] = pack (std::sin (angle));
            }
            if (! context.evaluateKernel (Kernel::fftStage,
                std::span (input).first (1 + samples * 2 + half * 2), spectrum, budget.bytes, stopped)) return false;
        }
        const auto bin = [&] (size_t i)
        {
            return std::complex<double> (unpack (spectrum[2 * i]), unpack (spectrum[2 * i + 1]));
        };
        for (size_t i = 0; i < samples; ++i)
            if (! std::isfinite (bin (i).real()) || ! std::isfinite (bin (i).imag())) return false;
        for (const size_t i : { size_t (0), size_t (1), size_t (19), size_t (63), size_t (127), size_t (128) })
        {
            std::complex<double> reference {};
            for (size_t j = 0; j < samples; ++j)
                reference += source[j] * std::polar (1.0, -2 * std::numbers::pi * double (i * j) / samples);
            if (std::abs (reference - bin (i)) > 0.0003 * (1 + std::abs (reference))) return false;
        }
        for (size_t i = 0; i < samples; ++i) bins[i] = bin (i);
        ++fftCount;
        return true;
    }

private:
    static uint32_t pack (double x) { return std::bit_cast<uint32_t> (static_cast<float> (x)); }
    static float unpack (uint32_t x) { return std::bit_cast<float> (x); }
    static bool close (double a, double b, double tolerance)
    {
        return std::isfinite (a) && std::isfinite (b) && std::abs (a - b) <= tolerance * (1 + std::abs (b));
    }

    bool neural (const neuraldiscovery::Model& model, std::span<const neuraldiscovery::TrainingSample> batch, bool gradient)
    {
        if (batch.size() != samples || model.shape.units < 1 || model.shape.units > 4 || stopped()) return false;
        input[0] = model.shape.periodic ? 1u : 0u;
        for (int j = 0; j < 16; ++j) input[1 + j] = j < model.shape.units * 4 ? pack (model.weights[j]) : 0;
        for (size_t i = 0; i < batch.size(); ++i)
        {
            const size_t offset = neuralHeader + i * neuralInput;
            input[offset] = pack (batch[i].x);
            input[offset + 1] = pack (batch[i].delayed);
            input[offset + 2] = pack (batch[i].baselineError);
        }
        const size_t stride = gradient ? neuralOutput : 1;
        auto result = std::span (output).first (samples * stride);
        if (! context.evaluateKernel (gradient ? Kernel::neuralGradient : Kernel::neuralInference,
            std::span (input).first (neuralHeader + samples * neuralInput), result, budget.bytes, stopped)
            || std::any_of (result.begin(), result.end(), [](auto v) { return ! std::isfinite (unpack (v)); })) return false;
        for (size_t i = 0; i < samples; i += 47)
        {
            neuraldiscovery::Weights derivatives {};
            const auto& s = batch[i];
            const double y = neuraldiscovery::residual (model, s.x, s.delayed, gradient ? &derivatives : nullptr);
            if (! close (unpack (output[i * stride]), y, 0.0002)) return false;
            if (gradient)
                for (int j = 0; j < model.shape.units * 4; ++j)
                    if (! close (unpack (output[i * stride + 1 + j]), (s.baselineError + y) * derivatives[j], 0.0005))
                        return false;
        }
        return true;
    }

    Context& context;
    Budget budget;
    std::function<bool()> stopped;
    bool trainingDisabled = false;
    std::array<uint32_t, neuralHeader + samples * neuralInput> input {};
    std::array<uint32_t, samples * neuralOutput> output {};
    std::array<uint32_t, samples * 2> spectrum {};
};

static_assert (neuraldiscovery::batchSize == samples);
}
