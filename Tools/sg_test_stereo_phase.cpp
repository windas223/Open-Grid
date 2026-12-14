#include "SGModel.h"
#include "SGStereoSource.h"
#include <cstdio>

int main()
{
    int failures = 0;
    constexpr int sr = 48000;
    std::vector<float> l (sr), r (sr);
    for (double phase : { 0.0, M_PI / 2, -M_PI / 2, M_PI })
    {
        for (int i = 0; i < sr; ++i)
        {
            const double a = 2 * M_PI * 750 * i / sr;
            l[i] = (float) (0.4 * std::sin (a));
            r[i] = (float) (0.4 * std::sin (a + phase));
        }
        auto model = ogmodel::get (l.data(), r.data(), sr, sr);
        for (double speed : { 0.5, 1.0, 1.5 })
        {
            ogmodel::Player player;
            player.start (*model, 12000, 3);
            ogmodel::Settings st;
            st.transients = st.noise = 0;
            std::complex<double> a {}, b {};
            for (int i = 0; i < 8192; i += 64)
            {
                float x[64], y[64];
                player.render (*model, st, x, y, 64, speed, sr);
                if (i < 1024) continue;
                for (int j = 0; j < 64; ++j)
                {
                    const auto w = std::polar (1.0, -2 * M_PI * 750 * (i + j) / sr);
                    a += w * (double) x[j]; b += w * (double) y[j];
                }
            }
            const double err = std::arg (b * std::conj (a) * std::polar (1.0, -phase));
            std::printf ("%.1fx phase %.3f error %.6f rad\n", speed, phase, err);
            if (!(std::abs (err) < 0.01 && std::abs (a) > 500 && std::abs (b / a - std::polar (1., phase)) < 0.02)) ++failures;
        }
    }
    // Check the residual independently of sinusoidal and attack playback.
    unsigned seed = 12;
    for (int i = 0; i < sr; ++i)
    {
        seed = 1664525u * seed + 1013904223u;
        l[i] = (float) (seed >> 8) / 16777216.f - 0.5f;
        r[i] = -l[i];
    }
    {
        auto model = ogmodel::get (l.data(), r.data(), sr, sr);
        ogmodel::Player player;
        player.start (*model, 12000, 3);
        ogmodel::Settings st;
        st.transients = st.tonal = 0;
        st.noise = 1;
        double e = 0, sum = 0;
        for (int i = 0; i < 8192; i += 64)
        {
            float x[64], y[64];
            player.render (*model, st, x, y, 64, 0.75, sr);
            for (int j = 0; j < 64; ++j)
            {
                e += x[j] * x[j] + y[j] * y[j];
                sum += (x[j] + y[j]) * (x[j] + y[j]);
            }
        }
        std::printf ("noise energy %.6f summed ratio %.8f\n", e, sum / (e + 1e-20));
        if (!(e > 0.01 && sum < 0.01 * e)) ++failures;
    }
    for (int block : { 17, 32, 64 })
    {
        ogmodel::AttackReplay replay;
        std::vector<int> hits { 441 };
        std::fill (l.begin(), l.end(), 0.f);
        std::fill (r.begin(), r.end(), 0.f);
        l[441] = 1; r[441] = -1;
        float peak = 0; int index = -1;
        for (int i = 0; i < 1200; i += block)
        {
            float x[64] {}, y[64] {};
            const double step = 0.5 * 44100 / sr;
            replay.mixAttack (hits, l.data(), r.data(), sr, 44100, i * step, step, 1, sr, 1, 1, x, y, block);
            for (int j = 0; j < block; ++j)
            {
                if (x[j] != -y[j]) ++failures;
                if (x[j] > peak) { peak = x[j]; index = i + j; }
            }
        }
        if (index != 960 || peak < 0.99f) ++failures;
    }
    std::printf ("%d failures\n", failures);
    return failures != 0;
}
