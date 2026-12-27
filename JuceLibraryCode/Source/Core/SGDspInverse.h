#pragma once

#include "SGDspDiscovery.h"
#include <span>
#include <numeric>
#include <utility>

namespace sg::inverse
{
struct Alignment
{
    std::vector<float> dry, wet;
    double offset = 0, correlation = 0;
    bool valid = false;
};

// Offline Lanczos interpolation. Reduce the passband when sampling a
// higher-rate recording on the dry recording's sample grid.
inline double interpolate (std::span<const float> audio, double position, double bandwidth = 1)
{
    constexpr int half = 16;
    const int centre = static_cast<int> (std::floor (position));
    const auto sinc = [](double t) { return std::abs (t) < 1e-12 ? 1.0 : std::sin (kPiD * t) / (kPiD * t); };
    double sum = 0, weight = 0;
    for (int i = centre - half + 1; i <= centre + half; ++i)
    {
        if (i < 0 || i >= int (audio.size())) continue;
        const double d = position - i;
        const double w = bandwidth * sinc (bandwidth * d) * sinc (d / half);
        sum += w * audio[i];
        weight += w;
    }
    return weight != 0 ? sum / weight : 0;
}

template <class Stop>
Alignment align (std::span<const float> dry, std::span<const float> wet, double dryRate, double wetRate, Stop stop)
{
    if (dry.size() < 1024 || wet.size() < 1024 || ! std::isfinite (dryRate) || ! std::isfinite (wetRate)
        || dryRate < 8000 || wetRate < 8000 || dryRate > 192000 || wetRate > 192000 || stop()) return {};
    const auto invalid = [](float x) { return ! std::isfinite (x) || std::abs (x) > 64; };
    if (std::any_of (dry.begin(), dry.end(), invalid) || std::any_of (wet.begin(), wet.end(), invalid)) return {};
    const double ratio = wetRate / dryRate;
    const int n = std::min (int (dry.size()), int (wet.size() / ratio));
    if (n < 1024) return {};
    const int lag = std::min (int (dryRate * 0.25), n / 4);
    const int len = std::min (16384, n - 2 * lag);
    const int start = (n - len) / 2;
    const int extended = len + 2 * lag;
    std::vector<float> wetWindow (extended);
    const double band = std::min (1.0, 1.0 / ratio);
    for (int i = 0; i < extended; ++i)
    {
        if ((i & 255) == 0 && stop()) return {};
        const int index = start - lag + i;
        wetWindow[i] = ratio == 1 ? wet[index] : float (interpolate (wet, index * ratio, band));
    }

    // Normalized cross-correlation using the existing zero-padded FFT.
    // Prefix sums provide per-lag mean removal and energy normalization.
    int fftSize = 1;
    while (fftSize < len + extended) fftSize <<= 1;
    FFT fft (fftSize);
    std::vector<std::complex<float>> a (fftSize), b (fftSize);
    std::vector<double> prefix (extended + 1), energy (extended + 1);
    const double mean = std::accumulate (dry.begin() + start, dry.begin() + start + len, 0.0) / len;
    double dryEnergy = 0;
    for (int i = 0; i < len; ++i)
    {
        const double x = dry[start + i] - mean;
        a[i] = float (x);
        dryEnergy += x * x;
    }
    if (dryEnergy < 1e-8) return {};
    for (int i = 0; i < extended; ++i)
    {
        b[i] = wetWindow[i];
        prefix[i + 1] = prefix[i] + wetWindow[i];
        energy[i + 1] = energy[i] + double (wetWindow[i]) * wetWindow[i];
    }
    fft.perform (a.data(), false);
    fft.perform (b.data(), false);
    for (int i = 0; i < fftSize; ++i) b[i] *= std::conj (a[i]);
    fft.perform (b.data(), true);
    std::vector<double> score (2 * lag + 1);
    int best = 0;
    for (int k = 0; k <= 2 * lag; ++k)
    {
        const double sum = prefix[k + len] - prefix[k];
        const double power = energy[k + len] - energy[k] - sum * sum / len;
        score[k] = power > 1e-8 ? std::abs (double (b[k].real())) / (fftSize * std::sqrt (dryEnergy * power)) : 0;
        if (score[k] > score[best]) best = k;
    }
    if (best == 0 || best == 2 * lag || score[best] < 0.25 || stop()) return {};
    double competing = 0;
    for (int k = 0; k <= 2 * lag; ++k)
        if (std::abs (k - best) > 3) competing = std::max (competing, score[k]);
    if (competing > 0.98 * score[best]) return {}; // periodic/ambiguous reference

    // Refine locally in the time domain using the same interpolator used to
    // align the final fit data, including downsampling when needed.
    const auto correlation = [&] (double offset)
    {
        double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
        int count = 0;
        const int stride = std::max (1, len / 8192);
        for (int i = 0; i < len; i += stride)
        {
            const double x = dry[start+i], y = interpolate (wet, (start + i + offset) * ratio, band);
            sx += x; sy += y; xx += x*x; yy += y*y; xy += x*y; ++count;
        }
        return std::abs (xy - sx * sy / count) /
            std::sqrt (std::max (1e-30, (xx - sx*sx/count) * (yy - sy*sy/count)));
    };
    double left = best - lag - 0.8, right = best - lag + 0.8;
    for (int i = 0; i < 24 && ! stop(); ++i)
    {
        const double m1 = (2 * left + right) / 3, m2 = (left + 2 * right) / 3;
        if (correlation (m1) < correlation (m2)) left = m1;
        else right = m2;
    }
    if (stop()) return {};
    double offset = (left + right) / 2;
    if (std::abs (offset - std::round (offset)) < 1e-4) offset = std::round (offset);
    Alignment result;
    result.offset = offset;
    result.correlation = correlation (offset);
    // Exclude edges where interpolation would need samples outside the recording.
    const int first = std::max (0, int (std::ceil (16 / ratio - offset)));
    const int last = std::min (int (dry.size()), int (std::floor ((wet.size() - 17.0) / ratio - offset)) + 1);
    if (last - first < 1024) return {};
    result.dry.assign (dry.begin() + first, dry.begin() + last);
    result.wet.reserve (result.dry.size());
    for (int i = first; i < last; ++i)
    {
        if ((i & 255) == 0 && stop()) return {};
        result.wet.push_back (ratio == 1 && offset == std::round (offset)
            ? wet[i + int (offset)] : float (interpolate (wet, (i + offset) * ratio, band)));
    }
    result.valid = true;
    return result;
}

using Coefficients = std::array<double, 3>;

struct Evaluation
{
    double error = 0, targetEnergy = 0;
    Coefficients gradient {};
    std::array<Coefficients, 3> normal {};
    double residualDb() const { return 10 * std::log10 (std::max (1e-30, error / std::max (1e-30, targetEnergy))); }
};

// y[n] = b0*x[n] + b1*x[n-1] + a*y[n-1].
// Each derivative carries a delayed state, so the fit differentiates
// the recursive program rather than pretending each output is independent.
inline Evaluation evaluate (std::span<const float> input, std::span<const float> target,
                            Coefficients c, size_t first, size_t last)
{
    Evaluation result;
    double prevX = 0, prevY = 0;
    Coefficients derivative {};
    for (size_t i = 0; i < last; ++i)
    {
        const double x = input[i];
        const double y = c[0] * x + c[1] * prevX + c[2] * prevY;
        derivative = { x + c[2] * derivative[0], prevX + c[2] * derivative[1], prevY + c[2] * derivative[2] };
        prevX = x; prevY = y;
        if (i < first) continue;
        const double e = y - target[i];
        result.error += e * e;
        result.targetEnergy += double (target[i]) * target[i];
        for (int j = 0; j < 3; ++j)
        {
            result.gradient[j] += 2 * e * derivative[j];
            for (int k = 0; k < 3; ++k) result.normal[j][k] += 2 * derivative[j] * derivative[k];
        }
    }
    return result;
}

inline Coefficients step (Evaluation v, double damping, int dimensions)
{
    auto& a = v.normal;
    auto& b = v.gradient;
    for (int i = 0; i < dimensions; ++i)
    {
        a[i][i] += damping * (1 + a[i][i]);
        b[i] = -b[i];
    }
    for (int i = 0; i < dimensions; ++i)
    {
        int pivot = i;
        for (int j = i + 1; j < dimensions; ++j) if (std::abs (a[j][i]) > std::abs (a[pivot][i])) pivot = j;
        std::swap (a[i], a[pivot]); std::swap (b[i], b[pivot]);
        const double d = a[i][i];
        if (std::abs (d) < 1e-15) return {};
        for (int j = i; j < dimensions; ++j) a[i][j] /= d;
        b[i] /= d;
        for (int j = 0; j < dimensions; ++j)
            if (j != i)
            {
                const double q = a[j][i];
                for (int k = i; k < dimensions; ++k) a[j][k] -= q * a[i][k];
                b[j] -= q * b[i];
            }
    }
    if (dimensions == 2) b[2] = 0;
    return b;
}

// A finite-memory parallel Hammerstein model. Term order is linear,
// quadratic, cubic. Each branch has its own causal FIR taps.
struct FiniteModel
{
    int taps = 0, terms = 0;
    std::vector<double> weights;
};

inline double basis (double x, int term) noexcept
{
    return term == 0 ? x : term == 1 ? x * x : x * x * x;
}

inline double sample (const FiniteModel& model, std::span<const float> input, size_t i)
{
    double y = 0;
    for (int term = 0; term < model.terms; ++term)
        for (int tap = 0; tap < model.taps && size_t (tap) <= i; ++tap)
            y += model.weights[term * model.taps + tap] * basis (input[i - tap], term);
    return y;
}

inline Evaluation evaluate (std::span<const float> input, std::span<const float> target,
                            const FiniteModel& model, size_t first, size_t last)
{
    Evaluation result;
    for (size_t i = first; i < last; ++i)
    {
        const double e = sample (model, input, i) - target[i];
        result.error += e * e;
        result.targetEnergy += double (target[i]) * target[i];
    }
    return result;
}

template <class Stop>
FiniteModel fitFinite (std::span<const float> input, std::span<const float> target,
                       size_t frames, int taps, int terms, Stop stop)
{
    constexpr int maxColumns = 32;
    const int columns = taps * terms;
    if (taps <= 0 || terms <= 0 || terms > 3 || columns > maxColumns || frames > input.size()
        || frames > target.size() || frames <= size_t (columns)) return {};
    std::array<std::array<double, maxColumns>, maxColumns> gram {};
    std::array<double, maxColumns> rhs {}, row {};
    for (size_t i = 0; i < frames; ++i)
    {
        if ((i & 511) == 0 && stop()) return {};
        for (int term = 0; term < terms; ++term)
            for (int tap = 0; tap < taps; ++tap)
                row[term * taps + tap] = size_t (tap) <= i ? basis (input[i - tap], term) : 0;
        for (int j = 0; j < columns; ++j)
        {
            rhs[j] += row[j] * target[i];
            for (int k = 0; k <= j; ++k) gram[j][k] += row[j] * row[k];
        }
    }
    // Normalize columns before a regularized Cholesky solve, so high-order
    // polynomial terms are not rejected simply because their units are small.
    std::array<double, maxColumns> scale {};
    for (int j = 0; j < columns; ++j) scale[j] = std::sqrt (std::max (gram[j][j], 1e-20));
    for (int j = 0; j < columns; ++j)
    {
        rhs[j] /= scale[j];
        for (int k = 0; k <= j; ++k) gram[j][k] /= scale[j] * scale[k];
        gram[j][j] += 1e-9;
    }
    for (int j = 0; j < columns; ++j)
        for (int k = 0; k <= j; ++k)
        {
            double value = gram[j][k];
            for (int m = 0; m < k; ++m) value -= gram[j][m] * gram[k][m];
            if (j == k)
            {
                if (value <= 0 || ! std::isfinite (value)) return {};
                gram[j][k] = std::sqrt (value);
            }
            else gram[j][k] = value / gram[k][k];
        }
    for (int j = 0; j < columns; ++j)
    {
        for (int k = 0; k < j; ++k) rhs[j] -= gram[j][k] * rhs[k];
        rhs[j] /= gram[j][j];
    }
    for (int j = columns - 1; j >= 0; --j)
    {
        for (int k = j + 1; k < columns; ++k) rhs[j] -= gram[k][j] * rhs[k];
        rhs[j] /= gram[j][j];
    }
    FiniteModel result { taps, terms, {} };
    for (int j = 0; j < columns; ++j)
    {
        const double value = rhs[j] / scale[j];
        if (! std::isfinite (value) || std::abs (value) > 4) return {};
        result.weights.push_back (value);
    }
    return result;
}

struct Fit
{
    Coefficients coeff {};
    double baselineDb = 0, validationDb = 0;
    size_t trainingFrames = 0, validationFrames = 0;
    bool fir = false, valid = false;
    FiniteModel finite;
};

template <class Stop>
Fit fit (std::span<const float> input, std::span<const float> target, Stop stop)
{
    if (input.size() != target.size() || input.size() < 1024) return {};
    if (std::any_of (input.begin(), input.end(), [](float x) { return ! std::isfinite (x) || std::abs (x) > 64; })
        || std::any_of (target.begin(), target.end(), [](float x) { return ! std::isfinite (x) || std::abs (x) > 64; })) return {};
    const size_t end = input.size(), split = end * 3 / 5, selectionEnd = end * 4 / 5;
    const auto optimize = [&](int dimensions)
    {
        Coefficients c { 1, 0, 0 };
        double damping = 0.001;
        auto current = evaluate (input, target, c, 0, split);
        for (int i = 0; i < 32 && ! stop(); ++i)
        {
            const auto delta = step (current, damping, dimensions);
            auto proposal = c;
            for (int k = 0; k < dimensions; ++k)
                proposal[k] = std::clamp (c[k] + delta[k], k == 2 ? -0.98 : -4.0, k == 2 ? 0.98 : 4.0);
            if (proposal == c) break;
            auto e = evaluate (input, target, proposal, 0, split);
            if (e.error < current.error)
            {
                c = proposal; current = e; damping = std::max (1e-9, damping * 0.35);
            }
            else damping = std::min (1.0e6, damping * 8);
        }
        return c;
    };
    const auto full = optimize (3), fir = optimize (2);
    if (stop()) return {};
    const double fullSelection = evaluate (input, target, full, split, selectionEnd).error;
    const double firSelection = evaluate (input, target, fir, split, selectionEnd).error;
    const bool simpler = firSelection <= fullSelection * 1.01 + 1e-10;
    const auto best = simpler ? fir : full;
    const auto baseline = evaluate (input, target, { 1, 0, 0 }, selectionEnd, end);
    auto validation = evaluate (input, target, best, selectionEnd, end);
    const auto selection = evaluate (input, target, best, split, selectionEnd);
    double bestSelection = selection.error;
    FiniteModel finite;
    constexpr std::array<std::pair<int, int>, 6> choices {{
        { 4, 1 }, { 8, 1 }, { 16, 1 }, { 32, 1 }, { 4, 3 }, { 8, 3 }
    }};
    for (const auto& [taps, terms] : choices)
    {
        if (stop()) return {};
        const auto candidate = fitFinite (input, target, split, taps, terms, stop);
        if (candidate.weights.empty()) continue;
        const double error = evaluate (input, target, candidate, split, selectionEnd).error;
        if (error + 1e-10 * selection.targetEnergy < bestSelection * 0.98)
        {
            finite = candidate;
            bestSelection = error;
        }
    }
    if (stop()) return {};
    if (finite.taps > 0) validation = evaluate (input, target, finite, selectionEnd, end);
    const double inputEnergy = std::inner_product (input.begin(), input.begin() + split, input.begin(), 0.0);
    const bool valid = inputEnergy > 1e-8 && baseline.targetEnergy > 1e-8 && validation.error < baseline.error * 0.95
                    && std::isfinite (validation.error);
    return { best, baseline.residualDb(), validation.residualDb(), split, end - selectionEnd, finite.taps > 0 || simpler, valid, std::move (finite) };
}

inline std::string finiteSource (const FiniteModel& model, bool cpp)
{
    std::string text = cpp ? "SG_NAME (\"Inverse finite-memory fit\")\nSG_DC_OFF\nSG_INPUT (audio, In)\nSG_OUTPUT (audio, Out)\n"
                           : "@name \"Inverse finite-memory fit\"\n@dc off\nin audio In\nout audio Out\nui scope Out\n";
    const auto name = [&] (int term, int tap)
    {
        return "T" + std::to_string (term + 1) + "_" + std::to_string (tap);
    };
    for (int j = 0; j < model.terms; ++j)
        for (int k = 0; k < model.taps; ++k)
        {
            const auto param = name (j, k);
            const auto value = discovery::number (model.weights[j * model.taps + k]);
            text += cpp ? "SG_PARAM (" + param + ", -4, 4, " + value + ")\n"
                        : "param " + param + " -4 4 " + value + "\n";
        }
    if (cpp)
        text += "struct Voice { double delay[" + std::to_string (model.taps - 1) + "] {}; };\n"
                "void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params& p, int n)\n"
                "{\nfor (int i = 0; i < n; ++i) {\n";
    else
    {
        for (int k = 1; k < model.taps; ++k) text += "var d" + std::to_string (k) + ";\n";
        text += "@sample\n";
    }
    const auto signal = [&] (int k)
    {
        if (k == 0) return std::string (cpp ? "in.In[i]" : "In");
        return cpp ? "v.delay[" + std::to_string (k - 1) + "]" : "d" + std::to_string (k);
    };
    for (int k = 0; k < model.taps; ++k)
    {
        const auto x = "x" + std::to_string (k);
        text += (cpp ? "const double " : "") + x + " = " + signal (k) + ";\n";
        if (model.terms > 1)
            text += std::string (cpp ? "const double " : "") + "q" + std::to_string (k) + " = " + x + " * " + x + ";\n";
    }
    text += cpp ? "double y = 0;\n" : "y = 0;\n";
    for (int j = 0; j < model.terms; ++j)
        for (int k = 0; k < model.taps; ++k)
        {
            const auto index = std::to_string (k);
            const auto term = j == 0 ? "x" + index : j == 1 ? "q" + index : "q" + index + " * x" + index;
            text += "y = y + " + std::string (cpp ? "p." : "") + name (j, k) + " * " + term + ";\n";
        }
    text += cpp ? "out.Out[i] = float(y);\n" : "Out = y;\n";
    for (int k = model.taps - 1; k > 0; --k) text += signal (k) + " = " + signal (k - 1) + ";\n";
    return text + (cpp ? "}\n}\n" : "");
}

inline std::string source (const Fit& f, bool cpp)
{
    if (f.finite.taps > 0) return finiteSource (f.finite, cpp);
    using discovery::number;
    std::string out = cpp
        ? "SG_NAME (\"Inverse DSP fit\")\nSG_DC_OFF\nSG_INPUT (audio, In)\nSG_OUTPUT (audio, Out)\n"
          "SG_PARAM (Direct, -4, 4, " + number (f.coeff[0]) + ")\nSG_PARAM (Delay, -4, 4, " + number (f.coeff[1]) + ")\n"
        : "@name \"Inverse DSP fit\"\n@dc off\nin audio In\nout audio Out\nui scope Out\n"
          "param Direct -4 4 " + number (f.coeff[0]) + "\nparam Delay -4 4 " + number (f.coeff[1]) + "\n";
    if (! f.fir)
        out += cpp ? "SG_PARAM (Pole, -0.98, 0.98, " + number (f.coeff[2]) + ")\n"
                   : "param Pole -0.98 0.98 " + number (f.coeff[2]) + "\n";
    if (cpp)
    {
        out += f.fir ? "struct Voice { double x = 0; };\n" : "struct Voice { double x = 0, y = 0; };\n";
        out += "void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params& p, int n)\n"
               "{\n    for (int i = 0; i < n; ++i) {\n        const double x = in.In[i];\n"
               "        const double y = p.Direct * x + p.Delay * v.x";
        if (! f.fir) out += " + std::clamp(double(p.Pole), -0.98, 0.98) * v.y";
        out += ";\n        out.Out[i] = float(y);\n        v.x = x;\n";
        if (! f.fir) out += "        v.y = y;\n";
        return out + "    }\n}\n";
    }
    out += f.fir ? "var memoryIn;\n" : "var memoryIn, memoryOut;\n";
    out += "@sample\ny = Direct * In + Delay * memoryIn";
    if (! f.fir) out += " + clamp(Pole, -0.98, 0.98) * memoryOut";
    out += ";\nOut = y;\nmemoryIn = In;\n";
    if (! f.fir) out += "memoryOut = y;\n";
    return out;
}
}
