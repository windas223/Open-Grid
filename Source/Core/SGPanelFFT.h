#pragma once
#include "SGVulkanCompute.h"
#include <atomic>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace sg::vulkan
{
// All dispatches, including pipeline creation and validation, run off the audio thread.
class PanelFFT
{
public:
    using Frame = std::vector<std::complex<float>>;
    Context context;
    bool transform (Frame& data, const std::function<bool()>& stop)
    {
        if (data.size() != panelBins) return false;
        for (unsigned i = 0; i < panelBins; ++i)
        {
            unsigned j = 0;
            for (unsigned b = 1; b < panelBins; b <<= 1) j = 2 * j + ((i & b) != 0);
            words[2*j] = std::bit_cast<uint32_t> (data[i].real());
            words[2*j+1] = std::bit_cast<uint32_t> (data[i].imag());
        }
        for (unsigned half = 1; half < panelBins; half *= 2)
        {
            input[0] = half;
            std::copy (words.begin(), words.end(), input.begin() + 1);
            for (unsigned j = 0; j < half; ++j)
            {
                const double angle = -3.14159265358979323846 * j / half;
                input[1+2*panelBins+2*j] = std::bit_cast<uint32_t> ((float) std::cos (angle));
                input[2+2*panelBins+2*j] = std::bit_cast<uint32_t> ((float) std::sin (angle));
            }
            if (! context.evaluateKernel (Kernel::panelFFT, std::span (input).first (1 + 2*panelBins + 2*half),
                                           words, 16ull << 20, stop)) return false;
        }
        for (unsigned i = 0; i < panelBins; ++i)
        {
            data[i] = { std::bit_cast<float> (words[2*i]), std::bit_cast<float> (words[2*i+1]) };
            if (! std::isfinite (data[i].real()) || ! std::isfinite (data[i].imag())) return false;
        }
        return true;
    }

    bool validate (const std::function<bool()>& stop)
    {
        Frame test (panelBins);
        test[1] = 1.0f;
        if (! transform (test, stop)) return false;
        for (unsigned i = 0; i < panelBins; ++i)
            if (std::abs (test[i] - std::polar (1.0f, -6.28318530718f * i / panelBins)) > 0.0001f) return false;
        return true;
    }
private:
    std::vector<uint32_t> input = std::vector<uint32_t> (1 + 3*panelBins);
    std::vector<uint32_t> words = std::vector<uint32_t> (2*panelBins);
};

class PanelWorker
{
    using Frame = PanelFFT::Frame;
    struct Job { const void* id; uint64_t key; Frame data; };
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> pending;
    std::map<const void*, Job> results;
    std::atomic<bool> stop { false }, failed { false };
    std::atomic<unsigned> generation { 0 };
    std::thread worker;
public:
    PanelWorker() : worker ([this] { run(); }) {}
    ~PanelWorker()
    {
        { std::lock_guard guard (mutex); stop = true; }
        wake.notify_one();
        worker.join();
    }
    unsigned revision() const { return generation.load(); }
    enum class Status { fallback, waiting, previous, ready };
    Status submit (const void* id, uint64_t key, Frame& data)
    {
        if (failed || data.size() != panelBins) return Status::fallback;
        std::lock_guard guard (mutex);
        const auto it = results.find (id);
        if (it != results.end() && it->second.key == key)
        {
            data = it->second.data;
            return Status::ready;
        }
        auto queued = std::find_if (pending.begin(), pending.end(), [id] (const Job& j) { return j.id == id; });
        if (queued != pending.end()) *queued = { id, key, data };
        else if (pending.size() < 32) pending.push_back ({ id, key, data });
        else return Status::fallback;
        wake.notify_one();
        // A moving parameter can change every frame. Display the last completed
        // transform while the worker computes the latest one.
        if (it != results.end()) { data = it->second.data; return id ? Status::previous : Status::ready; }
        return Status::waiting;
    }
private:
    void run()
    {
        try
        {
            PanelFFT fft;
            const auto cancelled = [this] { return stop.load(); };
            if (fft.validate (cancelled))
                while (! stop)
                {
                    std::unique_lock guard (mutex);
                    wake.wait (guard, [this] { return stop || ! pending.empty(); });
                    if (stop) return;
                    auto job = std::move (pending.front());
                    pending.pop_front();
                    guard.unlock();
                    if (! fft.transform (job.data, cancelled)) break;
                    guard.lock();
                    if (results.size() >= 64 && ! results.count (job.id)) results.erase (results.begin());
                    results[job.id] = std::move (job);
                    ++generation;
                }
        }
        catch (...) {}
        failed = true;
        ++generation;
    }
};
}
