#pragma once
#include "../Plugin/PatchIO.h"
namespace sgui::qa
{
// Dedicated fixtures: no live patch, host device, or user preset is modified.
inline bool roundTrip()
{
    sg::Patch a, b;
    if (!sgio::addInitSynth(a)) return false;
    a.settings.voices = 16; a.settings.mpe = true;
    auto xml = sgio::patchToXml(a);
    if (!xml || !sgio::patchFromXml(*xml, b)) return false;
    auto restored = sgio::patchToXml(b);
    return restored && xml->isEquivalentTo(restored.get(), true);
}
inline bool renderGraph(sg::VoiceMode mode, bool mpe, float rate, int block, juce::String& details)
{
    sg::Patch patch;
    if (!sgio::addInitSynth(patch)) { details = "fixture creation failed"; return false; }
    patch.settings.voices = 4; patch.settings.mode = mode; patch.settings.mpe = mpe;
    patch.settings.threads = 1; patch.settings.multiThreaded = false;
    sg::Engine engine(1); engine.prepare(rate, block);
    auto compiled = engine.rebuild(patch);
    if (!compiled.ok) { details = "graph compilation failed"; return false; }
    std::vector<float> l((size_t)block), r((size_t)block);
    float* out[] = { l.data(), r.data() };
    double peak = 0; int maxVoices = 0;
    for (int i = 0; i < 128; ++i)
    {
        sg::MidiEv ev{}; int count = 0;
        if (i < 8) { ev.status = (uint8_t)(0x90 | (mpe ? i+1 : 0)); ev.d1 = (uint8_t)(60+i); ev.d2 = 100; count = 1; }
        else if (i >= 64 && i < 72) { int n = i-64; ev.status = (uint8_t)(0x80 | (mpe ? n+1 : 0)); ev.d1 = (uint8_t)(60+n); count = 1; }
        std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f);
        engine.process(out, 2, nullptr, 0, nullptr, 0, block, &ev, count);
        maxVoices = std::max(maxVoices, engine.stats.activeVoices.load());
        for (int j = 0; j < block; ++j) {
            if (!std::isfinite(l[(size_t)j]) || !std::isfinite(r[(size_t)j])) { details = "nonfinite output"; return false; }
            peak = std::max(peak, (double)std::max(std::abs(l[(size_t)j]), std::abs(r[(size_t)j])));
        }
    }
    details = "peak " + juce::String(peak, 6) + "; max active voices " + juce::String(maxVoices);
    return peak > 1e-8 && maxVoices <= 4;
}
}
