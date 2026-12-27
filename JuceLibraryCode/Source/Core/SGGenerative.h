#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace sg::gen {
inline uint32_t hash(uint32_t x) { x ^= x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; return x^(x>>16); }
inline float unit(uint32_t x) { return float(hash(x)>>8)/16777216.f; }
inline bool occurs(int every,int phase,int64_t cycle) { every=std::clamp(every,1,32); return (cycle%every+every)%every==std::clamp(phase,0,every-1); }
inline float curve(float t,float mid,float end) { t=std::clamp(t,0.f,1.f); return t<.5f?2*t*mid:mid+(2*t-1)*(end-mid); }
inline bool pulse(int step,int hits,int length) { length=std::clamp(length,1,64); hits=std::clamp(hits,0,length); return ((step%length+length)%length*hits)%length<hits; }
}
