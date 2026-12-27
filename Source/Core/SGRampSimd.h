#pragma once
#include "SGParameterRamp.h"
#include "SGQASimd.h"
namespace sg::ramp {
inline void scalar(const ParameterRamp& r, float* dst, int n, double first, double stride) noexcept {
    for(int i=0;i<n;++i) dst[i]=float(r.at(first+i*stride));
}
using Fill=decltype(&scalar);
#if defined(__x86_64__) || defined(_M_X64)
#ifdef _MSC_VER
#define SG_RAMP_TARGET(x) __declspec(noinline)
#else
#define SG_RAMP_TARGET(x) __attribute__((target(x),noinline))
#endif
SG_RAMP_TARGET("avx2") inline void avx2(const ParameterRamp& r,float* d,int n,double first,double stride) noexcept {
    int i=0; const auto zero=_mm256_setzero_pd(), limit=_mm256_set1_pd(r.blockRemaining), start=_mm256_set1_pd(r.blockStart), step=_mm256_set1_pd(r.blockStep);
    for(;i+4<=n;i+=4){auto p=_mm256_setr_pd(first+i*stride,first+(i+1)*stride,first+(i+2)*stride,first+(i+3)*stride); p=_mm256_min_pd(limit,_mm256_max_pd(zero,p)); _mm_storeu_ps(d+i,_mm256_cvtpd_ps(_mm256_add_pd(start,_mm256_mul_pd(step,p))));}
    for(;i<n;++i)d[i]=float(r.at(first+i*stride));
}
SG_RAMP_TARGET("avx512f") inline void avx512(const ParameterRamp& r,float* d,int n,double first,double stride) noexcept {
    int i=0; const auto zero=_mm512_setzero_pd(), limit=_mm512_set1_pd(r.blockRemaining), start=_mm512_set1_pd(r.blockStart), step=_mm512_set1_pd(r.blockStep);
    for(;i+8<=n;i+=8){auto p=_mm512_setr_pd(first+i*stride,first+(i+1)*stride,first+(i+2)*stride,first+(i+3)*stride,first+(i+4)*stride,first+(i+5)*stride,first+(i+6)*stride,first+(i+7)*stride); p=_mm512_min_pd(limit,_mm512_max_pd(zero,p)); _mm256_storeu_ps(d+i,_mm512_cvtpd_ps(_mm512_add_pd(start,_mm512_mul_pd(step,p))));}
    for(;i<n;++i)d[i]=float(r.at(first+i*stride));
}
#undef SG_RAMP_TARGET
inline Fill detect(bool allow512=true) noexcept {auto f=qascan::detect(allow512); return f==qascan::scan512?avx512:f==qascan::scan256?avx2:scalar;}
#else
inline Fill detect(bool=true) noexcept{return scalar;}
#endif
inline void fill(const ParameterRamp& r,float* d,int n,double first=0,double stride=1) noexcept {
    if(n<=0)return; if(r.blockStep==0){std::fill_n(d,n,float(r.blockStart));return;} static const Fill fn=detect(); fn(r,d,n,first,stride);
}
}
