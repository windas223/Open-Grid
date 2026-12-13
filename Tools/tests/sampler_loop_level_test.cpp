// v53 regression: loop knobs moved while a stretched, gated sound loops must never raise the level.
// Before v53 the residual-band splice gain compounded on every loop jump (peaks 4x the source).
//   g++ -std=c++20 -O2 -I Source/Core Tools/tests/sampler_loop_level_test.cpp Source/Core/SGStretch.cpp -o loop_test && ./loop_test
#include "SGStretch.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace sg::stretch;
int main()
{
    const float sr = 44100.0f; const int len = (int) (sr * 6);
    std::vector<float> L ((size_t) len), R ((size_t) len);
    const double step = 60.0 / 155.0 / 4.0;
    for (int i = 0; i < len; ++i)
    {
        const double t = i / sr, pos = std::fmod (t, step) / step;
        const double gate = pos < 0.7 ? std::min (1.0, pos * step / 0.003) : 0.0;
        double y = 0; for (int h = 1; h < 30; ++h) y += std::sin (2 * M_PI * 233.08 * h * t) / h;
        L[(size_t) i] = R[(size_t) i] = (float) (0.35 * gate * y);
    }
    float srcPeak = 0; for (float v : L) srcPeak = std::max (srcPeak, std::abs (v));
    auto A = Analysis::analyze (L.data(), R.data(), len, sr);
    Player p; Player::Settings st;
    st.speed = 0.7 * sr / 48000.0; st.unitySpeed = st.unityPitch = sr / 48000.0; st.pitch = st.unityPitch; st.outRate = 48000;
    st.startS = 0; st.endS = len - 1; st.loopMode = 1; st.loopS = 0; st.loopE = len - 1;
    p.reset (*A, st, 0, 1);
    float tl[64], tr[64], peak = 0;
    for (int blk = 0; blk < 48000 * 20 / 64; ++blk)
    {
        const double c = len * 0.3 + len * 0.2 * std::sin (blk * 0.01), w = 3000 + 2500 * std::sin (blk * 0.023);
        st.loopS = c; st.loopE = c + w; st.xfade = 0.3 * w;
        p.render (*A, st, tl, tr, 64, L.data(), R.data(), len);
        for (int i = 0; i < 64; ++i) peak = std::max (peak, std::abs (tl[i]));
    }
    const bool ok = peak < srcPeak * 1.6f;
    std::printf ("source peak %.2f  looped peak %.2f  %s\n", srcPeak, peak, ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}
