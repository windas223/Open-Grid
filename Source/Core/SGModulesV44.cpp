// =============================================================================
//  Open Grid - v44 module registration: Neural Net, XYZH (see SGModulesV44.h). Compiled inside SGEngine.cpp.
// =============================================================================
#pragma once
#include "SGModulesV44.h"
#include "SGAnalyzer.h"
#include "SGModMatrix.h"

namespace sg
{
void registerV44Modules (Registry& r)
{
    {
        NodeSpec s; s.id = "neural_net"; s.name = "Neural Net"; s.cat = Category::Math;
        s.help = "A real neural network as a modulation brain: 4 inputs -> network -> 4 outputs. Size: Small (1 x 8), Medium (2 x 16), "
                 "Large (3 x 32 neurons). LEARN: hold Teach (button or gate) while the Target inputs say what each output should be "
                 "for where the inputs are now - it trains as you play and keeps every example in the patch; Clear forgets them. "
                 "CHAOS: a random network morphing (Morph) between Seed A and Seed B - feed it LFOs, get smooth, non-linear, "
                 "repeatable motion. MODEL: drop an .ognn file on it. Rate: Control (every 8 samples, smoothed) or Audio. "
                 "Drive scales the inputs, Range sets 0..1 or -1..1 outputs, the Loss output shows how well it has learned.";
        s.params = { choice ("Size", { "Small", "Medium", "Large" }, 1), choice ("Mode", { "Learn", "Chaos", "Model" }, 1),
                     choice ("Train", { "Off", "On" }, 1), choice ("Rate", { "Control", "Audio" }, 0),
                     prmInt ("Seed A", 0, 999, 1), prmInt ("Seed B", 0, 999, 2), prm ("Morph", 0, 1, 0),
                     prm ("Drive", 0.1f, 8, 1, "x", 0.5f), prm ("Smooth", 0, 500, 10, "ms", 0.4f), choice ("Range", { "0..1", "-1..1" }, 0),
                     choice ("Teach", { "Off", "On" }, 0), choice ("Clear", { "-", "Clear" }, 0) };
        s.ins = { pin ("In 1", SigType::Mod), pin ("In 2", SigType::Mod), pin ("In 3", SigType::Mod), pin ("In 4", SigType::Mod),
                  pin ("Target 1", SigType::Mod), pin ("Target 2", SigType::Mod), pin ("Target 3", SigType::Mod), pin ("Target 4", SigType::Mod),
                  pin ("Teach", SigType::Gate), pin ("Clear", SigType::Gate), pin ("Morph", SigType::Mod, NeuralNetNode::pMorph) };
        s.outs = { pout ("Out 1", SigType::Mod), pout ("Out 2", SigType::Mod), pout ("Out 3", SigType::Mod), pout ("Out 4", SigType::Mod), pout ("Loss", SigType::Mod) };
        s.forceGlobal = true;
        s.editor = "neuralnet";
        reg<NeuralNetNode> (r, s);
    }
    {
        NodeSpec s; s.id = "xyzh"; s.name = "XYZH"; s.cat = Category::Mix;
        s.help = "A 3D blend space for up to 8 sources. They sit on the corners of a cube; the puck at X / Y / Z mixes them and H "
                 "(halo) sets how wide each source's field is - small = only the nearest corner, large = a smooth blend of all. "
                 "Patch any audio or modulation into the sources and any LFO / envelope / sequencer into X, Y, Z, H. Motion moves the "
                 "puck by itself: Orbit, Figure-8 or Wander (Speed, Depth). Outputs: the mix, the puck position (X, Y, Z) and every "
                 "source's weight (W1..W8) to drive other modules. Full editor: drag the puck (Alt = height), drag the space to turn it.";
        s.params = { prm ("X", 0, 1, 0.5f), prm ("Y", 0, 1, 0.5f), prm ("Z", 0, 1, 0.5f), prm ("H", 0, 1, 0.4f),
                     prmInt ("Sources", 2, 8, 8), choice ("Motion", { "Still", "Orbit", "Figure-8", "Wander" }, 0),
                     prm ("Speed", 0.01f, 20, 0.25f, "Hz", 0.35f), prm ("Depth", 0, 1, 0.6f), prm ("Level", 0, 2, 1) };
        for (int k = 1; k <= 8; ++k) s.ins.push_back (pin ("Source " + std::to_string (k), SigType::Audio));
        s.ins.push_back (pin ("X", SigType::Mod, XyzhNode::pX)); s.ins.push_back (pin ("Y", SigType::Mod, XyzhNode::pY));
        s.ins.push_back (pin ("Z", SigType::Mod, XyzhNode::pZ)); s.ins.push_back (pin ("H", SigType::Mod, XyzhNode::pH));
        s.outs = { pout ("Mix", SigType::Audio), pout ("X", SigType::Mod), pout ("Y", SigType::Mod), pout ("Z", SigType::Mod) };
        for (int k = 1; k <= 8; ++k) s.outs.push_back (pout ("W" + std::to_string (k), SigType::Mod));
        s.editor = "xyzh";
        reg<XyzhNode> (r, s);
    }
    {
        // v45
        NodeSpec s; s.id = "signal_analyzer"; s.name = "Signal Analyzer"; s.cat = Category::Util;
        s.help = "Scope, spectrum, spectrogram, vectorscope, loudness meter and a measuring lab in one module. Put it anywhere: In passes "
                 "through to Thru. Double-click for the big view and click the tabs. INSIGHT: everything at a glance. LOUDNESS: EBU R128 / "
                 "BS.1770 momentary, short-term, integrated, LRA, true peak, with a streaming target. DOCTOR: patch Test into the module you "
                 "want to measure and its output back into Return, choose a Signal - Noise: frequency + phase response, latency, coherence; "
                 "Sine: THD, THD+N and the harmonics; Sweep: gain and THD across 20 Hz - 20 kHz; Level Ramp: the dynamics curve of "
                 "compressors / saturators; Impulse: the impulse response. Outputs: Loudness (0..1 = -60..0 LUFS) and Correlation to drive other modules.";
        s.params = { choice ("View", { "Insight", "Spectrum", "Scope", "Spectrogram", "Stereo", "Loudness", "Doctor" }, 0),
                     choice ("Signal", { "Off", "Noise", "Sine", "Sweep", "Level Ramp", "Impulse" }, 0),
                     prm ("Test Freq", 20, 20000, 1000, "Hz", 0.3f), prm ("Test Level", -60, 0, -12, "dB"),
                     choice ("Slope", { "Flat", "3 dB/oct", "4.5 dB/oct" }, 2), choice ("Speed", { "Fast", "Medium", "Slow" }, 1),
                     choice ("Freeze", { "Off", "On" }, 0), prm ("Scope Time", 1, 200, 20, "ms", 0.5f), choice ("Sync", { "Free", "Edge", "Pitch" }, 2),
                     choice ("Target", { "-23 EBU R128", "-16 Podcast", "-14 Streaming", "-9 Club" }, 2), choice ("Reset", { "-", "Reset" }, 0),
                     choice ("Resolution", { "2048", "4096", "8192", "16384" }, 2), choice ("Peak Hold", { "Off", "On" }, 0) };
        s.ins = { pin ("In", SigType::Audio), pin ("Return", SigType::Audio) };
        s.outs = { pout ("Thru", SigType::Audio), pout ("Test", SigType::Audio), pout ("Loudness", SigType::Mod), pout ("Correlation", SigType::Mod) };
        s.forceGlobal = true;
        s.editor = "analyzer";
        reg<SignalAnalyzerNode> (r, s);
    }
    reg<ModMatrixNode> (r, modMatrixSpec());          // v46
}
} // namespace sg
