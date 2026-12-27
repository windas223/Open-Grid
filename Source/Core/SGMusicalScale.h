#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace sg::musicalscale
{
// Bit zero is the tonic. Keep the DSP and piano roll on one definition.
// Order matches the existing saved choice indices.
inline constexpr std::array<uint16_t,10> masks{
    0xfff, // chromatic
    0xab5, // major: 0 2 4 5 7 9 11
    0x5ad, // natural minor: 0 2 3 5 7 8 10
    0x295, // major pentatonic
    0x4a9, // minor pentatonic
    0x6ad, // Dorian
    0x6b5, // Mixolydian: 0 2 4 5 7 9 10
    0x9ad, // harmonic minor
    0xad5, // Lydian: 0 2 4 6 7 9 11
    0x555  // whole tone
};
inline constexpr bool contains(int pitch,uint16_t mask,int root) noexcept
{
    return (mask >> (((pitch-root)%12+12)%12)) & 1;
}
inline constexpr int nearest(int pitch,uint16_t mask,int root,int lo,int hi,bool preferHigher=false) noexcept
{
    pitch=std::clamp(pitch,lo,hi);
    for(int d=0;d<12;++d) {
        const int a=pitch+(preferHigher?d:-d),b=pitch+(preferHigher?-d:d);
        if(a>=lo&&a<=hi&&contains(a,mask,root)) return a;
        if(b>=lo&&b<=hi&&contains(b,mask,root)) return b;
    }
    return pitch;
}
inline constexpr int quantizeMidi(int pitch,int scale,int root) noexcept
{
    return nearest(pitch,masks[(std::size_t)std::clamp(scale,0,9)],root,0,127);
}
}
