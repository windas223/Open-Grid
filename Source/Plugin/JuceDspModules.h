// =============================================================================
//  Spectra Grid - modules built on JUCE's dsp module (v16.7)
//    Convolver   juce::dsp::Convolution: impulse responses (rooms, cabinets,
//                any audio file as an IR), predelay, low / high cut, mix
//    Noise Gate  juce::dsp::NoiseGate: threshold, ratio, attack, release
//    Band Split  juce::dsp::LinkwitzRileyFilter: 3 phase-coherent bands
//                (Low / Mid / High sum back to the input), per voice
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <juce_dsp/juce_dsp.h>
#include "../Core/SGAnalogFilters.h"
#include "../Core/SGNode.h"

namespace sgdsp
{
void registerModules();

class ConvolverNode : public sg::Node
{
public:
    explicit ConvolverNode (const sg::NodeSpec& s);
    void prepare (float sampleRate) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
    void saveExtra (sg::ExtraData&) const override;
    void loadExtra (const sg::ExtraData&) override;
    void collectGarbage() override { if (pi (pNormalise) != lastNorm) { lastNorm = pi (pNormalise); pushImpulse(); } }
    // message thread: a new impulse response (any length up to 20 s, mono or stereo)
    void setImpulse (std::vector<float> l, std::vector<float> r, double sampleRate, const juce::String& name);
    juce::String irName() const { const juce::ScopedLock sl (irLock); return name; }
    double irSeconds() const { const juce::ScopedLock sl (irLock); return irSr > 0 ? (double) irL.size() / irSr : 0.0; }
    std::vector<float> irPreview (int points) const;      // peak envelope for the module face
    enum P { pMix, pOutput, pPredelay, pLowCut, pHighCut, pNormalise };
private:
    void pushImpulse();
    juce::dsp::Convolution conv { juce::dsp::Convolution::NonUniform { 512 } };
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> pre { 48000 };
    juce::dsp::FirstOrderTPTFilter<float> lowCut, highCut;
    juce::AudioBuffer<float> work;
    mutable juce::CriticalSection irLock;
    std::vector<float> irL, irR; double irSr = 48000; juce::String name;
    bool prepared = false;
    float lastLow = -1, lastHigh = -1;
    int lastNorm = 1;
};

class NoiseGateNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    juce::dsp::NoiseGate<float> gate;
    juce::AudioBuffer<float> work;
};

class BandSplitNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void reserveVoices (int n) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    struct Bands { juce::dsp::LinkwitzRileyFilter<float> lp1, hp1, lp2, hp2, ap2; float f1 = -1, f2 = -1; };
    sg::VoiceSlots<Bands> st;
};

class CompressorNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    juce::dsp::Compressor<float> compressor;
    juce::AudioBuffer<float> work;
};

class LimiterNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    juce::dsp::Limiter<float> limiter;
    juce::AudioBuffer<float> work;
};

class ReverbNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    juce::dsp::Reverb reverb;
    juce::AudioBuffer<float> work;
};

class TptFilterNode : public sg::Node
{
public:
    using sg::Node::Node;
    void prepare (float sampleRate) override;
    void reserveVoices (int n) override;
    void noteOn (int voice, const sg::VoiceInfo&) override;
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override;
private:
    struct State { sg::va::Oversampler os; sg::va::Svf filter; sg::va::SvfCoef coef; float cutoff = -1.0f, resonance = -1.0f; };
    sg::VoiceSlots<State> states;
};
} // namespace sgdsp
