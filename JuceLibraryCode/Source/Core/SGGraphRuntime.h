#pragma once
// =============================================================================
//  Open Grid - graph runtime for DSP Lab discoveries and generated native modules
//  * Oversampler      : cascaded windowed-sinc half-band stages, 1x..32x, with exact latency figures
//  * GraphVoice       : a complete Grid patch played as one voice by a private Engine, optionally oversampled as a
//                       whole (time constants, modulators, Feedback timing and smoothing keep their real-time meaning)
//  * hybrid::Spectra  : spectral analysis with adaptive CPU / Vulkan scheduling (existing verified FFT kernel), CPU
//                       reference always available, honest counters for reports
// =============================================================================
#include "SGEngine.h"
#include "SGVulkanNeural.h"
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <memory>
#include <numbers>
#include <vector>

namespace sg::graphruntime
{
//------------------------------------------------------------------------------ band-limited 2x stages
class HalfBand
{
public:
    static constexpr int taps = 47;                                   // odd; (taps - 1) / 2 samples of delay at its own rate
    HalfBand()
    {
        const int c = taps / 2;
        const auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 32; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        const double beta = 8.0, norm = i0 (beta);
        double sum = 0;
        for (int k = 0; k < taps; ++k)
        {
            const int m = k - c;
            const double sinc = m == 0 ? 0.5 : std::sin (std::numbers::pi * 0.5 * m) / (std::numbers::pi * m);   // cutoff = quarter of the high rate
            const double r = double (m) / c;
            h[(size_t) k] = sinc * i0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / norm;
            sum += h[(size_t) k];
        }
        for (auto& v : h) v /= sum;                                     // unity DC gain
    }
    void reset() { hist.fill (0.0); pos = 0; }
    // upsampling: one input -> two outputs (zero stuffing, gain 2)
    void up (float x, float& a, float& b) { a = (float) (2.0 * push (x)); b = (float) (2.0 * push (0.0)); }
    // downsampling: two inputs -> one output
    float down (float a, float b) { push (a); return (float) push (b); }
private:
    double push (double x)
    {
        hist[(size_t) pos] = x;
        double y = 0;
        int j = pos;
        for (int k = 0; k < taps; ++k) { y += h[(size_t) k] * hist[(size_t) j]; j = j == 0 ? taps - 1 : j - 1; }
        pos = pos + 1 == taps ? 0 : pos + 1;
        return y;
    }
    std::array<double, taps> h {}, hist {};
    int pos = 0;
};

class Oversampler
{
public:
    void prepare (int factor, int maxBlock)
    {
        stagesCount = 0;
        for (int f = std::clamp (factor, 1, 32); f > 1; f >>= 1) ++stagesCount;
        upStages.assign ((size_t) stagesCount, {}); downStages.assign ((size_t) stagesCount, {});
        a.assign ((size_t) (maxBlock << stagesCount) + 8, 0.0f); b = a;
    }
    int factor() const noexcept { return 1 << stagesCount; }
    // delay of one up + down pair, in samples of the base rate
    double latency() const noexcept { return (HalfBand::taps - 1) * (1.0 - std::ldexp (1.0, -stagesCount)); }
    // n base samples -> n * factor samples (returned pointer valid until the next call)
    const float* up (const float* x, int n)
    {
        std::copy (x, x + n, a.begin());
        int len = n;
        for (int s = 0; s < stagesCount; ++s)
        {
            for (int i = 0; i < len; ++i) upStages[(size_t) s].up (a[(size_t) i], b[(size_t) (2 * i)], b[(size_t) (2 * i + 1)]);
            len *= 2; std::swap (a, b);
        }
        return a.data();
    }
    // n * factor samples -> n base samples
    void down (const float* x, float* y, int n)
    {
        int len = n << stagesCount;
        std::copy (x, x + len, a.begin());
        for (int s = stagesCount - 1; s >= 0; --s)
        {
            len /= 2;
            for (int i = 0; i < len; ++i) b[(size_t) i] = downStages[(size_t) s].down (a[(size_t) (2 * i)], a[(size_t) (2 * i + 1)]);
            std::swap (a, b);
        }
        std::copy (a.begin(), a.begin() + n, y);
    }
private:
    int stagesCount = 0;
    std::vector<HalfBand> upStages, downStages;
    std::vector<float> a, b;
};
inline int factorIndex (int f) { int k = 0; while ((1 << k) < f && k < 5) ++k; return k; }       // 1,2,4,8,16,32 -> 0..5

//------------------------------------------------------------------------------ a patch played as one voice
class GraphVoice final : public Node
{
public:
    explicit GraphVoice (Patch p, int oversample = 1) : Node (description), patch (std::move (p)), factor (std::clamp (oversample, 1, 32))
    {
        baseBlock = std::max (1, patch.settings.blockSize);
    }
    void prepare (float rate) override
    {
        Node::prepare (rate);
        patch.settings.voices = 1; patch.settings.multiThreaded = false;
        // Feedback modules delay by one internal block: scaling the block keeps their time constant at any factor
        patch.settings.blockSize = baseBlock * factor;
        patch.refreshAllGroups();
        engine.prepare (rate * (float) factor, kChunk * factor);
        valid = engine.rebuild (patch).warnings.empty();
        for (int ch = 0; ch < 2; ++ch) { inOs[ch].prepare (factor, kChunk); outOs[ch].prepare (factor, kChunk); }
        hiIn[0].assign ((size_t) (kChunk * factor), 0.0f); hiIn[1] = hiIn[0]; hiOut[0] = hiIn[0]; hiOut[1] = hiIn[0];
        zeros.assign ((size_t) (kChunk * factor), 0.0f);                   // everything the audio thread touches is allocated here
        pendingNote = -1; releasePending = held >= 0;
    }
    // real-time safe re-activation of a prepared instance: the held note is released at the next block, module
    // state follows each module's own note behavior (as when the engine reuses a voice)
    void reset() noexcept { pendingNote = -1; releasePending = held >= 0; }
    bool compiled() const noexcept { return valid; }
    int oversampling() const noexcept { return factor; }
    float latencySamples() const override { return factor > 1 ? (float) inOs[0].latency() : 0.0f; }
    Patch& graph() noexcept { return patch; }
    // live parameter change of a module of the graph (the engine runs the patch's own nodes)
    bool setNodeParam (int nodeId, int param, float value)
    {
        auto* pn = patch.find (nodeId);
        if (pn == nullptr || param < 0 || param >= pn->node->numParams()) return false;
        pn->node->setParam (param, value);
        return true;
    }
    void noteOn (int, const VoiceInfo& vi) override { pendingNote = std::clamp ((int) std::lround (vi.pitchEnd), 0, 127); pendingVel = std::clamp (vi.velocity, 0.01f, 1.0f); }
    void noteOff() { releasePending = true; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int start = 0; start < c.n; start += kChunk)
        {
            const int n = std::min (kChunk, c.n - start);
            MidiEv ev[2]; int m = 0;
            const bool gateOff = (c.vi != nullptr && ! c.vi->gate) || releasePending;
            if (held >= 0 && (gateOff || pendingNote >= 0)) { ev[m++] = { 0, 0x80, (uint8_t) held, 0 }; held = -1; }
            releasePending = false;
            if (pendingNote >= 0) { ev[m++] = { 0, 0x90, (uint8_t) pendingNote, (uint8_t) std::max (1, (int) (pendingVel * 127)) }; held = pendingNote; pendingNote = -1; }
            float* o[2] { out[0] + start, out[1] + start };
            if (! valid) { for (int ch = 0; ch < 2; ++ch) std::fill_n (o[ch], n, 0.0f); continue; }
            const float* side[2] { zero, zero };
            if (factor == 1)
            {
                const float* i[2] { in[0] + start, in[1] + start };
                engine.process (o, 2, i, 2, side, 2, n, m ? ev : nullptr, m);
                continue;
            }
            const float* i[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto* u = inOs[ch].up (in[ch] + start, n);
                std::copy (u, u + n * factor, hiIn[ch].begin());
                i[ch] = hiIn[ch].data();
            }
            float* ho[2] { hiOut[0].data(), hiOut[1].data() };
            const float* hs[2] { zeroHi(), zeroHi() };
            engine.process (ho, 2, i, 2, hs, 2, n * factor, m ? ev : nullptr, m);
            for (int ch = 0; ch < 2; ++ch) outOs[ch].down (ho[ch], o[ch], n);
            (void) side;
        }
    }
    static NodeSpec describe()
    {
        NodeSpec s; s.id = "lab_oscillator_voice"; s.name = "DSP Lab graph voice";
        s.ins = { pin ("FM", SigType::Audio) };
        s.outs = { pout ("Out", SigType::Audio) };
        s.forceGlobal = true;
        return s;
    }
private:
    static constexpr int kChunk = 64;
    const float* zeroHi() const noexcept { return zeros.data(); }
    inline static const NodeSpec description = describe();
    Patch patch;
    Engine engine { 1 };
    int factor = 1, baseBlock = 32;
    Oversampler inOs[2], outOs[2];
    std::vector<float> hiIn[2], hiOut[2], zeros;
    float zero[kChunk] {};
    int pendingNote = -1, held = -1;
    float pendingVel = 0.8f;
    bool valid = false, releasePending = false;
};
} // namespace sg::graphruntime

namespace sg::hybrid
{
//------------------------------------------------------------------------------ spectral analysis: CPU reference + adaptive Vulkan scheduling
// Frames of 256 samples (Hann). The Vulkan path uses the existing FFT kernel (each transform self-checks against
// direct DFT bins); the first GPU transform is additionally compared with the CPU reference on every bin. Afterwards
// the cheaper backend (exponentially averaged wall time per transform) is used and the slower one is re-measured
// every 64 transforms. CPU-only and GPU-only selections are respected; nothing is counted as GPU unless it ran there.
class Spectra
{
public:
    static constexpr int frame = 256;
    Spectra (vulkan::Context* context = nullptr, vulkan::Budget budget = {}, std::function<bool()> stop = [] { return false; })
        : stopped (std::move (stop)), mode (budget.backend)
    {
        if (context != nullptr && budget.backend != vulkan::Backend::cpu) gpu = std::make_unique<vulkan::NeuralCompute> (*context, budget, stopped);
        for (int i = 0; i < frame; ++i) window[(size_t) i] = 0.5 - 0.5 * std::cos (2 * std::numbers::pi * i / frame);
    }
    // averaged power (bins 0..frame/2) of all complete frames of x
    std::vector<double> power (const float* x, int n)
    {
        std::vector<double> acc (frame / 2 + 1, 0.0);
        std::vector<double> buf ((size_t) frame);
        std::vector<std::complex<double>> bins ((size_t) frame);
        int frames = 0;
        for (int s = 0; s + frame <= n && ! stopped(); s += frame)
        {
            for (int i = 0; i < frame; ++i) buf[(size_t) i] = x[s + i] * window[(size_t) i];
            transform (buf, bins);
            for (int k = 0; k <= frame / 2; ++k) acc[(size_t) k] += std::norm (bins[(size_t) k]);
            ++frames;
        }
        if (frames) for (auto& v : acc) v /= frames;
        return acc;
    }
    size_t gpuTransforms = 0, cpuTransforms = 0;
    double gpuMs = 0, cpuMs = 0;
    bool gpuDisabled = false;
    std::string report() const
    {
        std::string s = std::to_string (gpuTransforms) + " spectral transforms on Vulkan, " + std::to_string (cpuTransforms) + " on CPU";
        if (gpuDisabled) s += " (Vulkan path disabled after a failed check or unavailable)";
        return s;
    }
    static void cpuFft (std::span<const double> x, std::span<std::complex<double>> y)
    {
        const size_t n = x.size();
        for (size_t i = 0; i < n; ++i)
        {
            size_t r = 0; for (size_t bit = 1; bit < n; bit <<= 1) r = (r << 1) | ((i & bit) != 0);
            y[r] = x[i];
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const auto w = std::polar (1.0, -2 * std::numbers::pi / (double) len);
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> wk = 1;
                for (size_t j = 0; j < len / 2; ++j) { const auto u = y[i + j], v = y[i + j + len / 2] * wk; y[i + j] = u + v; y[i + j + len / 2] = u - v; wk *= w; }
            }
        }
    }
private:
    using Clock = std::chrono::steady_clock;
    void transform (const std::vector<double>& x, std::vector<std::complex<double>>& y)
    {
        const bool wantGpu = gpu && ! gpuDisabled && (mode == vulkan::Backend::vulkan || gpuTransforms < 4 || gpuAvg <= cpuAvg || (gpuTransforms + cpuTransforms) % 64 == 0);
        if (wantGpu)
        {
            const auto t0 = Clock::now();
            if (gpu->fft (x, y))
            {
                const double ms = std::chrono::duration<double, std::milli> (Clock::now() - t0).count();
                if (gpuTransforms == 0)
                {
                    std::vector<std::complex<double>> ref (y.size());
                    const auto c0 = Clock::now();
                    cpuFft (x, ref);
                    cpuAvg = std::chrono::duration<double, std::milli> (Clock::now() - c0).count();
                    for (size_t k = 0; k < ref.size(); ++k)
                        if (std::abs (ref[k] - y[k]) > 0.0005 * (1 + std::abs (ref[k]))) { gpuDisabled = true; y = ref; ++cpuTransforms; cpuMs += cpuAvg; return; }
                }
                gpuAvg = gpuTransforms == 0 ? ms : 0.9 * gpuAvg + 0.1 * ms;
                gpuMs += ms; ++gpuTransforms;
                return;
            }
            gpuDisabled = true;
        }
        const auto t0 = Clock::now();
        cpuFft (x, y);
        const double ms = std::chrono::duration<double, std::milli> (Clock::now() - t0).count();
        cpuAvg = cpuTransforms == 0 && cpuAvg == 0 ? ms : 0.9 * cpuAvg + 0.1 * ms;
        cpuMs += ms; ++cpuTransforms;
    }
    std::function<bool()> stopped;
    vulkan::Backend mode;
    std::unique_ptr<vulkan::NeuralCompute> gpu;
    std::array<double, frame> window {};
    double gpuAvg = 0, cpuAvg = 0;
};
} // namespace sg::hybrid
