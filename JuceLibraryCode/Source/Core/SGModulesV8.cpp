// =============================================================================
//  Spectra Grid - v8 modules: Macro (group) container + Macro In / Out ports,
//  Voice Stack (unison), MIDI Out (Note FX)
// =============================================================================
#include "SGEngine.h"
#include <cmath>
#include <complex>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

struct OwnedSpec8 { std::unique_ptr<NodeSpec> own; explicit OwnedSpec8 (const NodeSpec& s) : own (std::make_unique<NodeSpec> (s)) {} };

const std::vector<std::string> kPortTypes { "Audio", "Modulation", "Pitch", "Gate" };
SigType typeOf (int i) { return i == 1 ? SigType::Mod : i == 2 ? SigType::Pitch : i == 3 ? SigType::Gate : SigType::Audio; }

// Macro container: its ports mirror the Macro In / Out modules inside it. The engine never runs it:
// the compiler wires the outside cables straight to the modules inside (zero cost).
// v18: with its FFT setting on it is a Spectral Macro - it does run: every input is cut into overlapping
// windowed frames, the modules inside run on the spectrum (one sample = one bin, Re / Im as two stereo
// signals, via FFT Bins In / Out) in their own engine, and the frames are overlap-added back.
class GroupNode : private OwnedSpec8, public Node
{
public:
    explicit GroupNode (const NodeSpec& s) : OwnedSpec8 (s), Node (*own) {}
    ~GroupNode() override { delete inner.load(); for (auto* e : retired) delete e; }
    bool setDynamicPorts (std::vector<PortSpec> ins, std::vector<PortSpec> outs) override
    {
        own->ins = std::move (ins); own->outs = std::move (outs);
        allocInputState (own->ins.size());
        return true;
    }
    int fftSize() const noexcept { return numParams() > 1 && pi (1) > 0 ? (128 << std::clamp (pi (1), 1, 6)) : 0; }   // 256 .. 8192
    int overlap() const noexcept { return numParams() > 2 ? (2 << std::clamp (pi (2), 0, 2)) : 4; }                    // 2 / 4 / 8
    float latencySamples() const override { return (float) fftSize(); }

    bool setInnerPatch (Patch& sub, double sampleRate, std::string& err) override
    {
        Engine* e = inner.load();
        if (e == nullptr || innerSr != sampleRate)
        {
            auto* ne = new Engine (1);
            ne->dcBlockOutputs = false; ne->sleepEnabled = false;
            ne->prepare (sampleRate, kMaxSpecN / 2 + 1);
            ne->rebuild (sub);
            innerSr = sampleRate;
            if (e != nullptr) retired.push_back (e);          // the audio thread may still be inside it: freed with the module
            inner.store (ne);
        }
        else
        {
            const auto rep = e->rebuild (sub);
            e->collectGarbage();
            if (! rep.ok && ! rep.log.empty()) err = "Spectral Macro: " + rep.log.back();
        }
        bool hasOut = false;
        for (auto& n : sub.nodes) hasOut |= n.type == "fft_bins_out";
        if (! hasOut) err = "Spectral Macro has no FFT Bins Out inside - it outputs silence";
        return true;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int N = fftSize();
        Engine* e = inner.load (std::memory_order_acquire);
        if (N == 0 || e == nullptr)
        {
            for (int p = 0; p < (int) spec.outs.size(); ++p) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (p, ch), SG_OUT (p, ch) + c.n, 0.0f);
            return;
        }
        const int nIn = (int) spec.ins.size(), nOut = (int) spec.outs.size(), O = overlap();
        if (N != curN || O != curO || nIn != curIn || nOut != curOut) reset (N, O, nIn, nOut);
        const int hop = N / O, bins = N / 2 + 1;
        const auto& fft = FFT::get (N);
        const float norm = (2.0f / (float) O) / (float) N;      // sine window in and out: sin^2 overlap-adds to O/2
        for (int i = 0; i < c.n; ++i)
        {
            for (int p = 0; p < nIn; ++p) for (int ch = 0; ch < 2; ++ch) inRing[(size_t) (p * 2 + ch)][(size_t) w] = SG_IN (p, ch)[i];
            for (int p = 0; p < nOut; ++p)
                for (int ch = 0; ch < 2; ++ch)
                {
                    auto& r = outRing[(size_t) (p * 2 + ch)];
                    SG_OUT (p, ch)[i] = r[(size_t) w];
                    r[(size_t) w] = 0.0f;
                }
            w = (w + 1) % N;
            if (++hopCnt < hop) continue;
            hopCnt = 0;
            // analysis: every input port, both channels
            for (int p = 0; p < nIn; ++p)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const auto& r = inRing[(size_t) (p * 2 + ch)];
                    for (int t = 0; t < N; ++t) work[(size_t) t] = { r[(size_t) ((w + t) % N)] * win[(size_t) t], 0.0f };
                    fft.perform (work.data(), false);
                    float* re = specIn[(size_t) (p * 4 + ch)].data(); float* im = specIn[(size_t) (p * 4 + 2 + ch)].data();
                    for (int k = 0; k < bins; ++k) { re[k] = work[(size_t) k].real(); im[k] = work[(size_t) k].imag(); }
                }
            for (auto& v : specOut) std::fill (v.begin(), v.begin() + bins, 0.0f);
            // the modules inside: one block of 'bins' samples = one frame
            e->setSpectralIO (inPtrs.data(), outPtrs.data(), nIn, nOut, bins, c.sr / (float) N, frame++);
            e->macros[0].store (0.0f, std::memory_order_relaxed);
            float* dummy[2] { scratch[0].data(), scratch[1].data() };
            const float* none[2] { zeros.data(), zeros.data() };
            e->process (dummy, 2, none, 2, none, 2, bins, nullptr, 0);
            // synthesis
            for (int p = 0; p < nOut; ++p)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float* re = specOut[(size_t) (p * 4 + ch)].data(); const float* im = specOut[(size_t) (p * 4 + 2 + ch)].data();
                    for (int k = 0; k < bins; ++k)
                    {
                        float a = re[k], b = (k == 0 || k == N / 2) ? 0.0f : im[k];
                        if (! std::isfinite (a) || ! std::isfinite (b)) a = b = 0.0f;
                        work[(size_t) k] = { a, b };
                    }
                    for (int k = 1; k < N / 2; ++k) work[(size_t) (N - k)] = std::conj (work[(size_t) k]);
                    fft.perform (work.data(), true);
                    auto& r = outRing[(size_t) (p * 2 + ch)];
                    for (int t = 0; t < N; ++t) r[(size_t) ((w + t) % N)] += work[(size_t) t].real() * win[(size_t) t] * norm;
                }
        }
    }

private:
    static constexpr int kMaxSpecN = 8192;
    void reset (int N, int O, int nIn, int nOut)
    {
        curN = N; curO = O; curIn = nIn; curOut = nOut; w = 0; hopCnt = 0;
        const int bins = N / 2 + 1;
        inRing.assign ((size_t) nIn * 2, std::vector<float> ((size_t) N, 0.0f));
        outRing.assign ((size_t) nOut * 2, std::vector<float> ((size_t) N, 0.0f));
        specIn.assign ((size_t) nIn * 4, std::vector<float> ((size_t) bins, 0.0f));
        specOut.assign ((size_t) nOut * 4, std::vector<float> ((size_t) bins, 0.0f));
        inPtrs.clear(); for (auto& v : specIn) inPtrs.push_back (v.data());
        outPtrs.clear(); for (auto& v : specOut) outPtrs.push_back (v.data());
        if (inPtrs.empty()) inPtrs.push_back (nullptr);
        if (outPtrs.empty()) outPtrs.push_back (nullptr);
        work.assign ((size_t) N, {});
        win.resize ((size_t) N);
        for (int t = 0; t < N; ++t) win[(size_t) t] = std::sin (kPi * ((float) t + 0.5f) / (float) N);
        for (auto& v : scratch) v.assign ((size_t) bins, 0.0f);
        zeros.assign ((size_t) bins, 0.0f);
    }
    std::atomic<Engine*> inner { nullptr };
    std::vector<Engine*> retired;
    double innerSr = 0;
    int curN = 0, curO = 0, curIn = -1, curOut = -1, w = 0, hopCnt = 0;
    uint64_t frame = 0;
    std::vector<std::vector<float>> inRing, outRing, specIn, specOut;
    std::vector<const float*> inPtrs; std::vector<float*> outPtrs;
    std::vector<std::complex<float>> work;
    std::vector<float> win, zeros;
    std::vector<float> scratch[2];
};

// Macro In / Out: port modules inside a Macro (also pass-through if ever compiled on their own)
class PortNode : private OwnedSpec8, public Node
{
public:
    explicit PortNode (const NodeSpec& s) : OwnedSpec8 (s), Node (*own) {}
    bool setDynamicPorts (std::vector<PortSpec> ins, std::vector<PortSpec> outs) override
    {
        own->ins = std::move (ins); own->outs = std::move (outs);
        allocInputState (own->ins.size());
        return true;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int p = 0; p < (int) spec.outs.size(); ++p)
            for (int ch = 0; ch < 2; ++ch)
            {
                if (p < (int) spec.ins.size()) std::copy (SG_IN (p, ch), SG_IN (p, ch) + c.n, SG_OUT (p, ch));
                else std::fill (SG_OUT (p, ch), SG_OUT (p, ch) + c.n, 0.0f);
            }
    }
};

//------------------------------------------------------------------------------
// Voice Stack: the engine plays 'Voices' voices per note; this module tells each one who it is
class VoiceStackNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int idx = c.vi ? c.vi->stackIndex : 0, cnt = c.vi ? std::max (1, c.vi->stackCount) : 1;
        const float spread = cnt > 1 ? -1.0f + 2.0f * (float) idx / (float) (cnt - 1) : 0.0f;
        const float detune = p (1), width = p (2);
        for (int i = 0; i < c.n; ++i)
        {
            SG_OUT (0, 0)[i] = (float) idx;
            SG_OUT (1, 0)[i] = spread;
            SG_OUT (2, 0)[i] = SG_IN (0, 0)[i] + spread * detune;
            SG_OUT (3, 0)[i] = spread * width;
            SG_OUT (4, 0)[i] = (float) cnt;
        }
        for (int o = 0; o < 5; ++o) copyToRight (out, o, c.n);
    }
};

//------------------------------------------------------------------------------
// MIDI Out: turns each voice's gate / pitch / velocity into notes sent to the host (Note FX)
class MidiOutNode : public Node
{
public:
    using Node::Node;
    void prepare (float s) override { Node::prepare (s); for (auto& n : playing) n = -1; for (auto& g : lastGate) g = 0.0f; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        auto* bus = c.gi ? c.gi->hostOut : nullptr;
        const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
        const int chan = std::clamp (pi (0), 0, 15);          // v17 fix: choice index 0..15 = channel 1..16 (was one channel low)
        const int transpose = pi (1);
        const bool retrigOnPitch = pi (2) == 1;
        const int base = c.gi ? c.gi->blockOffset : 0;
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (1, 0)[i];
            const int note = std::clamp ((int) std::lround (SG_IN (0, 0)[i]) + transpose, 0, 127);
            const bool on = g > 0.5f, was = lastGate[v] > 0.5f;
            auto send = [&] (uint8_t st, int d1, int d2) { if (bus) { MidiEv e; e.pos = base + i; e.status = st; e.d1 = (uint8_t) d1; e.d2 = (uint8_t) d2; e.flags = 4; bus->push (e); } };
            if (on && ! was)
            {
                const int vel = std::clamp ((int) std::lround (SG_IN (2, 0)[i] * 127.0f), 1, 127);
                send ((uint8_t) (0x90 | chan), note, vel); playing[v] = note;
            }
            else if (! on && was && playing[v] >= 0) { send ((uint8_t) (0x80 | chan), playing[v], 0); playing[v] = -1; }
            else if (on && retrigOnPitch && playing[v] >= 0 && note != playing[v])
            {
                const int vel = std::clamp ((int) std::lround (SG_IN (2, 0)[i] * 127.0f), 1, 127);
                send ((uint8_t) (0x80 | chan), playing[v], 0); send ((uint8_t) (0x90 | chan), note, vel); playing[v] = note;
            }
            lastGate[v] = g;
        }
        displayValue.store ((float) playing[v], std::memory_order_relaxed);
    }
private:
    int playing[kMaxVoices] {};
    float lastGate[kMaxVoices] {};
};
} // namespace

//==============================================================================
void registerV8Modules (Registry& r)
{
    { auto s = mk ("group", "Macro", Category::Util,
                   "A container for modules. Select modules and press Ctrl+G to build one; double-click it to go inside. "
                   "Its ports are the Macro In / Macro Out modules inside it. Costs nothing: the compiler wires straight through.");
      s.outs = {}; s.editor = "groupview";
      s.params = { choice ("Oversample", { "1x", "2x", "4x", "8x", "16x", "32x" }),
                   choice ("FFT", { "Off", "256", "512", "1024", "2048", "4096", "8192" }), choice ("Overlap", { "2x", "4x", "8x" }, 1) };
      reg<GroupNode> (r, s); }
    { auto s = mk ("spectral_macro", "Spectral Macro", Category::FFT,
                   "Build your own FFT effect: a Macro whose inside runs on the spectrum. Each frame, "
                   "FFT Bins In outputs the bins one per sample (Re and Im as two signals, plus Mag, Phase, Bin number and Hz); any modules process "
                   "them - Multiply, Complex, Compare, filters across frequency, Frame Delay for previous frames - and FFT Bins Out resynthesises. "
                   "FFT size 256-8192, overlap 2/4/8x; latency = FFT size (reported to the host). Double-click to go inside.");
      s.outs = {}; s.editor = "groupview";
      s.params = { choice ("Oversample", { "1x", "2x", "4x", "8x", "16x", "32x" }),
                   choice ("FFT", { "Off", "256", "512", "1024", "2048", "4096", "8192" }, 4), choice ("Overlap", { "2x", "4x", "8x" }, 1) };
      reg<GroupNode> (r, s); }
    { auto s = mk ("oversample", "Oversample", Category::Util,
                   "Runs everything inside it at 1x to 32x the sample rate (an oversampled Macro): drops in as a Macro set to 4x "
                   "with an audio In and Out already wired. Double-click to go inside and put distortion, feedback FM or filters there. "
                   "Change the factor with its Oversample setting; up / down sampling uses steep half-band filters.");
      s.outs = {}; s.editor = "groupview";
      s.params = { choice ("Oversample", { "1x", "2x", "4x", "8x", "16x", "32x" }, 2) };
      reg<GroupNode> (r, s); }
    { auto s = mk ("group_in", "Macro In", Category::IO, "An input port of the Macro it is inside. Name it with Rename; order follows the vertical position.");
      s.params = { choice ("Type", kPortTypes) };
      s.outs = { pout ("In", SigType::Audio) };
      reg<PortNode> (r, s); }
    { auto s = mk ("group_out", "Macro Out", Category::IO, "An output port of the Macro it is inside. Name it with Rename; order follows the vertical position.");
      s.params = { choice ("Type", kPortTypes) };
      s.ins = { pin ("Out", SigType::Audio) };
      reg<PortNode> (r, s); }

    { auto s = mk ("voice_stack", "Voice Stack", Category::Note,
                   "Unison as part of the engine: every note plays 'Voices' voices. Outputs which stacked voice this is "
                   "(Index 0..N-1), its Spread (-1..1, use it for detune, pan, filter, phase...), a detuned Pitch and a Pan value.");
      s.params = { prmInt ("Voices", 1, 16, 4), prm ("Detune", 0, 12, 0.15f, "st", 2.5f), prm ("Width", 0, 1, 0.8f) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Replace, DefSrc::NotePitch) };
      s.outs = { pout ("Index", SigType::Mod), pout ("Spread", SigType::Mod), pout ("Pitch", SigType::Pitch), pout ("Pan", SigType::Mod), pout ("Count", SigType::Mod) };
      reg<VoiceStackNode> (r, s); }

    { auto s = mk ("midi_out", "MIDI Out", Category::Note,
                   "Sends notes to the host: each voice's Gate starts / ends a note at its Pitch with its Velocity. Use the grid as a MIDI effect "
                   "(Patch > Mode > Note FX): transpose, chords with Voice Stack, generative melodies, arps...");
      std::vector<std::string> chans; for (int i = 1; i <= 16; ++i) chans.push_back (std::to_string (i));
      s.params = { choice ("Channel", chans), prmInt ("Transpose", -48, 48, 0, "st"), choice ("Pitch Change", { "Keep note", "New note" }, 1) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Replace, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Replace, DefSrc::NoteGate),
                pin ("Velocity", SigType::Mod, -1, InMode::Replace, DefSrc::Velocity) };
      s.isSink = true; s.midiNode = true; s.editor = "readout_hidden";
      reg<MidiOutNode> (r, s); }
}
} // namespace sg
