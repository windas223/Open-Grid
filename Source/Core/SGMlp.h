#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sg
{
// a small dense network with training (tanh hidden layers, sigmoid / tanh / linear output)
struct Mlp
{
    static constexpr int kIn = 4, kOut = 4, kMaxH = 32, kMaxL = 3, kMaxW = kMaxH * kMaxH;
    int layers = 1, hidden = 8;                          // hidden layers / width
    // weights: layer l maps width(l) -> width(l+1); widths: in, hidden..., out
    std::array<std::array<float, kMaxW + kMaxH>, kMaxL + 1> W {};    // [out][in] row major + bias at the end
    std::array<std::array<float, kMaxW + kMaxH>, kMaxL + 1> m {}, v {}, g {};   // Adam moments + gradient
    int adamT = 0;

    int width (int l) const noexcept { return l == 0 ? kIn : (l == layers + 1 ? kOut : hidden); }
    int nW (int l) const noexcept { return width (l + 1) * width (l); }   // weights of layer l (then width(l+1) biases)

    void configure (int nLayers, int nHidden, uint32_t seed)
    {
        layers = std::clamp (nLayers, 1, kMaxL); hidden = std::clamp (nHidden, 2, kMaxH);
        uint32_t s = seed * 2654435761u + 12345u;
        auto rnd = [&s] { s = s * 1664525u + 1013904223u; return ((float) (s >> 8) * (1.0f / 8388608.0f) - 1.0f); };
        for (int l = 0; l <= layers; ++l)
        {
            const float k = std::sqrt (3.0f / (float) width (l));          // uniform with variance 1 / fan-in
            for (int i = 0; i < nW (l); ++i) W[(size_t) l][(size_t) i] = rnd() * k * 1.4f;
            for (int i = 0; i < width (l + 1); ++i) W[(size_t) l][(size_t) (nW (l) + i)] = rnd() * 0.1f;
        }
        for (auto* a : { &m, &v }) for (auto& r : *a) r.fill (0.0f);
        adamT = 0;
    }

    // forward; acts[l] holds the activations of layer l (acts[0] = input); outAct: 0 sigmoid, 1 tanh, 2 linear
    void forward (const float* x, float acts[kMaxL + 2][kMaxH], int outAct) const noexcept
    {
        for (int i = 0; i < kIn; ++i) acts[0][i] = x[i];
        for (int l = 0; l <= layers; ++l)
        {
            const int I = width (l), O = width (l + 1);
            const float* w = W[(size_t) l].data();
            const bool last = l == layers;
            for (int o = 0; o < O; ++o)
            {
                float s = w[nW (l) + o];
                for (int i = 0; i < I; ++i) s += w[o * I + i] * acts[l][i];
                acts[l + 1][o] = ! last ? std::tanh (s) : outAct == 0 ? 1.0f / (1.0f + std::exp (-s)) : outAct == 1 ? std::tanh (s) : s;
            }
        }
    }
    // morph between two networks of the same shape
    void forwardMorph (const Mlp& b, float t, const float* x, float acts[kMaxL + 2][kMaxH], int outAct) const noexcept
    {
        for (int i = 0; i < kIn; ++i) acts[0][i] = x[i];
        for (int l = 0; l <= layers; ++l)
        {
            const int I = width (l), O = width (l + 1);
            const float* wa = W[(size_t) l].data(); const float* wb = b.W[(size_t) l].data();
            const bool last = l == layers;
            for (int o = 0; o < O; ++o)
            {
                float s = wa[nW (l) + o] + (wb[nW (l) + o] - wa[nW (l) + o]) * t;
                for (int i = 0; i < I; ++i) s += (wa[o * I + i] + (wb[o * I + i] - wa[o * I + i]) * t) * acts[l][i];
                acts[l + 1][o] = ! last ? std::tanh (s) : outAct == 0 ? 1.0f / (1.0f + std::exp (-s)) : outAct == 1 ? std::tanh (s) : s;
            }
        }
    }

    // one Adam step on a mini-batch; returns the mean squared error before the step
    float trainStep (const float (*xs)[kIn], const float (*ys)[kOut], const int* idx, int batch, float lr, int outAct, int rankedPairs = 0, float (*inputGradient)[kIn] = nullptr) noexcept
    {
        for (int l = 0; l <= layers; ++l) std::fill (g[(size_t) l].begin(), g[(size_t) l].begin() + nW (l) + width (l + 1), 0.0f);
        float acts[kMaxL + 2][kMaxH] {}, delta[kMaxL + 2][kMaxH] {};
        double loss = 0;
        // In the final ranked pairs the first row is a measured pass, the
        // second a measured failure. Pairwise logistic loss acts on logits.
        const int pairStart = batch - 2 * std::clamp (rankedPairs, 0, batch / 2);
        float pairGradient = 0;
        for (int bI = 0; bI < batch; ++bI)
        {
            const int e = idx[bI];
            forward (xs[e], acts, outAct);
            const int L = layers + 1;
            for (int o = 0; o < kOut; ++o)
            {
                const float y = acts[L][o], err = y - ys[e][o];
                loss += (double) err * err;
                const float dact = outAct == 0 ? y * (1.0f - y) : outAct == 1 ? 1.0f - y * y : 1.0f;
                delta[L][o] = 2.0f * err * dact / (float) (batch * kOut);
            }
            if (bI >= pairStart)
            {
                const bool winner = (bI - pairStart) % 2 == 0;
                if (winner)
                {
                    float partner[kMaxL + 2][kMaxH] {};
                    float self[kMaxL + 2][kMaxH] {};
                    forward (xs[e], self, 2);
                    forward (xs[idx[bI + 1]], partner, 2);
                    const float gap = std::clamp (self[L][0] - partner[L][0], -30.0f, 30.0f);
                    pairGradient = 1.0f / (float (batch) * (1.0f + std::exp (gap)));
                }
                delta[L][0] += winner ? -pairGradient : pairGradient;
            }
            for (int l = layers; l >= 0; --l)
            {
                const int I = width (l), O = width (l + 1);
                float* gw = g[(size_t) l].data(); const float* w = W[(size_t) l].data();
                for (int o = 0; o < O; ++o)
                {
                    const float d = delta[l + 1][o];
                    for (int i = 0; i < I; ++i) gw[o * I + i] += d * acts[l][i];
                    gw[nW (l) + o] += d;
                }
                if (l > 0)
                    for (int i = 0; i < I; ++i)
                    {
                        float s = 0.0f;
                        for (int o = 0; o < O; ++o) s += w[o * I + i] * delta[l + 1][o];
                        delta[l][i] = s * (1.0f - acts[l][i] * acts[l][i]);       // tanh'
                    }
            }
            if (inputGradient != nullptr)
                for (int i = 0; i < kIn; ++i)
                {
                    float d = 0;
                    for (int o = 0; o < width (1); ++o) d += W[0][o * kIn + i] * delta[1][o];
                    inputGradient[bI][i] = d;
                }
        }
        ++adamT;
        const float b1 = 0.9f, b2 = 0.999f, c1 = 1.0f - std::pow (b1, (float) adamT), c2 = 1.0f - std::pow (b2, (float) adamT);
        for (int l = 0; l <= layers; ++l)
            for (int i = 0, n = nW (l) + width (l + 1); i < n; ++i)
            {
                float& mm = m[(size_t) l][(size_t) i]; float& vv = v[(size_t) l][(size_t) i]; const float gg = g[(size_t) l][(size_t) i];
                mm = b1 * mm + (1.0f - b1) * gg; vv = b2 * vv + (1.0f - b2) * gg * gg;
                W[(size_t) l][(size_t) i] -= lr * (mm / c1) / (std::sqrt (vv / c2) + 1.0e-8f);
            }
        return (float) (loss / (batch * kOut));
    }
};

}
