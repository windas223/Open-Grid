// =============================================================================
//  Spectra Grid - binary interface of C++ Code modules
//  Shared by the engine and by the code generated from the user's C++ (compiled
//  into a DLL at run time, or straight into an exported plugin). Keep it tiny and
//  plain: no engine headers, so the user's code never sees engine macros.
// =============================================================================
#pragma once
#include <cstdint>
#include <cstddef>
#include "SGDraw.h"

// the fields are kept in one macro so the generated code gets an identical layout
#define SG_CPP_CONTEXT_FIELDS \
    double sampleRate; double bpm; double ppq; int64_t sampleTime; \
    int channel; int voice; int playing; int stackIndex; int stackCount; \
    float note; float freq; float gate; float velocity; float pressure; float timbre; float bend; \
    float macro[16]; float ccv[128]; \
    const struct sg_cpp_host* host; \
    float cc (int n) const { return n >= 0 && n < 128 ? ccv[n] : 0.0f; }

// host services (appended to the context, older modules simply do not read it): DSP Lab native compositions run the
// registered Open Grid modules of a discovered graph through these calls
#define SG_CPP_HOST_FIELDS \
    int version; \
    void* (*graphCreate) (const char* description, double sampleRate); \
    void (*graphDestroy) (void*); \
    void (*graphNote) (void*, float pitch, float velocity, int on); \
    void (*graphSetParam) (void*, int node, int param, float value); \
    int (*graphProcess) (void*, const float* const* in, int numIn, float* const* out, int numOut, int numSamples, int channel); \
    int (*graphLatency) (void*); \
    int (*graphProcessModulated) (void*, const float* const* in, int numIn, float* const* out, int numOut, int numSamples, int channel, \
                                  const float* const* modulation, int numModulation);    /* version 2: sample-accurate control modulation */

#define SG_CPP_ABI_FIELDS \
    int version; \
    void* (*create) (); \
    void (*destroy) (void*); \
    void (*noteOn) (void*, const sg_cpp_context*); \
    void (*process) (void*, const sg_cpp_context*, const float* const*, float* const*, const float*, int); \
    void (*draw) (const void*, sg_cpp_draw*);

#define SG_CPP_STR_(...) #__VA_ARGS__
#define SG_CPP_STR(...)  SG_CPP_STR_(__VA_ARGS__)

extern "C"
{
    struct sg_cpp_host { SG_CPP_HOST_FIELDS };
    struct sg_cpp_context { SG_CPP_CONTEXT_FIELDS };
    struct sg_cpp_abi { SG_CPP_ABI_FIELDS };
}

namespace sg::cpp
{
constexpr int kAbiVersion = 2;            // 2: + draw() (v16.9); version 1 modules still load (no display)
inline bool abiOk (const sg_cpp_abi* a) { return a != nullptr && a->version >= 1 && a->version <= kAbiVersion; }
inline auto abiDraw (const sg_cpp_abi* a) { return a != nullptr && a->version >= 2 ? a->draw : nullptr; }
using Context = sg_cpp_context;
using Abi = sg_cpp_abi;

// modules compiled into an exported plugin register themselves here (by source hash)
void registerStatic (uint64_t sourceHash, const Abi* abi);
const Abi* findStatic (uint64_t sourceHash);
}
