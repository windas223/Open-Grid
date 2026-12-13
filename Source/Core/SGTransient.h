// =============================================================================
//  Open Grid - v62 premium Transient Shaper: Attack, Body and Sustain shaped separately.
//
//  Detection (level independent, log domain):
//   - optional detector focus high-pass (2-pole), stereo link 0..100 %
//   - fast peak follower (0.2 ms attack / 25 ms release) against a slow power follower (time constant follows Attack Time)
//   - onset strength = fast dB - slow dB; an onset above Sensitivity restarts the envelope clock and latches its strength
//  Segmentation (partition of unity, smooth - no switching):
//   a(t) = exp(-t / Ta)                         attack: the first Ta ms of every hit
//   b(t) = (1 - a(t)) * exp(-(t) / (Ta + Tb))   body: the following Tb ms (the drum's tone / the note's bloom)
//   s(t) = 1 - k*(a + b)                        sustain: the tail and every steady part (k = latched strength 0..1)
//   gain dB = k*(Attack*a + Body*b) + Sustain*s,  sustain gain fades out below -60 dBFS (no noise pumping)
//  Lookahead (0..5 ms, reported as latency) lets the attack gain arrive with the very first cycle, gain is smoothed by a
//  2-pole filter at about 1.2 kHz (no ripple / aliasing on the audio), optional soft clip guard, Mix and Output.
//  Plain C++.  UI feeds: displayRingN 0 = level dB, 1 = gain dB, 2 = segment code (attack weight - body weight*... see below).
// =============================================================================
#pragma once
#include "SGNode.h"
#include <cmath>
#include <algorithm>
#include <vector>

namespace sg
{
struct TransientShaperNode : Node
{
    using Node::Node;
    enum { pAttack, pSustain, pOutput, pBody, pAttackTime, pBodyTime, pSens, pLook, pLink, pFocus, pClip, pMix, kNum };
    static constexpr int kMaxLook = 512, kDecim = 32;
    struct S
    {
        double fast[2] {}, slow[2] {}, hpZ[2][2] {};
        double t = 1.0e9, k = 0.0, g1 = 1.0, g2 = 1.0;
        float line[2][kMaxLook] {};
        int w = 0;
        bool armed = true;
        float accLv = -120.0f, accG = 0.0f, accA = 0.0f, accB = 0.0f;
        int dec = 0;
        float mixS = -1.0f, outS = -1.0f, lookS = -1.0f;
    };
    S st[kMaxVoices] {};
    FloatRing ringLevel { 1 << 13 }, ringGain { 1 << 13 }, ringA { 1 << 13 }, ringB { 1 << 13 };
    std::atomic<float> meterIn { 0.0f }, meterOut { 0.0f }, meterGain { 0.0f };
    std::atomic<uint64_t> displayAge {0};
    std::atomic_flag displayWriter = ATOMIC_FLAG_INIT;

    float latencySamples() const override { return std::round (std::clamp (p (pLook), 0.0f, 5.0f) * 0.001f * sr); }
    DynamicsMeter dynamicsMeter() const noexcept override { return { meterIn.load(), meterOut.load(), meterGain.load() }; }
    const FloatRing* displayRing() const override { return &ringLevel; }
    const FloatRing* displayRingN (int i) const override
    { return i == 0 ? &ringLevel : i == 1 ? &ringGain : i == 2 ? &ringA : i == 3 ? &ringB : nullptr; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        auto& mixS=s.mixS; auto& outS=s.outS; auto& lookS=s.lookS;
        const uint64_t age = c.vi ? c.vi->age : 0;
        const bool ui = !displayWriter.test_and_set(std::memory_order_acquire);
        const bool publish = ui;
        if(publish) displayAge.store(age,std::memory_order_relaxed);
        const double fs = c.sr;
        const float attDb = p (pAttack), susDb = p (pSustain), bodyDb = p (pBody);
        const double Ta = std::max (1.0, (double) p (pAttackTime)) * 0.001 * fs;
        const double Tb = std::max (1.0, (double) p (pBodyTime)) * 0.001 * fs;
        const float sens = p (pSens);                       // dB of onset strength needed
        const int look = std::clamp ((int) std::lround (std::clamp (p (pLook), 0.0f, 5.0f) * 0.001f * fs), 0, kMaxLook - 1);
        const float link = std::clamp (p (pLink) * 0.01f, 0.0f, 1.0f);
        const float focus = p (pFocus);
        const bool clip = pi (pClip) == 1;
        const float mixT = std::clamp (p (pMix) * 0.01f, 0.0f, 1.0f), outT = dbToGain (p (pOutput));
        if (mixS < 0.0f) { mixS = mixT; outS = outT; lookS = (float) look; }
        const double fA = 1.0 - std::exp (-1.0 / (0.0002 * fs)), fR = 1.0 - std::exp (-1.0 / (0.025 * fs));
        const double sT = 1.0 - std::exp (-1.0 / (std::max (8.0, 2.5 * Ta) ));     // slow power follower
        const double gs = 1.0 - std::exp (-2.0 * kPiD * 1200.0 / fs);
        // detector focus high-pass (RBJ 2-pole, Q 0.707)
        const bool hp = focus > 21.0f;
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        if (hp)
        {
            const double w0 = 2.0 * kPiD * std::min ((double) focus, 0.45 * fs) / fs, cw = std::cos (w0), al = std::sin (w0) / (2.0 * 0.7071);
            const double a0 = 1 + al;
            b0 = (1 + cw) / 2 / a0; b1 = -(1 + cw) / a0; b2 = (1 + cw) / 2 / a0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
        }
        const float sm = 1.0f - std::exp (-1.0f / (0.01f * c.sr));
        float inPk = 0, outPk = 0, grLast = 0;
        for (int i = 0; i < c.n; ++i)
        {
            const float x[2] = { in[0][i], in[1][i] };
            for (int ch = 0; ch < 2; ++ch)
            {
                double d = x[ch];
                if (hp)
                {
                    const double y = b0 * d + s.hpZ[ch][0];
                    s.hpZ[ch][0] = b1 * d - a1 * y + s.hpZ[ch][1];
                    s.hpZ[ch][1] = b2 * d - a2 * y;
                    d = y;
                }
                const double a = std::abs (d);
                s.fast[ch] += (a - s.fast[ch]) * (a > s.fast[ch] ? fA : fR);
                s.slow[ch] += (d * d - s.slow[ch]) * sT;
            }
            // stereo link: blend each channel's strength toward the max
            double strength = 0, level = 0;
            {
                double sc[2];
                for (int ch = 0; ch < 2; ++ch)
                    sc[ch] = 20.0 * std::log10 (s.fast[ch] + 1e-9) - 10.0 * std::log10 (2.0 * s.slow[ch] + 1e-18);
                const double mx = std::max (sc[0], sc[1]), av = 0.5 * (sc[0] + sc[1]);
                strength = av + (mx - av) * link;
                level = 20.0 * std::log10 (std::max (s.fast[0], s.fast[1]) + 1e-9);
            }
            if (level < -70.0) strength = 0.0;
            // onset: re-arm when the strength falls back below half the sensitivity (hysteresis)
            if (s.armed && strength > sens)
            {
                s.t = 0.0; s.k = std::clamp ((strength - sens) / 9.0 + 0.35, 0.0, 1.0); s.armed = false;
            }
            else if (! s.armed && s.t < Ta) s.k = std::max (s.k, std::clamp ((strength - sens) / 9.0 + 0.35, 0.0, 1.0));
            if (strength < sens * 0.5) s.armed = true;
            s.t += 1.0;
            const double a = std::exp (-s.t / Ta);
            const double b = (1.0 - a) * std::exp (-s.t / (Ta + Tb));
            const double kA = s.k * a, kB = s.k * b;
            const double susGate = std::clamp ((level + 66.0) / 12.0, 0.0, 1.0);     // no sustain lift on the noise floor
            const double gdb = std::clamp (kA * attDb + kB * bodyDb + (1.0 - kA - kB) * susDb * susGate, -30.0, 30.0);
            s.g1 += (std::pow (10.0, gdb / 20.0) - s.g1) * gs; s.g2 += (s.g1 - s.g2) * gs;
            // lookahead delay: the gain computed now meets the audio it reacts to
            mixS += (mixT - mixS) * sm; outS += (outT - outS) * sm;
            lookS += ((float) look - lookS) * sm * 0.2f;          // lookahead glides (no click when it is changed)
            const int li = (int) lookS; const float lf = lookS - (float) li;
            const int rd = (s.w - li + kMaxLook) % kMaxLook, rd2 = (rd - 1 + kMaxLook) % kMaxLook;
            for (int ch = 0; ch < 2; ++ch)
            {
                s.line[ch][s.w] = x[ch];
                const float dry = s.line[ch][rd] + (s.line[ch][rd2] - s.line[ch][rd]) * lf;
                float y = dry * (float) s.g2;
                if (clip) y = (float) std::tanh (y * 0.95) / 0.95f;   // gentle guard against boosted attacks
                y = dry + (y - dry) * mixS;
                y *= outS;
                out[ch][i] = std::abs (y) < 1e-20f ? 0.0f : y;
                outPk = std::max (outPk, std::abs (y)); inPk = std::max (inPk, std::abs (dry));
            }
            s.w = (s.w + 1) % kMaxLook;
            grLast = (float) gdb;
            if (publish)
            {   // decimated UI feeds
                s.accLv = std::max (s.accLv, (float) level); s.accG += (float) gdb; s.accA = std::max (s.accA, (float) kA); s.accB = std::max (s.accB, (float) kB);
                if (++s.dec >= kDecim)
                {
                    const float g = s.accG / (float) kDecim;
                    ringLevel.write (&s.accLv, 1); ringGain.write (&g, 1); ringA.write (&s.accA, 1); ringB.write (&s.accB, 1);
                    s.dec = 0; s.accLv = -120.0f; s.accG = 0.0f; s.accA = s.accB = 0.0f;
                }
            }
        }
        if (publish) { meterIn.store (inPk); meterOut.store (outPk); meterGain.store (grLast); displayValue.store (grLast); }
        if(ui) displayWriter.clear(std::memory_order_release);
    }
};
} // namespace sg
