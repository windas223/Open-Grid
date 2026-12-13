#include "SGDspDistillation.h"
#include "SGCppNode.h"
#include <filesystem>
#include <fstream>
#include <cstdio>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace
{
sg::discovery::Program fixture()
{
    using namespace sg::discovery;
    Program p {};
    p.graph[0] = { Op::sum, 0, 1 };
    p.graph[1] = { Op::leaky, 4, 2 };
    p.graph[2] = { Op::saturate, 5, 0 };
    p.graph[3] = { Op::difference, 6, 1 };
    p.output = 7; p.scale = 0.8; p.drive = 1.15; p.feedback = 0.2;
    p.exposeDrive = p.exposeFeedback = true;
    return p;
}

bool check (const sg::cpp::Abi* abi, bool instrument)
{
    if (! sg::cpp::abiOk (abi) || ! abi->create || ! abi->destroy || ! abi->process || ! abi->noteOn) return false;
    double worst = 0;
    for (double rate : { 44100.0, 96000.0 })
    {
        std::array<void*, 4> voices {};
        for (auto& voice : voices) voice = abi->create();
        bool valid = std::all_of (voices.begin(), voices.end(), [](auto voice) { return voice != nullptr; });
        for (int pass = 0; pass < 2 && valid; ++pass)
        {
            std::array<sg::discovery::State, 4> states {};
            std::array<double, 4> memory {}, phase {}, env {};
            std::array<sg::cpp::Context, 4> contexts {};
            for (int v = 0; v < 4; ++v)
            {
                auto& ctx = contexts[v];
                ctx.sampleRate = rate; ctx.voice = v / 2; ctx.channel = v % 2;
                ctx.note = v < 2 ? 69.0f : 81.0f; ctx.freq = v < 2 ? 440.0f : 880.0f;
                ctx.gate = 1; ctx.velocity = v < 2 ? 0.7f : 0.42f;
                abi->noteOn (voices[v], &ctx);
            }
            const int block = pass == 0 ? 17 : 64;
            const float parameters[] { pass == 0 ? 1.0f : 2.0f, 1.15f, 0.2f };
            for (int offset = 0; offset < 16384 && valid; offset += block)
                for (int v = 0; v < 4 && valid; ++v)
                {
                    const int count = std::min (block, 16384 - offset);
                    auto& ctx = contexts[v];
                    ctx.gate = offset < 8192 ? 1.0f : 0.0f;
                    ctx.sampleTime = offset;
                    float x[64] {}, trim[64] {}, drive[64] {}, feedback[64] {}, output[64] {};
                    for (int i = 0; i < count; ++i)
                    {
                        const double t = offset + i;
                        x[i] = float (0.82 * std::sin (0.157 * t + 0.3 * v));
                        trim[i] = float (1.2 * std::sin (0.09 * t));
                        drive[i] = float (0.65 * std::sin (0.04 * t));
                        feedback[i] = float (0.45 * std::cos (0.07 * t));
                    }
                    const float* input[] { x, trim, drive, feedback };
                    float* outputs[] { output };
                    abi->process (voices[v], &ctx, input + int (instrument), outputs, parameters, count);
                    for (int i = 0; i < count; ++i)
                    {
                        auto p = fixture();
                        p.drive = std::clamp (double (parameters[1]) + drive[i], 0.5, 1.5);
                        p.feedback = std::clamp (double (parameters[2]) + feedback[i], 0.0, 0.45);
                        phase[v] += ctx.freq / rate;
                        phase[v] -= std::floor (phase[v]);
                        env[v] += (150.0 / rate) * (ctx.gate * ctx.velocity - env[v]);
                        const double excitation = instrument ? std::sin (6.283185307179586 * phase[v]) : x[i];
                        const double y = std::clamp (p.scale * sg::discovery::sample (p, excitation, memory[v], &states[v]), -1.0, 1.0);
                        memory[v] = p.feedback * y;
                        const double expected = y * std::clamp (double (parameters[0]) + trim[i], 0.0, 2.0)
                            * (instrument ? 0.32 * env[v] : 1);
                        valid &= std::isfinite (output[i]);
                        worst = std::max (worst, std::abs (output[i] - expected));
                    }
                }
        }
        for (auto voice : voices) if (voice) abi->destroy (voice);
        if (! valid) return false;
    }
    std::printf ("Native ABI maximum sample error: %.9g\n", worst);
    return worst <= 0.0005;
}
}

int main (int argc, char** argv)
{
    const bool instrument = argc == 4 && std::string (argv[2]) == "instrument";
    if (argc != 1 && (argc != 4 || (! instrument && std::string (argv[2]) != "effect"))) return 2;
    const auto source = sg::discovery::source (fixture(), true, instrument, true);
    const auto decl = sg::cpp::parse (source);
    if (! decl.ok()) return 3;
    if (argc == 1) return sg::cpp::parse (sg::discovery::source (fixture(), true, true, true)).ok() ? 0 : 3;
    const std::string mode = argv[1];
    if (mode == "--emit")
    {
        std::ofstream out (argv[3], std::ios::binary);
        out << sg::cpp::generate (source, decl, false);
        return out ? 0 : 4;
    }
    if (mode != "--check") return 2;
    const auto path = std::filesystem::absolute (argv[3]);
    using Entry = const sg::cpp::Abi* (*)();
#if defined(_WIN32)
    const auto library = LoadLibraryExW (path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const auto entry = library ? reinterpret_cast<Entry> (GetProcAddress (library, "sg_cpp_module")) : nullptr;
#else
    const auto library = dlopen (path.c_str(), RTLD_NOW | RTLD_LOCAL);
    const auto entry = library ? reinterpret_cast<Entry> (dlsym (library, "sg_cpp_module")) : nullptr;
#endif
    const bool ok = entry && check (entry(), instrument);
#if defined(_WIN32)
    if (library) FreeLibrary (library);
#else
    if (library) dlclose (library);
#endif
    return ok ? 0 : 5;
}
