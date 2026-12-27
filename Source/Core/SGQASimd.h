#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define SG_QA_TARGET(x) __declspec(noinline)
#else
#define SG_QA_TARGET(x) __attribute__((target(x),noinline))
#endif
#endif

namespace sg::qascan {
inline size_t scalar(const float* p, size_t n) noexcept
{
    size_t bad = 0;
    for (; n; --n, ++p) {
        uint32_t bits;
        std::memcpy(&bits, p, sizeof bits);
        bad += (bits & 0x7f800000u) == 0x7f800000u;
    }
    return bad;
}
using Scan = decltype(&scalar);
#ifdef SG_QA_TARGET
inline unsigned countBits(unsigned mask) noexcept
{
    unsigned count = 0;
    while (mask) { mask &= mask - 1; ++count; }
    return count;
}
SG_QA_TARGET("avx2") inline size_t scan256(const float* p, size_t n) noexcept
{
    const auto expMask = _mm256_set1_epi32(0x7f800000);
    size_t bad = 0;
    for (; n >= 8; n -= 8, p += 8) {
        auto bits = _mm256_castps_si256(_mm256_loadu_ps(p));
        auto eq = _mm256_cmpeq_epi32(_mm256_and_si256(bits, expMask), expMask);
        bad += countBits((unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(eq)));
    }
    return bad + scalar(p,n);
}
SG_QA_TARGET("avx512f") inline size_t scan512(const float* p, size_t n) noexcept
{
    const auto expMask = _mm512_set1_epi32(0x7f800000);
    size_t bad = 0;
    for (; n >= 16; n -= 16, p += 16) {
        auto bits = _mm512_castps_si512(_mm512_loadu_ps(p));
        bad += countBits(_mm512_cmpeq_epi32_mask(_mm512_and_si512(bits, expMask), expMask));
    }
    return bad + scalar(p,n);
}
#undef SG_QA_TARGET
inline Scan detect(bool allow512 = true) noexcept
{
#ifdef _MSC_VER
    int regs[4]{};
    __cpuid(regs,0);
    if (regs[0] < 7) return scalar;
    __cpuid(regs,1);
    if ((regs[2] & 0x18000000) != 0x18000000) return scalar;
    const auto state = _xgetbv(0);
    if ((state & 6) != 6) return scalar;
    __cpuidex(regs,7,0);
    if (!(regs[1] & 32)) return scalar;
    if (allow512 && (state & 0xe6) == 0xe6 && (regs[1] & 65536)) return scan512;
    return scan256;
#else
    if (allow512 && __builtin_cpu_supports("avx512f")) return scan512;
    return __builtin_cpu_supports("avx2") ? scan256 : scalar;
#endif
}
#else
inline Scan detect(bool = true) noexcept { return scalar; }
#endif
inline size_t countNonFinite(const float* p, size_t n) noexcept
{
    static const auto scan = detect();
    return scan(p,n);
}
}
