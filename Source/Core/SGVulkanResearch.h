#pragma once

#include "SGDspResearch.h"
#include "SGDspScaleGradient.h"
#include "SGVulkanCompute.h"
#include <optional>

namespace sg::vulkan
{
static_assert (samples == std::tuple_size_v<research::ScoutSignals> && genes == discovery::Program::size);
static_assert (int (discovery::Op::sum) == 0 && int (discovery::Op::difference) == 1
            && int (discovery::Op::product) == 2 && int (discovery::Op::saturate) == 3
            && int (discovery::Op::sine) == 4 && int (discovery::Op::magnitude) == 5
            && discovery::statelessOps == equationOpcodes);

struct Budget
{
    Backend backend = Backend::automatic;
    uint64_t bytes = 4 * 1024 * 1024;
    size_t maxBatch = 64;
};

struct Batch
{
    size_t gpuCount = 0, cpuCount = 0;
    double cpuMs = -1, gpuMs = -1, maxError = 0;
    std::string status;
};

inline auto evaluateCpu (const discovery::Program& program, const research::ScoutSignals& signals)
{
    std::array<double, samples> result;
    discovery::State local {};
    for (size_t s = 0; s < result.size(); ++s)
    {
        if (s % research::scoutFrames == 0) local = {};
        result[s] = research::scoutSample (program, signals[s], s % research::scoutFrames == 0 ? 0 : result[s - 1] * program.feedback, &local);
    }
    return result;
}

inline bool compatible (const discovery::Program& program)
{
    if (program.output < 0 || program.output >= discovery::Program::size + 4
        || ! std::isfinite (program.scale) || std::abs (program.scale) > 2
        || ! std::isfinite (program.drive) || program.drive < 0.5 || program.drive > 1.5) return false;
    for (int i = 0; i < discovery::Program::size; ++i)
    {
        const auto& g = program.graph[i];
        if (g.op < discovery::Op::sum || g.op >= discovery::Op::count || g.a < 0 || g.b < 0
            || g.a >= i + 4 || g.b >= i + 4) return false;
    }
    const auto used = discovery::active (program);
    if (used[1]) return false;
    for (int i = 0; i < discovery::Program::size; ++i)
        if (used[i + 4] && discovery::stateful (program.graph[i].op)) return false;
    return true;
}

inline std::vector<uint32_t> packEquations (std::span<const discovery::Program> programs,
                                            const research::ScoutSignals& signals)
{
    const auto count = static_cast<uint32_t> (programs.size());
    std::vector<uint32_t> input;
    input.reserve (1 + samples + count * recordWords);
    input.push_back (count);
    const auto pack = [&] (double v) { input.push_back (std::bit_cast<uint32_t> (static_cast<float> (v))); };
    for (double x : signals) pack (x);
    for (const auto& p : programs)
    {
        pack (p.scale);
        input.push_back (static_cast<uint32_t> (p.output));
        for (const auto& g : p.graph)
        {
            input.push_back (static_cast<uint32_t> (g.op));
            input.push_back (static_cast<uint32_t> (g.a));
            input.push_back (static_cast<uint32_t> (g.b));
            pack (g.weightA);
            pack (g.weightB);
        }
        pack (p.drive);
    }
    return input;
}

class Research
{
public:
    explicit Research (Context::ReadCache read = {}, Context::WriteCache write = {})
        : context (std::move (read), std::move (write)) {}

    bool detect()
    {
        if (! context.available()) return false;
        context.refreshMemory();
        return true;
    }
    const Telemetry& info() const { return context.info(); }
    Context& workerContext() { return context; }
    const Batch& lastBatch() const { return last; }

    // Independent stateless equations share one GPU dispatch. Stateful
    // programs and failed audits return no result and use CPU BPTT.
    std::vector<std::optional<std::array<double, 3>>> gradients (
        std::span<const discovery::Program> programs, const research::ScoutSignals& signals,
        Budget limits, const std::function<bool()>& stop)
    {
        std::vector<std::optional<std::array<double, 3>>> results (programs.size());
        if (limits.backend == Backend::cpu || (limits.backend == Backend::automatic && ! preferGpu)) return results;
        std::vector<size_t> rows;
        std::vector<discovery::Program> batch;
        for (size_t i = 0; i < programs.size() && batch.size() < std::min<size_t> (limits.maxBatch, 256); ++i)
            if (compatible (programs[i])) { rows.push_back (i); batch.push_back (programs[i]); }
        if (rows.empty() || stop()) return results;
        auto input = packEquations (batch, signals);
        std::vector<uint32_t> output (batch.size() * samples * 3);
        if (! context.evaluateGradient (input, output, static_cast<uint32_t> (rows.size()), limits.bytes, stop)) return results;
        constexpr double target = 0.12;
        for (size_t row = 0; row < rows.size() && ! stop(); ++row)
        {
            const auto fetch = [&] (size_t i, size_t offset)
            {
                return double (std::bit_cast<float> (output[(row * samples + i) * 3 + offset]));
            };
            double energy = 0, scale = 0, drive = 0;
            bool audited = true;
            for (size_t i = 0; i < samples; ++i)
            {
                const double y = fetch (i, 0), ds = fetch (i, 1), dd = fetch (i, 2);
                if (! std::isfinite (y) || ! std::isfinite (ds) || ! std::isfinite (dd)) { audited = false; break; }
                energy += y * y; scale += 2 * y * ds; drive += 2 * y * dd;
                if (i % 31 == 0)
                    for (int j = 0; j < 2; ++j)
                    {
                        discovery::Tangent feedback;
                        std::array<discovery::Tangent, discovery::Program::size> states {};
                        const auto ref = discovery::scaleSample (batch[row], signals[i], feedback,
                            states, static_cast<discovery::Continuous> (j));
                        audited &= std::abs (ref.value - y) <= 0.0005
                            && std::abs (ref.slope - (j == 0 ? ds : dd)) <= 0.002 * (1 + std::abs (ref.slope));
                    }
            }
            if (audited)
            {
                const double factor = 2 * (energy / samples - target) / samples;
                results[rows[row]] = std::array<double, 3> { factor * scale, factor * drive, 0 };
            }
        }
        return results;
    }

    std::vector<double> rankAll (std::span<const discovery::Program> programs, const research::ScoutSignals& signals,
                                 Budget limits, const std::function<bool()>& stop)
    {
        std::vector<double> result(programs.size(), std::numeric_limits<double>::quiet_NaN());
        const auto batch=std::clamp<size_t>(limits.maxBatch,1,256);
        Batch total; total.cpuCount=programs.size();
        for(size_t offset=0;offset<programs.size() && !stop();offset+=batch)
        {
            auto scores=rank(programs.subspan(offset,std::min(batch,programs.size()-offset)),signals,limits,stop);
            std::copy(scores.begin(),scores.end(),result.begin()+offset);
            total.gpuCount+=last.gpuCount; total.maxError=std::max(total.maxError,last.maxError);
            if(last.gpuMs>=0) total.gpuMs=std::max(0.0,total.gpuMs)+last.gpuMs;
            if(last.cpuMs>=0) total.cpuMs=std::max(0.0,total.cpuMs)+last.cpuMs;
            total.status=last.status;
        }
        total.cpuCount=programs.size()-std::min(programs.size(),total.gpuCount); last=total;
        return result;
    }

    // NaN delegates that candidate to the FP64 scorer.
    std::vector<double> rank (std::span<const discovery::Program> programs, const research::ScoutSignals& signals,
                              Budget limits, const std::function<bool()>& stop, bool benchmark = false)
    {
        last = {};
        last.cpuCount = programs.size();
        if (limits.backend == Backend::cpu && ! benchmark) { last.status = "CPU selected"; return {}; }
        std::vector<size_t> legal;
        const size_t maxBatch = std::clamp<size_t> (limits.maxBatch, 1, 256);
        for (size_t i = 0; i < programs.size() && legal.size() < maxBatch; ++i)
            if (compatible (programs[i]) && (benchmark || limits.backend != Backend::hybrid || i % 4 != 0))
                legal.push_back (i);
        if (legal.empty() || (limits.backend == Backend::automatic && ! benchmark && legal.size() < 8))
        {
            last.status = "CPU: no suitable batch";
            return {};
        }
        if (stop()) return {};
        const size_t n = legal.size();
        const bool similar = calibratedCount != 0 && n >= calibratedCount / 2 && n <= 2 * calibratedCount;
        if (limits.backend == Backend::automatic && ! benchmark && similar && ! preferGpu)
        {
            last.status = "CPU: faster in last calibration";
            last.cpuMs = calibrationCpu;
            last.gpuMs = calibrationGpu;
            return {};
        }
        const bool calibrate = benchmark || (limits.backend == Backend::automatic && ! similar);
        if (calibrate)
        {
            const auto start = Clock::now();
            double checksum = 0;
            for (size_t index : legal)
            {
                if (stop()) return {};
                const auto ref = evaluateCpu (programs[index], signals);
                checksum += research::scoreScout (signals, [&] (int i, double) { return ref[i]; });
            }
            if (! std::isfinite (checksum)) { last.status = "CPU reference was nonfinite"; return {}; }
            last.cpuMs = elapsed (start);
        }
        if (! context.available())
        {
            last.status = "CPU fallback: " + info().status;
            return {};
        }
        const auto gpuStart = Clock::now();
        const auto count = static_cast<uint32_t> (n);
        std::vector<discovery::Program> batch;
        batch.reserve (n);
        for (size_t index : legal)
            batch.push_back (programs[index]);
        const auto input = packEquations (batch, signals);
        std::vector<uint32_t> output (n * samples);
        std::vector<double> scores (programs.size(), std::numeric_limits<double>::quiet_NaN());
        std::function<void()> overlap;
        if (limits.backend == Backend::hybrid && ! benchmark)
            overlap = [&]
            {
                for (size_t i = 0; i < programs.size() && ! stop(); ++i)
                    if (! std::binary_search (legal.begin(), legal.end(), i))
                        scores[i] = research::scoreProgram (programs[i], signals);
            };
        if (! context.evaluate (input, output, count, limits.bytes, stop, overlap))
        {
            last.status = stop() ? "Cancelled" : "CPU fallback: " + info().status;
            return {};
        }
        last.gpuCount = n;
        for (size_t row = 0; row < n; ++row)
            scores[legal[row]] = research::scoreScout (signals, [&] (int i, double)
            {
                return std::bit_cast<float> (output[row * samples + size_t (i)]);
            });
        last.gpuMs = elapsed (gpuStart);
        // Audit all small batches and a distributed sample for larger batches.
        // The winners still go through compiled CPU DSP Bench and held-out probes.
        size_t rejected = 0;
        const auto reject = [&] (size_t row)
        {
            scores[legal[row]] = std::numeric_limits<double>::quiet_NaN();
            ++rejected;
        };
        for (size_t row = 0; row < n; ++row)
        {
            const auto first = output.begin() + row * samples;
            if (std::any_of (first, first + samples, [](uint32_t bits) { return ! std::isfinite (std::bit_cast<float> (bits)); }))
            {
                reject (row);
                continue;
            }
            if (! benchmark && n > 16 && row % 8 != 0 && row + 1 != n) continue;
            if (stop()) { last.status = "Cancelled"; return {}; }
            const auto reference = evaluateCpu (programs[legal[row]], signals);
            double toleranceRatio = 0;
            for (size_t i = 0; i < samples; ++i)
            {
                if (! std::isfinite (reference[i]))
                {
                    toleranceRatio = std::numeric_limits<double>::infinity();
                    break;
                }
                const double error = std::abs (std::bit_cast<float> (output[row * samples + i]) - reference[i]);
                last.maxError = std::max (last.maxError, error);
                toleranceRatio = std::max (toleranceRatio, error / (2e-5 + 2e-4 * std::abs (reference[i])));
            }
            const auto refScore = research::scoreScout (signals, [&] (int i, double) { return reference[i]; });
            if (! std::isfinite (toleranceRatio) || toleranceRatio > 1 || std::abs (refScore - scores[legal[row]]) > 0.002)
                reject (row);
        }
        if (calibrate)
        {
            calibratedCount = n;
            calibrationCpu = last.cpuMs;
            calibrationGpu = elapsed (gpuStart);
            preferGpu = calibrationGpu < calibrationCpu;
        }
        if (limits.backend == Backend::automatic && calibrate && ! preferGpu && ! benchmark)
        {
            last.status = "CPU: faster in calibration";
            return {};
        }
        last.cpuCount = programs.size() - n + rejected;
        last.status = rejected == 0 ? "Vulkan FP32, CPU FP64 verification"
            : "Vulkan FP32, FP64 fallback for " + std::to_string (rejected) + " rejected candidates";
        return scores;
    }

private:
    using Clock = std::chrono::steady_clock;
    static double elapsed (Clock::time_point start)
    {
        return std::chrono::duration<double, std::milli> (Clock::now() - start).count();
    }
    Context context;
    Batch last;
    size_t calibratedCount = 0;
    double calibrationCpu = -1, calibrationGpu = -1;
    bool preferGpu = false;
};
}
