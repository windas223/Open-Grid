#pragma once
namespace sg::mutator {
// Keep the original category IDs stable (0–3 generators, 4–13 effects).
inline constexpr int Brass=14, Acoustic=15, ArpSeq=16;
inline bool isEffectCategory(int category) noexcept { return category>=4 && category<=13; }
inline bool isNewFamily(int category) noexcept { return category>=Brass && category<=ArpSeq; }
inline const char* familyName(int category) noexcept
{ return category==Brass?"Brass":category==Acoustic?"Acoustic":category==ArpSeq?"ARP-SEQ":isEffectCategory(category)?"Effect":"Generator"; }
}
