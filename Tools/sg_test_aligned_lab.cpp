#include "SGDspInverse.h"
#include <cstdio>
#include <random>

int main()
{
    using namespace sg::inverse;
    constexpr int n = 16384;
    std::vector<float> dry (n), wet (n + 123);
    std::mt19937 rng (904);
    for (auto& x : dry) x = float (int (rng() % 4001) - 2000) / 4000;
    for (int i = 61; i < n + 61; ++i) wet[i] = dry[i - 61] * -0.75f;
    const auto integer = align (dry, wet, 48000, 48000, [] { return false; });
    std::printf ("Integer inverted reference: valid %d, offset %.5f, correlation %.5f\n",
                 integer.valid, integer.offset, integer.correlation);
    if (! integer.valid || std::abs (integer.offset - 61) > 0.01 || integer.correlation < 0.99) return 1;
    const auto model = fit (integer.dry, integer.wet, [] { return false; });
    if (! model.valid || model.validationDb > -110) return 2;

    constexpr double sourceRate = 44100, targetRate = 48000, delay = 37.375;
    const auto tone = [](double x)
    {
        double y = 0;
        for (int k = 1; k <= 24; ++k)
            y += std::sin ((0.37 + k * k * 0.00121) * x + k * k) / 32;
        return float (y);
    };
    for (int i = 0; i < n; ++i) dry[i] = tone (i);
    for (int i = 0; i < int (wet.size()); ++i) wet[i] = tone (i * sourceRate / targetRate - delay) * 0.72f;
    const auto fractional = align (dry, wet, sourceRate, targetRate, [] { return false; });
    std::printf ("Mixed-rate reference: valid %d, offset %.5f (expected %.3f), correlation %.6f\n",
                 fractional.valid, fractional.offset, delay, fractional.correlation);
    if (! fractional.valid || std::abs (fractional.offset - delay) > 0.1 || fractional.correlation < 0.99) return 3;
    const auto resampled = fit (fractional.dry, fractional.wet, [] { return false; });
    std::printf ("Aligned mixed-rate held-out fit %.2f dBr\n", resampled.validationDb);
    if (! resampled.valid || resampled.validationDb > -54) return 4;

    std::fill (wet.begin(), wet.end(), 0.0f);
    if (align (dry, wet, sourceRate, targetRate, [] { return false; }).valid) return 5;
    if (align (dry, dry, sourceRate, sourceRate, [] { return true; }).valid) return 6;
    for (int i = 0; i < n; ++i) dry[i] = float (std::sin (sg::kTwoPi * double (i % 64) / 64.0));
    if (align (dry, dry, sourceRate, sourceRate, [] { return false; }).valid) return 7;

    auto matrix = sg::Registry::get().create ("morph_matrix_4d");
    if (matrix == nullptr || matrix->spec.ins.size() != 20 || matrix->spec.params.size() != 4) return 8;
    float buffers[40][17] {}, out[2][17] {};
    const float* inputs[40];
    float* outputs[] { out[0], out[1] };
    for (int i = 0; i < 40; ++i) inputs[i] = buffers[i];
    for (int i = 0; i < 17; ++i)
    {
        for (int v = 0; v < 16; ++v)
        {
            buffers[v * 2][i] = float (v);
            buffers[v * 2 + 1][i] = float (-v);
        }
        for (int bit = 0; bit < 4; ++bit)
            for (int channel = 0; channel < 2; ++channel)
                buffers[32 + bit * 2 + channel][i] = i == 16 ? 0.5f : float ((i >> bit) & 1);
    }
    sg::Ctx ctx;
    ctx.n = 17;
    matrix->process (ctx, inputs, outputs);
    for (int i = 0; i < 17; ++i)
    {
        const float expected = i == 16 ? 7.5f : float (i);
        if (out[0][i] != expected || out[1][i] != -expected) return 9;
    }
    std::printf ("4D Morph Matrix: exact stereo vertex selection and centre interpolation\n");
}
