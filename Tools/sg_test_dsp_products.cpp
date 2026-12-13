#include "SGDspProduct.h"
#include <cstdio>

int main()
{
    using namespace sg::product;
    const auto pool = sources();
    auto patch = instrument ({ "saw", {}, 12, 80 }, {}, 48000);
    if (patch.nodes.size() != 3 || patch.cables.size() != 2) return 1;
    const auto sound = render (patch, 48000, false, 3);
    if (! sound.valid) return 2;
    auto* env = &patch.nodes[1];
    env->lockedParams.push_back (0);
    std::mt19937 rng (42);
    for (int i = 0; i < 12; ++i) vary (patch, rng, i);
    if (env->node->p (0) != 12 || patch.cables.size() != 2) return 3;

    const std::string equation = "@name \"Product Fixture\"\nin audio In\nout audio Out\n@sample\nOut = tanh(In);\n";
    auto hybrid = instrument ({ "saw", {}, 12, 80 }, equation, 48000);
    if (hybrid.nodes.size() != 4 || hybrid.cables.size() != 3 || ! render (hybrid, 48000, false, 3).valid) return 4;
    if (canMeasurePreset (hybrid)) return 5;
    const auto effects = sg::lab::discover();
    const auto gain = std::find_if (effects.begin(), effects.end(), [](const auto& e) { return e.type == "gain"; });
    if (gain == effects.end()) return 7;
    auto fx = sg::lab::lower ({ *gain, *gain }, effects);
    if (fx.cables.size() != 3 || ! canMeasurePreset (fx) || ! render (fx, 48000, true, 3).valid) return 8;
    std::puts ("Two-stage FX rendered successfully with the preset-bank stimulus");
    int accepted = 0;
    generate (31, 48000, Character::warm, 12, {}, [] { return false; },
        [&] (sg::Patch result, const Sound& s, int i, double score)
        {
            if (s.valid && ! result.nodes.empty()) ++accepted;
            std::printf ("Candidate %d: %s, peak %.3f, RMS %.3f, brightness %.3f, CPU %.1f ns/frame, score %.3f\n",
                i + 1, result.nodes.front().type.c_str(), s.peak, s.rms, s.brightness, s.cpu, score);
        });
    std::printf ("%zu note-driven source types; %d saved archive improvements\n", pool.size(), accepted);
    return accepted > 0 ? 0 : 6;
}
