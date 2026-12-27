#pragma once
#include "../Core/SGSha256.h"
#include <juce_core/juce_core.h>

namespace sgio
{
inline const char* nativeReplacementForCpp (const juce::String& source)
{
    // Only migrate the two known implementations. Identically named user
    // modules with different code retain their original behaviour.
    const auto text = source.replace ("\r\n", "\n").replaceCharacter ('\r', '\n').trim().toStdString();
    sg::Sha256 hash;
    hash.update (text.data(), text.size());
    const auto digest = hash.hex();
    if (digest == "aa0c2e4d67f18e58d3436473018de2e6ddf1a453b608c530a0a2265ad89dd5b1") return "audio_gate";
    if (digest == "058337ce4f49c6a6d455f57a3d4843a92737f6c556a2a8fd3f832d5f371139e6") return "modular_crossfade";
    return nullptr;
}
} // namespace sgio
