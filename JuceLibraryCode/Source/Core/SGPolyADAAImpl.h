// Gabrielli and Squartini, DAFx-26, sections 3.2-3.4.
// https://dafx.de/paper-archive/2026/papers/DAFx26_paper_47.pdf
SG_POLYADAA_CODE(
namespace sg::polyadaa
{
enum class Mode { softClip, saturation, fold, polynomial };
enum class Quality { quadratic, cubic, cubicTriangle };
inline constexpr int latency = 2;
inline constexpr int nodes = 20;

inline double bounded (double x, double lo, double hi) noexcept
{
    return std::isfinite (x) ? std::clamp (x, lo, hi) : 0.0;
}

inline double transfer (double x, double shape, Mode mode) noexcept
{
    switch (mode)
    {
        case Mode::softClip:
        {
            const double z = std::clamp (x * (1.0 + shape), -1.0, 1.0);
            return z * (1.5 - 0.5 * z * z);
        }
        case Mode::saturation:
        {
            const double z = x * (1.0 + 3.0 * shape);
            return z / std::sqrt (1.0 + z * z);
        }
        case Mode::fold:
        {
            const double z = x * (1.0 + 7.0 * shape) + 1.0;
            const double phase = z - 4.0 * std::floor (z * 0.25);
            return 1.0 - std::abs (phase - 2.0);
        }
        case Mode::polynomial:
        {
            const double z = std::clamp (x, -1.0, 1.0);
            const double z2 = z * z;
            return z + shape * z * (4.0 * z2 - 4.0);
        }
    }
    return x;
}

struct Weights
{
    std::array<double, nodes> tau {};
    std::array<double, nodes> weight {};
};

// Fuse the inverse Chebyshev projection and integral moments into one dot product.
// Rectangular moment J_k = integral_0^1 T_k(2t-1) dt.
// Multiplication by u=2t-1 uses u*T_k=(T_{k-1}+T_{k+1})/2.
inline double moment (int k) noexcept
{
    return k % 2 != 0 ? 0.0 : 1.0 / (1.0 - double (k) * double (k));
}

inline Weights makeWeights (double lo, double hi, double taper) noexcept
{
    Weights table;
    for (int j = 0; j < nodes; ++j)
    {
        const double theta = std::numbers::pi * (double (j) + 0.5) / nodes;
        table.tau[j] = lo + (hi - lo) * (1.0 + std::cos (theta)) * 0.5;
        double w = taper == 0.0 ? 1.0 : 0.5;
        for (int k = 1; k < nodes; ++k)
        {
            const double mk = taper == 0.0 ? moment (k)
                : 0.5 * moment (k) + 0.25 * taper * (moment (k - 1) + moment (k + 1));
            w += 2.0 * mk * std::cos (k * theta);
        }
        table.weight[j] = w * (hi - lo) / nodes;
    }
    return table;
}

struct Kernel
{
    Weights boxLeft = makeWeights (0.5, 1.0, 0.0);
    Weights boxRight = makeWeights (0.0, 0.5, 0.0);
    Weights triangleLeft = makeWeights (0.0, 1.0, 1.0);
    Weights triangleRight = makeWeights (0.0, 1.0, -1.0);
};

struct Polynomial
{
    double a, b, c, d;
    double at (double t) const noexcept { return a + t * (b + t * (c + t * d)); }
};

inline Polynomial interpolate (const double* x, bool cubic, bool right) noexcept
{
    const double delta = x[2] - x[1];
    if (! cubic)
    {
        const double curvature = right ? x[3] - x[2] - delta : delta - (x[1] - x[0]);
        return { x[1], delta - curvature * 0.5, curvature * 0.5, 0.0 };
    }
    const double prev = x[1] - x[0], next = x[3] - x[2];
    const double d = (next - 2.0 * delta + prev) / 6.0;
    const double c = (delta - prev) * 0.5;
    return { x[1], delta - c - d, c, d };
}

}
)

SG_POLYADAA_SIMD(
namespace sg::polyadaa
{
template <Mode mode>
inline double integrateSimd (const Weights& table, Polynomial x, double shape, double delta) noexcept
{
    const auto a = _mm_set1_pd (x.a), b = _mm_set1_pd (x.b);
    const auto c = _mm_set1_pd (x.c), d = _mm_set1_pd (x.d);
    const auto sh = _mm_set1_pd (shape), ds = _mm_set1_pd (delta);
    const auto one = _mm_set1_pd (1), minusOne = _mm_set1_pd (-1);
    auto sum = _mm_setzero_pd();
    for (int j = 0; j < nodes; j += 2)
    {
        const auto t = _mm_loadu_pd (&table.tau[j]);
        const auto v = _mm_add_pd (a, _mm_mul_pd (t, _mm_add_pd (b, _mm_mul_pd (t, _mm_add_pd (c, _mm_mul_pd (t, d))))));
        const auto s = _mm_add_pd (sh, _mm_mul_pd (t, ds));
        __m128d y;
        if constexpr (mode == Mode::softClip)
        {
            const auto z = _mm_min_pd (one, _mm_max_pd (minusOne, _mm_mul_pd (v, _mm_add_pd (one, s))));
            y = _mm_mul_pd (z, _mm_sub_pd (_mm_set1_pd (1.5), _mm_mul_pd (_mm_set1_pd (0.5), _mm_mul_pd (z, z))));
        }
        else if constexpr (mode == Mode::saturation)
        {
            const auto z = _mm_mul_pd (v, _mm_add_pd (one, _mm_mul_pd (_mm_set1_pd (3), s)));
            y = _mm_div_pd (z, _mm_sqrt_pd (_mm_add_pd (one, _mm_mul_pd (z, z))));
        }
        else
        {
            const auto z = _mm_min_pd (one, _mm_max_pd (minusOne, v));
            const auto four = _mm_set1_pd (4);
            y = _mm_add_pd (z, _mm_mul_pd (_mm_mul_pd (s, z), _mm_sub_pd (_mm_mul_pd (four, _mm_mul_pd (z, z)), four)));
        }
        sum = _mm_add_pd (sum, _mm_mul_pd (y, _mm_loadu_pd (&table.weight[j])));
    }
    return _mm_cvtsd_f64 (_mm_add_sd (sum, _mm_unpackhi_pd (sum, sum)));
}
}
)

SG_POLYADAA_CODE(
namespace sg::polyadaa
{
template <Mode mode>
inline double integrate (const Weights& table, Polynomial x, double shape, double delta) noexcept
{
    SG_POLYADAA_SIMD (if constexpr (mode != Mode::fold) return integrateSimd<mode> (table, x, shape, delta);)
    double result = 0.0;
    for (int j = 0; j < nodes; ++j)
    {
        const double t = table.tau[j];
        result += transfer (x.at (t), shape + t * delta, mode) * table.weight[j];
    }
    return result;
}

struct State
{
    struct Sample { double dry = 0, driven = 0, shape = 0, mix = 0; };
    std::array<Sample, 5> history {};

    double process (const Kernel& kernel, double input, double gain, double shape, double mix,
                    Mode mode, Quality quality) noexcept
    {
        input = bounded (input, -64.0, 64.0);
        for (std::size_t i = 0; i + 1 < history.size(); ++i)
            history[i] = history[i + 1];
        history.back() = { input, input * bounded (gain, 0.0, 64.0),
                           bounded (shape, 0.0, 1.0), bounded (mix, 0.0, 1.0) };
        const auto& centre = history[2];
        if (centre.mix == 0.0)
            return centre.dry;

        const double x[] { history[0].driven, history[1].driven, centre.driven,
                           history[3].driven, history[4].driven };
        const bool cubic = quality != Quality::quadratic;
        const bool triangle = quality == Quality::cubicTriangle;
        const auto left = interpolate (x, cubic, false);
        const auto right = interpolate (x + 1, cubic, true);
        const auto wet = [&]<Mode transferMode>()
        {
            return integrate<transferMode> (triangle ? kernel.triangleLeft : kernel.boxLeft, left,
                       history[1].shape, centre.shape - history[1].shape)
                 + integrate<transferMode> (triangle ? kernel.triangleRight : kernel.boxRight, right,
                       centre.shape, history[3].shape - centre.shape);
        };
        double value = 0.0;
        switch (mode)
        {
            case Mode::softClip: value = wet.template operator()<Mode::softClip>(); break;
            case Mode::saturation: value = wet.template operator()<Mode::saturation>(); break;
            case Mode::fold: value = wet.template operator()<Mode::fold>(); break;
            case Mode::polynomial: value = wet.template operator()<Mode::polynomial>(); break;
        }
        return centre.dry + centre.mix * (value - centre.dry);
    }
};
}
)
