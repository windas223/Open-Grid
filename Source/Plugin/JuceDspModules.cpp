// =============================================================================
//  Spectra Grid - modules built on JUCE's dsp module (see JuceDspModules.h)
// =============================================================================
#include "JuceDspModules.h"

namespace sgdsp
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

static constexpr int kMaxProcess = 4096;          // largest block the engine hands over (oversampled regions included)

//==============================================================================
// Convolver
ConvolverNode::ConvolverNode (const sg::NodeSpec& s) : sg::Node (s)
{
    // Generate the deterministic factory response once. Each node owns its copy.
    static const auto room = [] {
        // out of the box: a small stereo room (decaying, slightly coloured noise, 1.2 s)
        const double impulseRate = 48000.0;
        const int len = (int) (impulseRate * 1.2);
        std::vector<float> l ((size_t) len), r ((size_t) len);
        juce::Random rnd (7);
        float lpL = 0, lpR = 0;
        for (int i = 0; i < len; ++i)
        {
            const float t = (float) i / (float) impulseRate;
            const float env = std::exp (-t * 5.8f) * (i < 96 ? (float) i / 96.0f : 1.0f);
            const float k = 0.35f + 0.6f * std::exp (-t * 3.0f);                     // darker as it decays
            lpL += (rnd.nextFloat() * 2.0f - 1.0f - lpL) * k; lpR += (rnd.nextFloat() * 2.0f - 1.0f - lpR) * k;
            l[(size_t) i] = lpL * env; r[(size_t) i] = lpR * env;
        }
        l[0] = 0.6f; r[0] = 0.6f;
        return std::make_pair(std::move(l), std::move(r));
    }();
    irL = room.first; irR = room.second; irSr = 48000.0; name = "Small Room (built-in)";
}

void ConvolverNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    const juce::dsp::ProcessSpec processSpec { (double) sampleRate, (juce::uint32) kMaxProcess, 2 };
    prepared = true;
    lastNorm = pi(pNormalise);
    pushImpulse(); // load before prepare so the first render uses the selected IR
    auto convolutionSpec = processSpec;
    convolutionSpec.maximumBlockSize = sg::kMaxBlock;
    conv.prepare (convolutionSpec);
    pre.setMaximumDelayInSamples ((int) (sampleRate * 0.25) + 8);
    pre.prepare (processSpec);
    lowCut.prepare (processSpec); highCut.prepare (processSpec);
    lowCut.setType (juce::dsp::FirstOrderTPTFilterType::highpass);
    highCut.setType (juce::dsp::FirstOrderTPTFilterType::lowpass);
    work.setSize (2, kMaxProcess);
    lastLow = lastHigh = -1;
}

void ConvolverNode::pushImpulse()
{
    if (! prepared) return;
    juce::AudioBuffer<float> b;
    double rate;
    {
        const juce::ScopedLock sl (irLock);
        if (irL.empty()) return;
        rate = irSr;
        b.setSize (2, (int) irL.size());
        b.copyFrom (0, 0, irL.data(), (int) irL.size());
        b.copyFrom (1, 0, (irR.size() == irL.size() ? irR : irL).data(), (int) irL.size());
    }
    // loadImpulseResponse is designed for any thread: the swap happens safely in the background
    conv.loadImpulseResponse (std::move (b), rate, juce::dsp::Convolution::Stereo::yes, juce::dsp::Convolution::Trim::yes,
                              pi (pNormalise) == 1 ? juce::dsp::Convolution::Normalise::yes : juce::dsp::Convolution::Normalise::no);
}

void ConvolverNode::setImpulse (std::vector<float> l, std::vector<float> r, double sampleRate, const juce::String& nm)
{
    const size_t maxLen = (size_t) (sampleRate * 20.0);
    if (l.size() > maxLen) l.resize (maxLen);
    if (r.size() > maxLen) r.resize (maxLen);
    {
        const juce::ScopedLock sl (irLock);
        irL = std::move (l); irR = std::move (r); irSr = sampleRate; name = nm;
    }
    pushImpulse();
}

std::vector<float> ConvolverNode::irPreview (int points) const
{
    const juce::ScopedLock sl (irLock);
    std::vector<float> v ((size_t) std::max (1, points), 0.0f);
    if (irL.empty()) return v;
    float mx = 1.0e-9f;
    for (int k = 0; k < points; ++k)
    {
        const size_t a = irL.size() * (size_t) k / (size_t) points, b = std::max (a + 1, irL.size() * (size_t) (k + 1) / (size_t) points);
        float pk = 0; for (size_t i = a; i < b; ++i) pk = std::max (pk, std::abs (irL[i]));
        v[(size_t) k] = pk; mx = std::max (mx, pk);
    }
    for (auto& x : v) x = std::sqrt (x / mx);
    return v;
}

void ConvolverNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = std::min (c.n, kMaxProcess);
    const float mix = p (pMix), g = sg::dbToGain (p (pOutput));
    if (p (pLowCut) != lastLow) { lastLow = p (pLowCut); lowCut.setCutoffFrequency (lastLow); }
    if (p (pHighCut) != lastHigh) { lastHigh = p (pHighCut); highCut.setCutoffFrequency (std::min (lastHigh, c.sr * 0.45f)); }
    pre.setDelay (std::max (0.0f, p (pPredelay) * 0.001f * c.sr));
    for (int ch = 0; ch < 2; ++ch) work.copyFrom (ch, 0, SG_IN (0, ch), n);
    float* chans[2] = { work.getWritePointer (0), work.getWritePointer (1) };
    juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
    juce::dsp::ProcessContextReplacing<float> ctx (block);
    if (p (pPredelay) > 0.01f) pre.process (ctx);
    // Oversampled callbacks can exceed the engine quantum.
    for (int pos = 0; pos < n; pos += sg::kMaxBlock)
    {
        auto slice = block.getSubBlock((size_t)pos, (size_t)std::min(sg::kMaxBlock, n - pos));
        juce::dsp::ProcessContextReplacing<float> part(slice);
        conv.process(part);
    }
    if (lastLow > 21.0f) lowCut.process (ctx);
    if (lastHigh < 19900.0f) highCut.process (ctx);
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* w = work.getReadPointer (ch);
        for (int i = 0; i < n; ++i) SG_OUT (0, ch)[i] = (SG_IN (0, ch)[i] * (1.0f - mix) + w[i] * mix) * g;
    }
}

void ConvolverNode::saveExtra (sg::ExtraData& d) const
{
    const juce::ScopedLock sl (irLock);
    if (name.endsWith ("(built-in)") || irL.empty()) return;
    d.arrays["irL"] = irL;
    if (irR.size() == irL.size()) d.arrays["irR"] = irR;
    d.arrays["irRate"] = { (float) irSr };
    d.strings["irName"] = name.toStdString();
}

void ConvolverNode::loadExtra (const sg::ExtraData& d)
{
    auto l = d.arrays.find ("irL");
    if (l == d.arrays.end()) return;
    auto r = d.arrays.find ("irR"); auto rt = d.arrays.find ("irRate"); auto nm = d.strings.find ("irName");
    setImpulse (l->second, r != d.arrays.end() ? r->second : l->second, rt != d.arrays.end() && ! rt->second.empty() ? rt->second[0] : 48000.0,
                nm != d.strings.end() ? juce::String (nm->second) : juce::String ("IR"));
}

//==============================================================================
// Noise gate
void NoiseGateNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    gate.prepare ({ (double) sampleRate, (juce::uint32) kMaxProcess, 2 });
    work.setSize (2, kMaxProcess);
}

void NoiseGateNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = std::min (c.n, kMaxProcess);
    gate.setThreshold (p (0)); gate.setRatio (std::max (1.0f, p (1))); gate.setAttack (p (2)); gate.setRelease (p (3));
    for (int ch = 0; ch < 2; ++ch) work.copyFrom (ch, 0, SG_IN (0, ch), n);
    float* chans[2] = { work.getWritePointer (0), work.getWritePointer (1) };
    juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
    gate.process (juce::dsp::ProcessContextReplacing<float> (block));
    for (int ch = 0; ch < 2; ++ch) std::copy (chans[ch], chans[ch] + n, SG_OUT (0, ch));
}

//==============================================================================
// Band split (Linkwitz-Riley, 24 dB/oct): low = LP1 -> AP2, mid = HP1 -> LP2, high = HP1 -> HP2 (sums flat)
void BandSplitNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    st.clear();
    reserveVoices (voiceReserve);
}

void BandSplitNode::reserveVoices (int n)
{
    const double rate = sr;
    st.ensure (n, [rate] (Bands& b, int)
    {
        const juce::dsp::ProcessSpec spec { rate, (juce::uint32) kMaxProcess, 2 };
        for (auto* f : { &b.lp1, &b.hp1, &b.lp2, &b.hp2, &b.ap2 }) f->prepare (spec);
        b.lp1.setType (juce::dsp::LinkwitzRileyFilterType::lowpass);  b.hp1.setType (juce::dsp::LinkwitzRileyFilterType::highpass);
        b.lp2.setType (juce::dsp::LinkwitzRileyFilterType::lowpass);  b.hp2.setType (juce::dsp::LinkwitzRileyFilterType::highpass);
        b.ap2.setType (juce::dsp::LinkwitzRileyFilterType::allpass);
    });
}

void BandSplitNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    auto* b = st.get (c.voice);
    if (b == nullptr) { for (int o = 0; o < 3; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); return; }
    const float f1 = std::clamp (SG_IN (1, 0)[c.n - 1], 20.0f, c.sr * 0.4f);
    const float f2 = std::clamp (std::max (SG_IN (2, 0)[c.n - 1], f1 * 1.05f), 25.0f, c.sr * 0.45f);
    if (f1 != b->f1) { b->lp1.setCutoffFrequency (f1); b->hp1.setCutoffFrequency (f1); b->f1 = f1; }
    if (f2 != b->f2) { b->lp2.setCutoffFrequency (f2); b->hp2.setCutoffFrequency (f2); b->ap2.setCutoffFrequency (f2); b->f2 = f2; }
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, ch)[i];
            const float lo = b->ap2.processSample (ch, b->lp1.processSample (ch, x));
            const float hiAll = b->hp1.processSample (ch, x);
            SG_OUT (0, ch)[i] = lo;
            SG_OUT (1, ch)[i] = b->lp2.processSample (ch, hiAll);
            SG_OUT (2, ch)[i] = b->hp2.processSample (ch, hiAll);
        }
}

//==============================================================================
// Compressor / limiter / room reverb: global stereo effects. Parameter setters
// run on the audio thread, immediately before their matching process call.
void CompressorNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    compressor.prepare ({ (double) sampleRate, (juce::uint32) kMaxProcess, 2 });
    work.setSize (2, kMaxProcess);
}

void CompressorNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = std::clamp (c.n, 0, kMaxProcess);
    if (n == 0) return;
    compressor.setThreshold (p (0)); compressor.setRatio (p (1));
    compressor.setAttack (p (2)); compressor.setRelease (p (3));
    const float mix = p (4), gain = sg::dbToGain (p (5));
    for (int ch = 0; ch < 2; ++ch) work.copyFrom (ch, 0, SG_IN (0, ch), n);
    float* chans[2] = { work.getWritePointer (0), work.getWritePointer (1) };
    juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
    compressor.process (juce::dsp::ProcessContextReplacing<float> (block));
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            SG_OUT (0, ch)[i] = (SG_IN (0, ch)[i] * (1.0f - mix) + chans[ch][i] * mix) * gain;
}

void LimiterNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    limiter.prepare ({ (double) sampleRate, (juce::uint32) kMaxProcess, 2 });
    work.setSize (2, kMaxProcess);
}

void LimiterNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = std::clamp (c.n, 0, kMaxProcess);
    if (n == 0) return;
    limiter.setThreshold (p (0)); limiter.setRelease (p (1));
    const float gain = sg::dbToGain (p (2));
    for (int ch = 0; ch < 2; ++ch) work.copyFrom (ch, 0, SG_IN (0, ch), n);
    float* chans[2] = { work.getWritePointer (0), work.getWritePointer (1) };
    juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
    limiter.process (juce::dsp::ProcessContextReplacing<float> (block));
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i) SG_OUT (0, ch)[i] = chans[ch][i] * gain;
}

void ReverbNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    reverb.prepare ({ (double) sampleRate, (juce::uint32) kMaxProcess, 2 });
    work.setSize (2, kMaxProcess);
}

void ReverbNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = std::clamp (c.n, 0, kMaxProcess);
    if (n == 0) return;
    juce::Reverb::Parameters rp;
    rp.roomSize = p (0); rp.damping = p (1); rp.width = p (2);
    rp.freezeMode = pi (3) != 0 ? 1.0f : 0.0f;
    rp.wetLevel = 1.0f; rp.dryLevel = 0.0f;
    reverb.setParameters (rp);
    const float mix = p (4), gain = sg::dbToGain (p (5));
    for (int ch = 0; ch < 2; ++ch) work.copyFrom (ch, 0, SG_IN (0, ch), n);
    float* chans[2] = { work.getWritePointer (0), work.getWritePointer (1) };
    juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
    reverb.process (juce::dsp::ProcessContextReplacing<float> (block));
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            SG_OUT (0, ch)[i] = (SG_IN (0, ch)[i] * (1.0f - mix) + chans[ch][i] * mix) * gain;
}

//==============================================================================
// Per-voice TPT state-variable filter with sample-rate cutoff / resonance ports.
void TptFilterNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    states.clear();
    reserveVoices (voiceReserve);
}

void TptFilterNode::reserveVoices (int n)
{
    states.ensure (n, [] (State&, int) {});
}

void TptFilterNode::noteOn (int voice, const sg::VoiceInfo&)
{
    if (auto* s = states.get (voice)) *s = State {};
}

void TptFilterNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    using sg::va::D2;
    auto* s = states.get (c.voice);
    if (s == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
    const int mode = pi (2);
    const float maxHz = c.sr * 0.45f;
    for (int i = 0; i < c.n; ++i)
    {
        const float cutoff = sg::clampf (SG_IN (1, 0)[i], 20.0f, maxHz), resonance = sg::clampf (SG_IN (2, 0)[i], 0.1f, 10.0f);
        if (cutoff != s->cutoff || resonance != s->resonance)
        {
            s->cutoff = cutoff; s->resonance = resonance;
            s->coef.set (sg::va::warp (D2 (cutoff), 2.0 * c.sr), D2 (1.0 / resonance));
        }
        // twice the rate: the top octave keeps its analog shape
        const D2 y = s->os.x2 (D2 (SG_IN (0, 0)[i], SG_IN (0, 1)[i]), [&] (D2 x)
        {
            s->filter.tick (x, s->coef);
            return mode == 1 ? s->filter.bp : mode == 2 ? s->filter.hp : s->filter.lp;
        });
        SG_OUT (0, 0)[i] = (float) y.l(); SG_OUT (0, 1)[i] = (float) y.r();
    }
}
//==============================================================================
void registerModules()
{
    static bool done = false;
    if (done) return;
    done = true;
    using namespace sg;
    auto& r = Registry::get();
    {
        NodeSpec s; s.id = "convolver"; s.name = "Convolver"; s.cat = Category::FX; s.editor = "convolver";
        s.help = "Convolution with any impulse response (JUCE dsp::Convolution, zero latency): rooms, halls, cabinets, or any sound as an IR. "
                 "Drop an audio file on it or double-click to load one. Predelay, low / high cut on the wet signal, mix.";
        s.params = { prm ("Mix", 0, 1, 0.3f), prm ("Output", -24, 12, 0, "dB"), prm ("Predelay", 0, 200, 0, "ms", 0.5f),
                     prm ("Low Cut", 20, 2000, 20, "Hz", 0.3f), prm ("High Cut", 1000, 20000, 20000, "Hz", 0.3f), choice ("Normalise", { "Off", "On" }, 1) };
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
        s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new ConvolverNode (sp)); });
    }
    {
        NodeSpec s; s.id = "noise_gate"; s.name = "Noise Gate"; s.cat = Category::FX;
        s.help = "Downward expander / gate (JUCE dsp::NoiseGate): below Threshold the signal is reduced by Ratio.";
        s.params = { prm ("Threshold", -90, 0, -40, "dB"), prm ("Ratio", 1, 100, 10, ":1", 0.4f), prm ("Attack", 0.1f, 100, 1, "ms", 0.4f), prm ("Release", 5, 2000, 100, "ms", 0.4f) };
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
        s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new NoiseGateNode (sp)); });
    }
    // Keep the native 2-5 band crossover registered by SGModulesV23.
    if (r.find("band_split") == nullptr)
    {
        NodeSpec s; s.id = "band_split"; s.name = "Band Split"; s.cat = Category::Filter;
        s.help = "Three phase-coherent bands (JUCE Linkwitz-Riley, 24 dB/oct): Low / Mid / High add back up to the input. "
                 "Multiband distortion, compression, stereo width per band.";
        s.params = { prm ("Low / Mid", 20, 2000, 250, "Hz", 0.3f), prm ("Mid / High", 200, 16000, 3000, "Hz", 0.3f) };
        s.ins = { pin ("In", SigType::Audio), pin ("Low / Mid", SigType::Mod, 0), pin ("Mid / High", SigType::Mod, 1) };
        s.outs = { pout ("Low", SigType::Audio), pout ("Mid", SigType::Audio), pout ("High", SigType::Audio) };
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new BandSplitNode (sp)); });
    }
    {
        NodeSpec s; s.id = "juce_compressor"; s.hidden = true; s.name = "Compressor"; s.cat = Category::FX; s.editor = "juce_dsp";
        s.help = "Stereo dynamics compressor based on JUCE dsp::Compressor. Threshold, ratio, attack, release, dry/wet and output trim.";
        s.params = { prm ("Threshold", -60, 0, -18, "dB"), prm ("Ratio", 1, 20, 4, ":1", 0.4f),
                     prm ("Attack", 0.1f, 100, 10, "ms", 0.4f), prm ("Release", 5, 1000, 120, "ms", 0.4f),
                     prm ("Mix", 0, 1, 1), prm ("Output", -24, 12, 0, "dB") };
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new CompressorNode (sp)); });
    }
    {
        NodeSpec s; s.id = "juce_limiter"; s.name = "Limiter"; s.cat = Category::FX; s.editor = "juce_dsp";
        s.help = "Stereo peak limiter based on JUCE dsp::Limiter. Uses the JUCE limiter's compressor and hard clip stage; not a true-peak or look-ahead limiter.";
        s.params = { prm ("Threshold", -24, 0, -1, "dB"), prm ("Release", 5, 1000, 80, "ms", 0.4f), prm ("Output", -24, 0, 0, "dB") };
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new LimiterNode (sp)); });
    }
    {
        NodeSpec s; s.id = "juce_reverb"; s.hidden = true; s.name = "JUCE Room Reverb"; s.cat = Category::FX; s.editor = "juce_dsp";
        s.help = "Algorithmic stereo room reverb based on JUCE dsp::Reverb. Separate from the impulse-response Convolver.";
        s.params = { prm ("Room", 0, 1, 0.5f), prm ("Damping", 0, 1, 0.45f), prm ("Width", 0, 1, 0.85f),
                     choice ("Freeze", { "Off", "On" }, 0), prm ("Mix", 0, 1, 0.25f), prm ("Output", -24, 12, 0, "dB") };
        s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) }; s.forceGlobal = true;
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new ReverbNode (sp)); });
    }
    {
        NodeSpec s; s.id = "juce_tpt_filter"; s.name = "TPT Filter"; s.cat = Category::Filter; s.editor = "juce_dsp";
        s.help = "Clean per-voice state variable filter in double precision, 2x oversampled, with low-pass, band-pass and high-pass modes and sample-rate cutoff/resonance modulation.";
        s.params = { prm ("Cutoff", 20, 20000, 1000, "Hz", 0.25f), prm ("Resonance", 0.1f, 10, 0.7071f, "Q", 0.5f),
                     choice ("Type", { "Low-pass", "Band-pass", "High-pass" }, 0) };
        s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Mod, 0), pin ("Resonance", SigType::Mod, 1) };
        s.outs = { pout ("Out", SigType::Audio) };
        r.add (s, [] (const NodeSpec& sp) { return std::unique_ptr<Node> (new TptFilterNode (sp)); });
    }
}
} // namespace sgdsp
