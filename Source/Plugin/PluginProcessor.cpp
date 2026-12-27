#include <mutex>
#include "../Core/SGStretch.h"
#include "../Core/SGLocalML.h"
#include "../UI/BuildSystem.h"
#include "../Core/SGNodesExt.h"
// =============================================================================
//  Spectra Grid - audio processor
// =============================================================================
#include "PluginProcessor.h"
#include "../UI/ProductLayout.h"
#include "FileModules.h"
#include "JuceDspModules.h"
#if SG_EMBEDDED_PATCH
 #include "../UI/Theme.h"
 #include "../UI/PanelDesigner.h"
 #include "../UI/PresetBrowser.h"
 #include "../UI/HistoryView.h"
 #include "../UI/ModuleEditors.h"
 #include "../UI/PartialEditor.h"
 #include "../UI/SequencerEditor.h"
 #include "../UI/ChronoflowEditor.h"
 #include "../UI/WavetableEditor.h"
 #include "../UI/ResonatorEditor.h"
 #include "../UI/ResynthEditor.h"
 #include "../UI/ResynthXEditor.h"
 #include "../UI/ModernEditor.h"
 #include "../UI/MsegEditor.h"
 #include "../UI/OscEditor.h"
 #include "../UI/Matrix10Editor.h"
 #include "../UI/Matrix10Editor.inc"
#else
 #include "PluginEditor.h"
#endif
#include "PatchIO.h"
#include "../Core/SGOscillatorModules.h"
#include "../Core/SGResonator.h"
#include "../UI/NativeCode.h"
#include "../Core/SGCurve.h"
#include "HostedPlugin.h"
#include "../Core/SGSequencer.h"
#if SG_EMBEDDED_PATCH && __has_include ("BinaryData.h")
 #include "BinaryData.h"
#endif

#if SG_EMBEDDED_PATCH
static const juce::String& embeddedProductXml()
{
    static const juce::String xml (BinaryData::EmbeddedPatch_sgpatch, BinaryData::EmbeddedPatch_sgpatchSize);
    return xml;
}
static const juce::String& embeddedProductIdentity()
{
    static const auto identity = juce::String (sgui::productlayout::rendererRevision) + ":"
                               + juce::String::toHexString (embeddedProductXml().hashCode64());
    return identity;
}
#endif

static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    for (int i = 0; i < sg::kNumMacros; ++i)
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID ("macro" + juce::String (i + 1), 1),
                                                            "Macro " + juce::String (i + 1),
                                                            juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID ("master", 1), "Master Volume",
                                                        juce::NormalisableRange<float> (sgui::productlayout::masterMinDb, sgui::productlayout::masterMaxDb, 0.1f, 2.5f), 0.0f,
                                                        juce::AudioParameterFloatAttributes().withLabel ("dB")));
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID ("metroEnabled", 1), "Metronome", false));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID ("metroVolume", 1), "Metronome Volume", 0.0f, 1.0f, 0.25f));
    return l;
}

SpectraGridProcessor::SpectraGridProcessor()
    : AudioProcessor (BusesProperties()
                         #if SG_EMBEDDED_PATCH && JucePlugin_IsSynth
                          .withInput ("Input", juce::AudioChannelSet::stereo(), false)
                         #else
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                         #endif
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "PARAMS", makeLayout())
{
    {   // v60: sampler analysis cache (a known file is never analysed twice) + the learned tempo corrections
        static std::once_flag once;
        std::call_once (once, []
        {
            sg::ml::enabled().store (sgui::toolchain::settings().getBoolValue ("neuralOnsets", false));   // v67
            {   // v68 local learning store (corrections + a gated user model, loaded before any analysis)
                auto mlDir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Open Grid").getChildFile ("LocalML");
                if (mlDir.createDirectory()) { sg::ml::learn::storePath() = mlDir.getFullPathName().toStdString(); sg::ml::learn::loadUserModel(); }
            }
            auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Open Grid").getChildFile ("AnalysisCache");
            if (dir.createDirectory())
            {
                sg::SamplerNode::analysisCacheDir() = dir.getFullPathName().toStdString();
                sg::stretch::setLearningFile (dir.getChildFile ("learned_tempo.txt").getFullPathName().toStdString());
                // keep the cache under 4 GB: the least recently written analyses go first
                auto files = dir.findChildFiles (juce::File::findFiles, false, "*.sga");
                std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
                juce::int64 total = 0;
                for (auto& f : files) { total += f.getSize(); if (total > (juce::int64) 4 << 30) f.deleteFile(); }
            }
        });
    }
    for (int i = 0; i < sg::kNumMacros; ++i)
        macroParams[(size_t) i] = apvts.getRawParameterValue ("macro" + juce::String (i + 1));
    masterParam = apvts.getRawParameterValue ("master");
    metroEnabled = apvts.getRawParameterValue ("metroEnabled"); metroVolume = apvts.getRawParameterValue ("metroVolume");

    // tune the engine to this machine (JUCE knows the physical core count better than the core does)
    midiEvents.reserve (4096);
    sghost::HostedPluginNode::registerModule();
    sgdsp::registerModules();                 // Convolver, Noise Gate, Band Split (JUCE dsp)
    // DSP Lab native compositions of whole patches: the host services read embedded patches with PatchIO
    sg::discovery::graph::oscillator::modules::host::patchLoader() = [] (const std::string& text, sg::Patch& out)
    {
        const auto xml = juce::parseXML (juce::String (text));
        return xml != nullptr && sgio::patchFromXml (*xml, out);
    };
    sgfile::registerModules();                // v19: File Player (disk streaming), File Recorder
    sgui::NativeCompiler::install();     // Code nodes get compiled to native code in the background

   #if SG_EMBEDDED_PATCH
    {
        const auto& xml = embeddedProductXml();
        if (patchFromString (xml))
        {
            if (auto root = juce::parseXML (xml))
                if (auto* saved = root->getChildByName ("ProductParameters"))
                    if (auto* params = saved->getChildByName (apvts.state.getType().toString()))
                        apvts.replaceState (juce::ValueTree::fromXml (*params));
        }
        else
        {
            // Do not silently substitute Init Synth for a broken exported graph.
            juce::Logger::writeToLog ("Open Grid: invalid embedded product patch");
            jassertfalse;
        }
    }
   #else
    // The VST3/standalone app starts from the first built-in patch (Init Synth).
    // Exported products use the exact patch embedded above.
    loadTemplate (0);
   #endif
    startTimerHz (30);
}

SpectraGridProcessor::~SpectraGridProcessor()
{
    stopTimer();
    releaseResources();
}

void SpectraGridProcessor::releaseResources()
{
    productOutputPeak.store (0.0f, std::memory_order_relaxed);
    samplerPreviewBpm.store (0.0);
    keyboardState.reset();
    metroWasOn = false; metroAge = -1; metroPpq = 0.0;
    inScratch.setSize (0, 0);
}

bool SpectraGridProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
    const auto in = layouts.getMainInputChannelSet();
    if (! in.isDisabled() && in != juce::AudioChannelSet::stereo() && in != juce::AudioChannelSet::mono()) return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.getChannelSet (true, 1);
        if (! sc.isDisabled() && sc != juce::AudioChannelSet::stereo() && sc != juce::AudioChannelSet::mono()) return false;
    }
    return true;
}

void SpectraGridProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    if (!std::isfinite (sampleRate) || sampleRate < 1000.0 || sampleRate > 768000.0) sampleRate = 48000.0;
    maxBlock = juce::jmax (samplesPerBlock, 64);
    recoverDroppedMidi = false;
    inScratch.setSize (4, std::max (maxBlock, 16384), false, true, false);
    engine.prepare (sampleRate, maxBlock);
    if (sampleRate != currentSr)
    {
        currentSr = sampleRate;
        applySampleRate();
    }
}

void SpectraGridProcessor::applySampleRate()
{
            const juce::ScopedLock patchGuard (patchLock);
    compileNow();
}

void SpectraGridProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals nd;
    const int n = buffer.getNumSamples();
    if (n <= 0) return;
    if (n > inScratch.getNumSamples())
    {
        buffer.clear();
        midi.clear();
        productOutputPeak.store (0.0f, std::memory_order_relaxed);
        recoverDroppedMidi = true;
        engine.stats.numericalFaults.report (sg::NumericalFaults::oversizedBlock);
        return;
    }

    for (int i = 0; i < sg::kNumMacros; ++i)
        engine.macros[i].store (macroParams[(size_t) i]->load (std::memory_order_relaxed), std::memory_order_relaxed);

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto bpm = pos->getBpm()) engine.bpm.store (*bpm);
            if (auto ppq = pos->getPpqPosition()) engine.ppq.store (*ppq);
            engine.playing.store (pos->getIsPlaying());
        }

    keyboardState.processNextMidiBuffer (midi, 0, n, true);   // on-screen panel keyboard
    // panel keybed wheels
    if (const int b = uiBendOut.exchange (-1); b >= 0) midi.addEvent (juce::MidiMessage::pitchWheel (1, juce::jlimit (0, 16383, b)), 0);
    if (const int m = uiModOut.exchange (-1); m >= 0) midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, juce::jlimit (0, 127, m)), 0);
    midiEvents.clear();
    for (const auto meta : midi)
    {
        if (midiEvents.size() + 32 >= midiEvents.capacity()) break;
        const auto m = meta.getMessage();
        if (m.getRawDataSize() < 1 || m.getRawDataSize() > 3) continue;
        const auto* d = m.getRawData();
        midiEvents.push_back ({ meta.samplePosition, d[0], m.getRawDataSize() > 1 ? d[1] : (juce::uint8) 0, m.getRawDataSize() > 2 ? d[2] : (juce::uint8) 0 });
        if (m.isPitchWheel()) shownBend.store ((float) (m.getPitchWheelValue() - 8192) / 8192.0f, std::memory_order_relaxed);
        else if (m.isControllerOfType (1)) shownMod.store ((float) m.getControllerValue() / 127.0f, std::memory_order_relaxed);
    }

    // copy inputs (the buffer is processed in place)
    auto mainIn = getBusBuffer (buffer, true, 0);
    const int numIn = juce::jmin (2, mainIn.getNumChannels());
    for (int ch = 0; ch < numIn; ++ch) inScratch.copyFrom (ch, 0, mainIn, ch, 0, n);
    int numSide = 0;
    if (getBusCount (true) > 1 && getBus (true, 1) != nullptr && getBus (true, 1)->isEnabled())
    {
        auto side = getBusBuffer (buffer, true, 1);
        numSide = juce::jmin (2, side.getNumChannels());
        for (int ch = 0; ch < numSide; ++ch) inScratch.copyFrom (2 + ch, 0, side, ch, 0, n);
    }
    auto& scratch = inScratch;
    const float* inPtrs[2] = { scratch.getReadPointer (0), scratch.getReadPointer (numIn > 1 ? 1 : 0) };
    const float* sidePtrs[2] = { scratch.getReadPointer (2), scratch.getReadPointer (numSide > 1 ? 3 : 2) };

    auto out = getBusBuffer (buffer, false, 0);
    if (out.getNumChannels() == 0) { productOutputPeak.store (0.0f, std::memory_order_relaxed); return; }
    float* outPtrs[2] = { out.getWritePointer (0), out.getWritePointer (juce::jmin (1, out.getNumChannels() - 1)) };
    const int numOutCh = out.getNumChannels() > 1 ? 2 : 1;
    const bool paused = pausedFlag.load();
    if (paused && wasPaused)
    {
        // emergency pause: engine stopped, output silent
        productOutputPeak.store (0.0f, std::memory_order_relaxed);
        pausedAck.store (true);
        buffer.clear();
        midi.clear();
        return;
    }
    if ((wasPaused && !paused) || recoverDroppedMidi)
    {
        // resuming after an emergency stop: kill every voice first (all sound off on every channel)
        for (int ch = 0; ch < 16; ++ch)
        {
            midiEvents.insert (midiEvents.begin(), sg::MidiEv { 0, (juce::uint8) (0xB0 | ch), 120, 0 });
            midiEvents.insert (midiEvents.begin(), sg::MidiEv { 0, (juce::uint8) (0xB0 | ch), 123, 0 });
        }
        recoverDroppedMidi = false;
    }
    const int64_t hostStart = engine.sampleCounterNow();
    engine.process (outPtrs, numOutCh, inPtrs, numIn, sidePtrs, numSide, n, midiEvents.data(), (int) midiEvents.size());
    // v29.20: the previewed sampler started / wrapped its loop in this block -> the editor metronome restarts there
    int metroResetAt = -1;
    if (const uint32_t ps = sg::SamplerNode::previewSync.load (std::memory_order_acquire); ps != metroSyncSeen)
    {
        metroSyncSeen = ps;
        metroResetAt = (int) juce::jlimit<int64_t> (0, n - 1, sg::SamplerNode::previewSyncAt.load (std::memory_order_relaxed) - hostStart);
    }
    // v29.25: beats the previewed sampler's playhead crossed in this block (the click follows the audio itself:
    // markers, loops and warping included)
    int beatAt[sg::SamplerNode::kBeatRing]; int beatBar[sg::SamplerNode::kBeatRing]; int nBeats = 0;
    {
        const uint32_t bc = sg::SamplerNode::previewBeatCount.load (std::memory_order_acquire);
        if (bc - metroBeatSeen > (uint32_t) sg::SamplerNode::kBeatRing) metroBeatSeen = bc - (uint32_t) sg::SamplerNode::kBeatRing;
        for (; metroBeatSeen != bc; ++metroBeatSeen)
        {
            const auto k = metroBeatSeen % (uint32_t) sg::SamplerNode::kBeatRing;
            beatAt[nBeats] = (int) juce::jlimit<int64_t> (0, n - 1, sg::SamplerNode::previewBeatAt[k].load (std::memory_order_relaxed) - hostStart);
            beatBar[nBeats] = sg::SamplerNode::previewBeatBar[k].load (std::memory_order_relaxed);
            ++nBeats;
        }
        if (nBeats > 0) metroFollowBlocks = (int) (1.5 * currentSr / std::max (1, n));    // the sampler drives the click
        else if (metroFollowBlocks > 0) --metroFollowBlocks;
    }
    for (int ch = 2; ch < buffer.getNumChannels(); ++ch) buffer.clear (ch, 0, n);

    // NaN / Inf guard: a broken patch must never blow up the speakers
    bool bad = false;
    for (int ch = 0; ch < numOutCh && ! bad; ++ch)
        for (int i = 0; i < n; ++i) if (! std::isfinite (outPtrs[ch][i])) { bad = true; break; }
    if (bad)
    {
        out.clear();
        engine.stats.numericalFaults.report (sg::NumericalFaults::graphOutput);
    }

    // Independent click, mixed after the patch and before the emergency/master gain.
    const double previewBpm = samplerPreviewBpm.load();
    if (!paused && metroEnabled->load() > 0.5f && previewBpm > 0.0)
    {
        const double sr = currentSr, bpm = previewBpm;
        const double delta = std::clamp (std::isfinite(bpm) ? bpm : 120.0, 1.0, 999.0) / (60.0 * sr);
        double q = metroPpq;
        if (!metroWasOn) { q = 0.0; metroAge = 0; }
        const float vol = metroVolume->load();
        for (int i = 0; i < n; ++i)
        {
            if (i == metroResetAt) q = 0.0;                                  // v29.20: beat 1 = the sample's start / loop start
            if (metroFollowBlocks > 0)
            {   // v29.25: clicks exactly where the audio's beats are played
                for (int b = 0; b < nBeats; ++b) if (beatAt[b] == i) { metroAge = 0; metroAccent = beatBar[b] != 0; }
            }
            else if (std::floor(q + 1e-9) > std::floor(q - delta + 1e-9) || (i == metroResetAt)) { metroAge = 0; metroAccent = false; }
            if (metroAge >= 0)
            {
                const double t = metroAge++ / sr;
                const float y = (float)(0.35 * vol * std::sin(6.283185307179586 * (metroAccent ? 2200 : 1500) * t) * std::exp(-t * 180));
                for (int ch = 0; ch < numOutCh; ++ch) outPtrs[ch][i] += y;
                if (t >= 0.035) metroAge = -1;
            }
            q += delta;
        }
        metroPpq = q; metroWasOn = true;
    }
    else { metroWasOn = false; metroAge = -1; metroPpq = 0; }
    // master volume (smoothed per sample) + fades for pause / resume
    const float masterDb = masterParam->load();
    const float target = paused || !std::isfinite (masterDb) ? 0.0f
        : juce::Decibels::decibelsToGain (sgui::productlayout::clampMasterDb (masterDb), sgui::productlayout::masterMinDb);
    const float g0 = std::clamp (sg::safeSignal (masterGainNow, 1.0f), 0.0f, 1.0f), step = (target - g0) / (float) juce::jmax (1, n);
    if (std::abs (target - g0) < 1.0e-6f) { if (std::abs (g0 - 1.0f) > 1.0e-6f) out.applyGain (g0); }
    else for (int ch = 0; ch < out.getNumChannels(); ++ch)
    {
        auto* d = out.getWritePointer (ch);
        for (int i = 0; i < n; ++i) d[i] *= g0 + step * (float) (i + 1);
    }
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
    {
        if (sg::NumericalFaults::scrub (out.getWritePointer (ch), n, 1.0f))
            engine.stats.numericalFaults.report (sg::NumericalFaults::masterOutput);
    }
   #if SG_EMBEDDED_PATCH && JucePlugin_IsSynth
    float peak = 0.0f;
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
        peak = juce::jmax (peak, out.getMagnitude (ch, 0, n));
    // Audio-thread peak envelope: instantaneous attack, 350 ms decay.
    const float decay = std::exp (-float (n) / (0.35f * float (juce::jmax (1.0, currentSr))));
    productOutputPeak.store (juce::jmax (peak, productOutputPeak.load (std::memory_order_relaxed) * decay), std::memory_order_relaxed);
   #endif
    masterGainNow = target;
    wasPaused = paused;
    if (outputScopeEnabled.load (std::memory_order_relaxed) && out.getNumChannels() > 0)
    {
        const auto* left = out.getReadPointer (0);
        const auto* right = out.getReadPointer (out.getNumChannels() > 1 ? 1 : 0);
        const unsigned write = scopeWrite.load (std::memory_order_relaxed);
        for (int i = std::max (0, n - (int) scopeSize); i < n; ++i)
        {
            const auto slot = (write + (unsigned) i) & (scopeSize - 1);
            scopeL[slot].store (left[i], std::memory_order_relaxed);
            scopeR[slot].store (right[i], std::memory_order_relaxed);
        }
        scopeWrite.store (write + (unsigned) n, std::memory_order_release);
    }
    // MIDI to the host: notes from MIDI Out modules (+ the incoming MIDI in Note FX mode with thru on)
    const bool noteFx = gridModeNow.load() == (int) sg::GridMode::NoteFX;
    if (! (noteFx && midiThruNow.load())) midi.clear();
    for (int k = 0; k < engine.numHostMidi(); ++k)
    {
        const auto& e = engine.hostMidi()[k];
        midi.addEvent (juce::MidiMessage (e.status, e.d1, e.d2), juce::jlimit (0, juce::jmax (0, n - 1), e.pos));
    }
}

//------------------------------------------------------------------------------
void SpectraGridProcessor::readOutputScope (float* left, float* right, int count) const noexcept
{
    const auto end = scopeWrite.load (std::memory_order_acquire);
    for (int i = 0; i < count; ++i)
    {
        const auto slot = (end - (unsigned) count + (unsigned) i) & (scopeSize - 1);
        left[i] = scopeL[slot].load (std::memory_order_relaxed);
        right[i] = scopeR[slot].load (std::memory_order_relaxed);
    }
}

void SpectraGridProcessor::compileNow()
{
    const juce::ScopedLock sl (patchLock);
    compilePending = false;
    report = engine.rebuild (patch);
    if (report.ok)
    {
        gridModeNow.store ((int) patch.settings.gridMode);
        midiThruNow.store (patch.settings.midiThru);
    }
    ++reportVersion;
}

void SpectraGridProcessor::setPaused (bool p)
{
    if (p == pausedFlag.load()) return;
    if (p) { pausedAck.store (false); resetPending.store (true); }
    pausedFlag.store (p);
    // on resume the audio thread fades in from silence (the gain ramp ended at 0 when pausing)
}

void SpectraGridProcessor::timerCallback()
{
    // emergency reset: once the audio thread has stopped calling the engine, re-prepare every module
    if (resetPending.load() && pausedFlag.load() && pausedAck.load())
    {
        const juce::ScopedLock sl (patchLock);
        for (auto& nd : patch.nodes) if (nd.node) nd.node->prepare ((float) juce::jmax (8000.0, currentSr > 0 ? currentSr : 48000.0));
        compileNow();
        resetPending.store (false);
    }
    if (engine.mpeDetected.exchange (false))
    {
        const juce::ScopedTryLock sl (patchLock);
        if (sl.isLocked() && ! patch.settings.mpe) { patch.settings.mpe = true; requestCompile(); }
    }
    engine.collectGarbage();
    sgfile::service();                        // v19: File Recorder opens / closes its files here
    // v17 delay compensation: report the slowest path's latency (FFT sizes / look-ahead can change live)
    if (const int lat = engine.pathLatency(); lat != reportedLatency)
    {
        reportedLatency = lat;
        setLatencySamples (lat);
        postNotice ("Latency reported to the host: " + juce::String (lat) + " samples ("
                    + juce::String (1000.0 * lat / juce::jmax (8000.0, currentSr > 0 ? currentSr : 48000.0), 1) + " ms)");
    }
    // v17 MIDI learn: the armed knob takes the controller that just moved
    {
        int n = -1, prm = 0, cc = 0, ch = 0;
        if (engine.takeMidiLearn (n, prm, cc, ch))
        {
            pushUndo ("MIDI learn");
            juce::String name;
            {
                const juce::ScopedLock sl (patchLock);
                auto& maps = patch.ccMaps;
                maps.erase (std::remove_if (maps.begin(), maps.end(), [&] (const sg::CcMap& m) { return m.node == n && m.param == prm; }), maps.end());
                maps.push_back ({ cc, -1, n, prm, 0.0f, 1.0f });
                if (auto* pn = patch.find (n)) name = juce::String (pn->node->spec.name) + " " + juce::String (pn->node->spec.params[(size_t) prm].name);
                ++patchVersion;
            }
            requestCompile();
            postNotice ("MIDI learn: CC " + juce::String (cc) + " (channel " + juce::String (ch + 1) + ") -> " + name);
        }
    }
    {
        const juce::ScopedTryLock sl (patchLock);
        if (sl.isLocked())
        {
            for (auto& n : patch.nodes) if (n.node) { n.node->collectGarbage(); n.node->unisonMaintain(); }
            if (compilePending.load()) compileNow();
        }
    }
}

SpectraGridProcessor::Snapshot SpectraGridProcessor::Snapshot::pack (const juce::String& s)
{
    Snapshot o; o.raw = s.getNumBytesAsUTF8(); o.hash = s.hashCode64();
    {
        juce::MemoryOutputStream mo (o.z, false);
        { juce::GZIPCompressorOutputStream gz (mo, 3); gz.write (s.toRawUTF8(), o.raw); }
    }                                                    // mo trims o.z to the written size here
    return o;
}

juce::String SpectraGridProcessor::Snapshot::unpack() const
{
    juce::MemoryInputStream mi (z, false);
    juce::GZIPDecompressorInputStream gz (mi);
    juce::MemoryBlock out; out.ensureSize (raw + 1);
    juce::MemoryOutputStream mo (out, false);
    mo.writeFromInputStream (gz, -1);
    return juce::String::fromUTF8 ((const char*) mo.getData(), (int) mo.getDataSize());
}

void SpectraGridProcessor::pushUndo (const juce::String& what)
{
    const juce::ScopedLock lock (patchLock);
    auto current = patchToString();
    finishUndoEdit (current);
    auto label = what.isNotEmpty() ? what : juce::String ("Edit");
    if (undoContext.isNotEmpty() && ! label.containsIgnoreCase (undoContext)) label << "  -  " << undoContext;   // v36: which module
    auto snap = Snapshot::pack (current);
    const auto bytes = snap.z.getSize();
    pendingUndo = HistoryEntry { std::move (snap), label, bytes, juce::Time::getCurrentTime() };
}

void SpectraGridProcessor::finishUndoEdit()
{
    const juce::ScopedLock lock (patchLock);
    if (pendingUndo) finishUndoEdit (patchToString());
}

void SpectraGridProcessor::finishUndoEdit (const juce::String& current)
{
    if (! pendingUndo) return;
    if (! pendingUndo->snapshot.same (current))
    {
        undoStack.push_back (std::move (*pendingUndo));
        redoStack.clear();
        size_t total = 0;
        for (const auto& entry : undoStack) total += entry.bytes;
        constexpr size_t budget = 48u * 1024u * 1024u;               // compressed bytes (v76)
        while (undoStack.size() > 1 && (undoStack.size() > 100 || total > budget))
        {
            total -= undoStack.front().bytes;
            undoStack.erase (undoStack.begin());
            historyTrimmed = true;
        }
        ++historyVersion;
    }
    pendingUndo.reset();
}

bool SpectraGridProcessor::undo() { return restoreHistory (-1); }
bool SpectraGridProcessor::redo() { return restoreHistory (1); }

bool SpectraGridProcessor::restoreHistory (int steps)
{
    if (steps == 0) return false;
    const juce::ScopedLock lock (patchLock);
    if (! pendingUndo && (steps < 0 ? undoStack : redoStack).empty()) return false;
    const auto current = patchToString();
    finishUndoEdit (current);
    auto& from = steps < 0 ? undoStack : redoStack;
    auto& to = steps < 0 ? redoStack : undoStack;
    const auto count = (size_t) std::abs (steps);
    if (count > from.size()) return false;
    const auto target = from[from.size() - count].snapshot.unpack();
    if (! patchFromString (target)) return false;

    auto snapshot = Snapshot::pack (current);
    size_t bytes = snapshot.z.getSize();
    for (size_t i = 0; i < count; ++i)
    {
        auto entry = std::move (from.back());
        from.pop_back();
        to.push_back ({ std::move (snapshot), std::move (entry.label), bytes });
        snapshot = std::move (entry.snapshot);
        bytes = entry.bytes;
    }
    ++historyRestoreVersion;
    ++historyVersion;
    return true;
}

std::vector<SpectraGridProcessor::HistoryRow> SpectraGridProcessor::historyRows() const
{
    const juce::ScopedLock lock (patchLock);
    std::vector<HistoryRow> rows;
    for (size_t i = 0; i < redoStack.size(); ++i)
        rows.push_back ({ (int) (redoStack.size() - i), redoStack[i].label, redoStack[i].time });
    for (size_t i = undoStack.size(); i > 0; --i)
        rows.push_back ({ (int) i - (int) undoStack.size(), undoStack[i - 1].label, undoStack[i - 1].time });
    rows.push_back ({ -(int) undoStack.size(), historyTrimmed ? "Oldest retained state" : "Starting state" });
    return rows;
}

juce::String SpectraGridProcessor::patchToString()
{
    const juce::ScopedLock sl (patchLock);
    return sgio::patchToXml (patch)->toString();
}

juce::String SpectraGridProcessor::productPatchToString (const juce::String& panelXml)
{
    const juce::ScopedLock sl (patchLock);
    auto root = sgio::patchToXml (patch);
    if (auto design = juce::parseXML (panelXml); design && design->hasTagName ("SGPanel"))
    {
        if (auto* previous = root->getChildByName ("SGPanel")) root->removeChildElement (previous, true);
        root->addChildElement (design.release());
    }
    if (auto params = apvts.copyState().createXml())
        root->createNewChildElement ("ProductParameters")->addChildElement (params.release());
    return root->toString();
}

bool SpectraGridProcessor::patchFromString (const juce::String& s)
{
    auto xml = juce::parseXML (s);
    if (xml == nullptr) return false;
    {
        const juce::ScopedLock sl (patchLock);
        sg::Patch fresh;
        if (! sgio::patchFromXml (*xml, fresh)) return false;
        patch = std::move (fresh);
        needsArrange = false;
        compileNow();
    }
    ++patchVersion;
    return true;
}

bool SpectraGridProcessor::savePatchFile (const juce::File& f)
{
    lastPatchFile = f;
    return f.replaceWithText (patchToString());
}

bool SpectraGridProcessor::loadPatchFile (const juce::File& f)
{
    if (! f.existsAsFile()) return false;
    pushUndo ("load");
    lastPatchFile = f;
    return patchFromString (f.loadFileAsString());
}

void SpectraGridProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement root ("SpectraGridState");
   #if SG_EMBEDDED_PATCH
    root.setAttribute ("embeddedProductIdentity", embeddedProductIdentity());
   #endif
    {
        const juce::ScopedLock sl (patchLock);
        root.addChildElement (sgio::patchToXml (patch).release());
    }
    auto params = apvts.copyState().createXml();
    if (params) root.addChildElement (params.release());
    root.setAttribute ("editorW", editorW);
    root.setAttribute ("editorH", editorH);
    root.setAttribute ("gl", useOpenGL ? 1 : 0);
    root.setAttribute ("exportSrc", sourceFolderForExport);
    copyXmlToBinary (root, destData);
}

void SpectraGridProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName ("SpectraGridState")) return;
   #if SG_EMBEDDED_PATCH
    // JUCE's standalone wrapper automatically reloads its previous session.
    // A rebuilt product must start from its NEW embedded graph and panel.
    // DAW sessions are explicit host state and continue to restore normally.
    if (! sgui::productlayout::canRestoreProductState (wrapperType == wrapperType_Standalone,
        xml->getStringAttribute ("embeddedProductIdentity") == embeddedProductIdentity()))
        return;
   #endif
    editorW = xml->getIntAttribute ("editorW", editorW);
    editorH = xml->getIntAttribute ("editorH", editorH);
    useOpenGL = xml->getIntAttribute ("gl", 1) != 0;
    sourceFolderForExport = xml->getStringAttribute ("exportSrc");
    if (auto* p = xml->getChildByName ("SpectraGridPatch"))
    {
        const juce::ScopedLock lock (patchLock);
        if (patchFromString (p->toString()))
        {
            pendingUndo.reset();
            undoStack.clear();
            redoStack.clear();
            historyTrimmed = false;
            ++historyRestoreVersion;
            ++historyVersion;
        }
    }
    if (auto* ps = xml->getChildByName (apvts.state.getType())) apvts.replaceState (juce::ValueTree::fromXml (*ps));
}

//------------------------------------------------------------------------------
juce::StringArray SpectraGridProcessor::templateNames()
{
    return { "Init Synth", "Init Effect", "Spectral Pad", "Granular Cloud FX", "Phase Distortion Bass",
             "Additive Morph Organ", "Feedback FM", "Wavetable Supersaw Lead",
             "Modal Mallets", "Resynth Vowel Pad", "FM3 Bells (MSEG)", "Sampler Keys", "Drawn LFO Wobble",
             "Sequenced Acid (Seq + Cross Mod)", "Arp Ring-Mod Bells", "West Coast Bongos (Complex Osc + LPG)", "Code Playground (Code node + Trance Gate)",
             "Unison Saw Lead (Voice Stack)", "Note FX: Chord Maker (MIDI Out)", "Macro Demo (grouped modules)", "Audio FX: Chorus Delay Space",
             "Resonator: Coupled Bells (512 modes)",
             // 22.. quick starts (the New menu)
             "Start: Instrument (Osc > Filter > Amp, wheels wired)", "Start: Mono Lead (Mono + Glide)", "Start: Audio Effect (In > Dry/Wet > Out)",
             "Start: Code Instrument (Spectra Script)", "Start: Code Effect (Spectra Script)", "Start: C++ Effect (native C++ module)" };
}

// the Code Effect starter: a complete, commented insert effect in Spectra Script
static std::string codeEffectSource()
{
    return R"(// Spectra Script effect - edit and hear it while the audio plays. F5 = apply, Ctrl+Space = autocomplete.
// Runs every sample for each channel. Built-ins: srate, bpm, beat, modwheel, pbend ... (Ctrl+Space lists them)
@name "My Effect"
in  audio In
in  mod   DriveMod        // patch a modulator here (unconnected = 0)
out audio Out
param Drive 0 36 12
param Tone  0 1 0.6
param Mix   0 1 1
ui knob Drive
ui knob Tone
ui knob Mix
ui scope Out
ui meter level
var lp, level;

@sample
g = db2lin(Drive + DriveMod * 24);
y = tanh(In * g) / max(sqrt(g), 1);       // saturate, keep the level roughly constant
lp += (y - lp) * (0.03 + Tone * 0.95);    // one-pole tone control
Out = mix(In, lp, Mix);
level = max(abs(Out), level * 0.9995);
)";
}

void SpectraGridProcessor::loadTemplate (int index)
{
    {
        const juce::ScopedLock sl (patchLock);
        auto& p = patch;
        p.clear();
        p.panelData.clear();
        p.settings = sg::PatchSettings();
        {
            auto nm = templateNames()[index];
            if (nm.startsWith ("Start: ")) nm = nm.fromFirstOccurrenceOf ("Start: ", false, false).upToFirstOccurrenceOf (" (", false, false);
            p.name = nm.toStdString();
        }
        auto add = [&] (const char* t, float x, float y) { return p.add (t, x, y)->id; };
        auto con = [&] (int a, int ap, int b, int bp) { p.connect (a, ap, b, bp); };
        auto setp = [&] (int id, int param, float v) { if (auto* n = p.find (id)) n->node->setParam (param, v); };
        switch (index)
        {
            case 1:
            {
                const int in = add ("audio_in", 80, 200), out = add ("audio_out", 600, 200);
                con (in, 0, out, 0);
                p.settings.voices = 1;
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            case 2:
            {
                const int so = add ("spectral_osc", 80, 60), wt = add ("wavetable", 80, 330), lfo = add ("lfo", -160, 60);
                const int bl = add ("blend", 330, 200), lad = add ("ladder", 520, 200), env = add ("adsr", 330, 420);
                const int vca = add ("vca", 720, 200), ch = add ("chorus", 900, 200), rv = add ("reverb", 1080, 200), out = add ("audio_out", 1280, 200);
                setp (so, 5, -3.0f); setp (so, 11, 0.6f); setp (so, 10, 0.07f);
                setp (lfo, 4, 0.15f); setp (lfo, 8, 600.0f / 600.0f);
                setp (wt, 4, 2); setp (wt, 8, 5); setp (wt, 9, 0.3f);
                setp (lad, 0, 88); setp (lad, 1, 0.25f);
                setp (env, 0, 900); setp (env, 3, 2500); setp (env, 2, 0.8f);
                setp (rv, 2, 6.0f); setp (rv, 5, 0.4f);
                const int sc = add ("map", -160, 260);
                setp (sc, 0, 0.6f); setp (sc, 1, 0.5f);
                con (lfo, 0, sc, 0); con (sc, 0, wt, 3);
                const int cut = add ("map", -160, 160); setp (cut, 0, 200.0f); setp (cut, 1, 260.0f);
                con (lfo, 0, cut, 0); con (cut, 0, so, 5);
                con (so, 0, bl, 0); con (wt, 0, bl, 1); con (bl, 0, lad, 0); con (lad, 0, vca, 0); con (env, 0, vca, 1);
                con (vca, 0, ch, 0); con (ch, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 3:
            {
                const int in = add ("audio_in", 40, 200), gr = add ("granular", 260, 160), dl = add ("delay", 520, 160);
                const int rv = add ("reverb", 720, 160), lim = add ("limiter", 920, 160), out = add ("audio_out", 1100, 160);
                const int drift = add ("smooth_random", 40, 380);
                setp (gr, 4, 35); setp (gr, 3, 140); setp (gr, 6, 0.15f); setp (gr, 12, 0.7f); setp (gr, 8, 0.3f);
                setp (drift, 0, 0.2f); setp (drift, 1, 0.3f);
                con (in, 0, gr, 0); con (drift, 0, gr, 2); con (gr, 0, dl, 0); con (dl, 0, rv, 0); con (rv, 0, lim, 0); con (lim, 0, out, 0);
                p.settings.voices = 1;
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            case 4:
            {
                const int pd = add ("phase_dist", 80, 140), env = add ("adsr", 80, 400), fenv = add ("ad", -150, 260);
                const int lad = add ("ladder", 340, 140), vca = add ("vca", 560, 140), dist = add ("distortion", 760, 140), out = add ("audio_out", 960, 140);
                setp (pd, 4, 0); setp (pd, 5, 5); setp (pd, 0, -12);
                setp (fenv, 1, 280); setp (lad, 0, 70); setp (lad, 1, 0.45f);
                setp (env, 2, 0.9f); setp (env, 3, 80);
                setp (dist, 1, 6); setp (dist, 4, 0.5f);
                const int scale = add ("map", 100, -60); setp (scale, 0, 0.9f);
                con (fenv, 0, scale, 0); con (scale, 0, pd, 3);
                con (pd, 0, lad, 0); con (lad, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, dist, 0); con (dist, 0, out, 0);
                setp (out, 0, -5.0f);
                p.settings.voices = 1; p.settings.mode = sg::VoiceMode::Legato; p.settings.glideMs = sg::kMaxGlideMs;
                break;
            }
            case 5:
            {
                const int ad = add ("additive", 80, 140), lfo = add ("lfo", -160, 140), env = add ("adsr", 80, 460);
                const int vca = add ("vca", 360, 160), lsl = add ("eq3", 540, 160), dl = add ("delay", 720, 160), rv = add ("reverb", 900, 160), out = add ("audio_out", 1080, 160);
                setp (lfo, 4, 0.25f); setp (lfo, 5, 1);
                setp (env, 0, 20); setp (env, 3, 900);
                con (lfo, 0, ad, 3); con (ad, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, lsl, 0); con (lsl, 0, dl, 0); con (dl, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 6:
            {
                const int mod = add ("fm_op", 60, 120), car = add ("fm_op", 300, 120), fb = add ("feedback", 300, -80);
                const int env = add ("adsr", 60, 380), menv = add ("ad", -170, 120), vca = add ("vca", 540, 140), out = add ("audio_out", 760, 140);
                const int rev = add ("reverb", 640, 300);
                setp (mod, 4, 2.0f); setp (car, 5, 2.5f); setp (fb, 1, 0.25f);
                setp (menv, 1, 600);
                const int mvca = add ("vca", 200, -60);
                con (mod, 0, mvca, 0); con (menv, 0, mvca, 1); con (mvca, 0, car, 1);
                con (car, 0, fb, 0); con (fb, 0, mod, 1);
                con (car, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, rev, 0); con (rev, 0, out, 0);
                setp (car, 2, 0.5f); setp (out, 0, -9.0f);
                break;
            }
            case 7:
            {
                const int wt = add ("wavetable", 80, 140), ss = add ("supersaw", 80, 420), mx = add ("mixer4", 340, 200);
                const int svf = add ("svf", 520, 200), env = add ("adsr", 340, 440), vca = add ("vca", 720, 200);
                const int dl = add ("delay", 900, 200), out = add ("audio_out", 1100, 200);
                setp (wt, 8, 7); setp (wt, 9, 0.35f); setp (wt, 4, 4); setp (wt, 5, 0.4f);
                setp (svf, 0, 100); setp (svf, 1, 0.3f);
                setp (mx, 0, -6); setp (mx, 1, -9);
                con (wt, 0, mx, 0); con (ss, 0, mx, 1); con (mx, 0, svf, 0); con (svf, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, dl, 0); con (dl, 0, out, 0);
                setp (out, 0, -6.0f);
                p.settings.voices = 8; p.settings.glideMs = 0;
                break;
            }
            case 8:
            {
                const int m = add ("modal", 80, 160), dl = add ("delay", 340, 160), rv = add ("reverb", 560, 160), out = add ("audio_out", 760, 160);
                setp (m, 3, 6); setp (m, 5, 1.8f); setp (m, 11, 0.75f); setp (dl, 9, 0.18f); setp (rv, 5, 0.28f);
                con (m, 0, dl, 0); con (dl, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 9:
            {
                const int rs = add ("resynth_x", 80, 160), lfo = add ("lfo", -160, 160), sf = add ("spectral_filter", 340, 160), env = add ("adsr", 340, 420);
                const int vca = add ("vca", 560, 160), ch = add ("chorus", 740, 160), rv = add ("reverb", 920, 160), out = add ("audio_out", 1100, 160);
                setp (rs, 6, 1); setp (rs, 5, 0.5f); setp (lfo, 4, 0.1f); setp (lfo, 8, 0.3f);
                setp (sf, 0, 0); setp (sf, 1, 110); setp (sf, 5, 2); setp (sf, 6, 60); setp (sf, 7, 9); setp (sf, 8, 0.08f); setp (out, 0, -8.0f);
                setp (env, 0, 600); setp (env, 3, 2200);
                setp (rv, 2, 5.0f); setp (rv, 5, 0.4f);
                con (lfo, 0, rs, 2); con (rs, 0, sf, 0); con (sf, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, ch, 0); con (ch, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 10:
            {
                const int fm = add ("fm3", 80, 160), ms = add ("mseg", -160, 160), env = add ("adsr", 80, 460);
                const int vca = add ("vca", 340, 160), dl = add ("delay", 520, 160), rv = add ("reverb", 700, 160), out = add ("audio_out", 880, 160);
                setp (fm, 4, 0); setp (fm, 11, 3.5f); setp (fm, 15, 7.0f); setp (fm, 16, 0.15f);
                setp (ms, 2, 900); setp (ms, 4, 0); setp (ms, 14, 0);
                setp (env, 1, 2200); setp (env, 2, 0.0f); setp (env, 3, 1500);
                setp (rv, 5, 0.35f); setp (out, 0, -3.0f);
                con (ms, 0, fm, 2); con (fm, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, dl, 0); con (dl, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 11:
            {
                const int sm = add ("sampler", 80, 160), eq = add ("eq3", 340, 160), ch = add ("chorus", 520, 160), rv = add ("reverb", 700, 160), out = add ("audio_out", 880, 160);
                setp (ch, 3, 0.3f); setp (rv, 5, 0.22f);
                con (sm, 0, eq, 0); con (eq, 0, ch, 0); con (ch, 0, rv, 0); con (rv, 0, out, 0);
                break;
            }
            case 12:
            {
                const int osc = add ("supersaw", 80, 160), lfo = add ("lfo", -160, 300), sc = add ("map", 60, 420), lad = add ("ladder", 340, 160);
                const int env = add ("adsr", 340, 420), vca = add ("vca", 560, 160), dist = add ("distortion", 740, 160), out = add ("audio_out", 920, 160);
                setp (lfo, 1, 1); setp (lfo, 7, 3); setp (lfo, 2, 2); setp (lad, 0, 60); setp (lad, 1, 0.55f);
                setp (sc, 0, 40.0f); setp (sc, 1, 0.0f); setp (dist, 4, 0.4f); setp (out, 0, -6.0f);
                if (auto* ln = p.find (lfo)) if (auto* h = dynamic_cast<sg::CurveHost*> (ln->node.get())) h->setCurve (0, sg::Curve::preset (sg::Curve::Bounce));
                con (lfo, 0, sc, 0); con (sc, 0, lad, 1); con (osc, 0, lad, 0); con (lad, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, dist, 0); con (dist, 0, out, 0);
                p.settings.voices = 6;
                break;
            }
            case 13:
            {
                const int seq = add ("sequencer", -200, 160), cm = add ("crossmod", 80, 160), lad = add ("ladder", 340, 160);
                const int env = add ("adsr", 340, 420), vca = add ("vca", 560, 160), dly = add ("delay", 740, 160), out = add ("audio_out", 960, 160);
                setp (seq, 0, 1); setp (seq, 12, 0); setp (seq, 10, 2); setp (seq, 11, 9);
                setp (cm, 3, 2); setp (cm, 4, 0); setp (cm, 7, 2); setp (cm, 8, 0.35f);
                setp (lad, 0, 82); setp (lad, 1, 0.72f);
                setp (env, 0, 1); setp (env, 1, 260); setp (env, 2, 0.35f);
                setp (out, 0, 0.0f);
                if (auto* sn = p.find (seq))
                    if (auto* sq = dynamic_cast<sg::SequencerNode*> (sn->node.get()))
                    {
                        sg::SeqPattern pat; pat.lengthBeats = 4.0f;
                        const int mel[16] = { 45, 45, 57, 45, 48, 45, 55, 57, 45, 52, 45, 60, 57, 45, 55, 43 };
                        const bool slides[16] = { 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1, 0 };
                        for (int i = 0; i < 16; ++i)
                        {
                            if (i == 5 || i == 13) continue;
                            sg::SeqNote nt; nt.start = (float) i * 0.25f; nt.len = slides[i] ? 0.3f : 0.2f; nt.pitch = mel[i];
                            nt.vel = (i % 4 == 0 || i == 11) ? 1.0f : 0.62f; nt.slide = slides[i]; nt.prob = (i == 9 || i == 15) ? 0.7f : 1.0f;
                            pat.notes.push_back (nt);
                        }
                        sq->setPattern (pat);
                    }
                con (cm, 0, lad, 0); con (lad, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, dly, 0); con (dly, 0, out, 0);
                p.settings.voices = 1; p.settings.mode = sg::VoiceMode::Legato; p.settings.glideMs = sg::kMaxGlideMs;
                break;
            }
            case 14:
            {
                const int seq = add ("sequencer", -200, 160), osc = add ("saw", 80, 160), rm = add ("ringmod", 300, 160), svf = add ("svf", 520, 160);
                const int env = add ("adsr", 520, 420), vca = add ("vca", 740, 160), rev = add ("reverb", 940, 160), out = add ("audio_out", 1140, 160);
                setp (seq, 0, 3); setp (seq, 12, 0); setp (seq, 1, 2);
                setp (env, 0, 2); setp (env, 1, 500); setp (env, 2, 0.0f); setp (env, 3, 600);
                setp (svf, 0, 100); setp (out, 0, -10.0f);
                if (auto* sn = p.find (seq))
                    if (auto* sq = dynamic_cast<sg::SequencerNode*> (sn->node.get()))
                    {
                        sg::SeqPattern pat; pat.lengthBeats = 2.0f;
                        for (int i = 0; i < 8; ++i)
                        {
                            sg::SeqNote nt; nt.start = (float) i * 0.25f; nt.len = 0.22f; nt.pitch = 60 + (i % 4) + (i >= 4 ? 12 : 0);
                            nt.vel = i % 2 ? 0.6f : 0.9f; nt.ratchet = i == 7 ? 2 : 1;
                            pat.notes.push_back (nt);
                        }
                        sq->setPattern (pat);
                    }
                con (osc, 0, rm, 0); con (rm, 0, svf, 0); con (svf, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, rev, 0); con (rev, 0, out, 0);
                p.settings.voices = 8;
                break;
            }
            case 15:
            {
                // Complex oscillator with timbre swept by an LFO, low-pass gate pings, drawn shaper, delay + reverb
                const int lfo = add ("lfo", -160, 360), co = add ("complex_osc", 80, 160), ws = add ("waveshaper", 340, 160);
                const int dl = add ("delay", 580, 160), rev = add ("reverb", 820, 160), out = add ("audio_out", 1060, 160);
                setp (co, 4, 0.3f); setp (co, 9, 1.5f); setp (co, 11, 0.35f); setp (co, 14, 0.35f); setp (co, 17, 380.0f); setp (co, 18, 0.25f);
                setp (lfo, 4, 0.15f); setp (lfo, 8, 0.25f);
                setp (ws, 0, 3.0f); setp (ws, 2, -6.0f);
                setp (out, 0, -9.0f);
                con (lfo, 0, co, 2); con (co, 0, ws, 0); con (ws, 0, dl, 0); con (dl, 0, rev, 0); con (rev, 0, out, 0);
                p.settings.voices = 8;
                break;
            }
            case 16:
            {
                // your own DSP: default Code node (osc + folder) through a trance gate and reverb; double-click the Code node to edit
                const int code = add ("script", 80, 160), tg = add ("trance_gate", 340, 160), rev = add ("reverb", 600, 160), out = add ("audio_out", 860, 160);
                setp (tg, 9, 0.0f); setp (out, 0, -6.0f);
                con (code, 0, tg, 0); con (tg, 0, rev, 0); con (rev, 0, out, 0);
                p.settings.voices = 8;
                break;
            }
            case 17:
            {
                // engine unison: every note plays 7 stacked voices, detuned and spread across the stereo field
                const int st = add ("voice_stack", -160, 160), osc = add ("saw", 80, 160), pan = add ("pan", 320, 160);
                const int svf = add ("svf", 560, 160), env = add ("adsr", 560, 420), vca = add ("vca", 800, 160);
                const int cho = add ("chorus", 1040, 160), out = add ("audio_out", 1280, 160);
                setp (st, 0, 7); setp (st, 1, 0.18f); setp (st, 2, 0.9f);
                setp (osc, 2, 0.35f); setp (svf, 0, 100.0f); setp (svf, 1, 0.25f); setp (vca, 0, 0.0f); setp (out, 0, -8.0f);
                con (st, 2, osc, 0); con (osc, 0, pan, 0); con (st, 3, pan, 1); con (pan, 0, svf, 0); con (svf, 0, vca, 0); con (env, 0, vca, 1);
                con (vca, 0, cho, 0); con (cho, 0, out, 0);
                p.settings.voices = 16;
                break;
            }
            case 18:
            {
                // MIDI effect: each key becomes a 3-note chord sent to the host (Patch > Mode > Note FX)
                const int st = add ("voice_stack", 80, 160), mo = add ("midi_out", 360, 160);
                setp (st, 0, 3); setp (st, 1, 3.5f);
                con (st, 2, mo, 0);
                p.settings.voices = 16;
                p.settings.gridMode = sg::GridMode::NoteFX;
                break;
            }
            case 19:
            {
                // a Macro (double-click to open) holding a filter + envelope voice, with its own ports
                const int osc = add ("supersaw", 80, 160), g = add ("group", 360, 160), rev = add ("reverb", 640, 160), out = add ("audio_out", 880, 160);
                auto* gn = p.find (g); gn->label = "Filter Voice";
                const int gin = add ("group_in", 0, 120), svf = add ("svf", 240, 120), env = add ("adsr", 240, 380), vca = add ("vca", 480, 120), gout = add ("group_out", 720, 120);
                for (int id : { gin, svf, env, vca, gout }) p.find (id)->parent = g;
                p.find (gin)->label = "Audio"; p.find (gout)->label = "Out";
                setp (svf, 0, 88.0f); setp (svf, 1, 0.45f); setp (vca, 0, 0.0f); setp (env, 3, 600.0f); setp (out, 0, -8.0f);
                p.refreshAllGroups();
                con (osc, 0, g, 0); con (g, 0, rev, 0); con (rev, 0, out, 0);
                con (gin, 0, svf, 0); con (svf, 0, vca, 0); con (env, 0, vca, 1); con (vca, 0, gout, 0);
                p.settings.voices = 8;
                break;
            }
            case 21:
            {
                // two bodies, coupled: a struck bell-metal bar feeding a large plate, through a reverb
                const int rs = add ("resonator", 120, 160), rev = add ("reverb", 420, 160), out = add ("audio_out", 680, 160);
                con (rs, 0, rev, 0); con (rev, 0, out, 0);
                if (auto* n = p.find (rs))
                {
                    using namespace sg::reso;
                    auto* nd = n->node.get();
                    nd->setParam (1, 0.75f);                     // hard mallet
                    nd->setParam (3, 0.25f); nd->setParam (5, 6000.0f);
                    nd->setParam (kA + Model, 3); nd->setParam (kA + Partials, 192); nd->setParam (kA + Decay, 4.5f); nd->setParam (kA + Damping, 0.35f);
                    nd->setParam (kA + Hit, 0.22f);
                    nd->setParam (kB + Model, 5); nd->setParam (kB + Partials, 512); nd->setParam (kB + Decay, 3.0f); nd->setParam (kB + Damping, 0.5f);
                    nd->setParam (kB + Tune, -12.0f);
                    nd->setParam (kStructure, 3); nd->setParam (kCoupling, 0.55f); nd->setParam (kMix, 0.4f); nd->setParam (kWidth, 0.7f);
                }
                if (auto* n = p.find (rev)) { n->node->setParam (5, 0.25f); }
                break;
            }
            case 20:
            {
                const int in = add ("audio_in", 80, 200), cho = add ("chorus", 320, 200), dl = add ("delay", 560, 200), rev = add ("reverb", 800, 200), out = add ("audio_out", 1040, 200);
                con (in, 0, cho, 0); con (cho, 0, dl, 0); con (dl, 0, rev, 0); con (rev, 0, out, 0);
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            case 22:
            case 23:
            {
                // a complete, playable voice: everything a keyboard player expects is already connected.
                // Note In feeds pitch / gate / velocity; PB bends (engine), MOD opens the filter; velocity -> level.
                const int ni = add ("note_in", -220, 200);
                const int osc = add ("saw", 80, 120), osc2 = add ("saw", 80, 360), mx = add ("mixer4", 320, 200);
                const int svf = add ("svf", 540, 200), fenv = add ("ad", 320, 460), env = add ("adsr", 760, 200), out = add ("audio_out", 1000, 200);
                const int wheel = add ("map", 320, -40), fmod = add ("map", 540, 460);
                if (auto* n = p.find (wheel)) n->label = "Mod Wheel > Cutoff";
                if (auto* n = p.find (fmod)) n->label = "Filter Env Amount";
                setp (osc, 1, -5.0f); setp (osc2, 1, 5.0f); setp (osc2, 3, 0.0f);   // slight detune, free-running 2nd osc
                setp (svf, 0, 76.0f); setp (svf, 1, 0.25f); setp (svf, 3, 0.5f);
                setp (wheel, 0, 36.0f);                                     // wheel opens the filter by 3 octaves
                setp (fmod, 0, 24.0f);
                setp (fenv, 1, 350.0f);
                setp (out, 0, -6.0f);
                con (osc, 0, mx, 0); con (osc2, 0, mx, 1); con (mx, 0, svf, 0);
                con (ni, 5, wheel, 0); con (wheel, 0, svf, 1);
                con (fenv, 0, fmod, 0); con (fmod, 0, svf, 1);
                con (svf, 0, env, 5); con (env, 2, out, 0);
                if (index == 23) { p.settings.voices = 1; p.settings.mode = sg::VoiceMode::Legato; p.settings.glideMs = sg::kMaxGlideMs; }
                break;
            }
            case 24:
            {
                // an effect skeleton: insert modules between In and the mixer; the Dry/Wet knob is already there
                const int in = add ("audio_in", 40, 200), fx = add ("distortion", 300, 120), mixr = add ("blend", 560, 200), out = add ("audio_out", 800, 200);
                if (auto* n = p.find (mixr)) n->label = "Dry / Wet";
                con (in, 0, fx, 0); con (in, 0, mixr, 0); con (fx, 0, mixr, 1); con (mixr, 0, out, 0);
                p.settings.voices = 1;
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            case 25:
            {
                const int code = add ("script", 80, 160), out = add ("audio_out", 420, 160);
                con (code, 0, out, 0);
                setp (out, 0, -6.0f);
                break;
            }
            case 26:
            {
                const int in = add ("audio_in", 40, 160), code = add ("script", 300, 160), out = add ("audio_out", 640, 160);
                if (auto* n = p.find (code)) { sg::ExtraData ex; ex.strings["source"] = codeEffectSource(); n->node->loadExtra (ex); }
                con (in, 0, code, 0); con (code, 0, out, 0);
                p.settings.voices = 1;
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            case 27:
            {
                const int in = add ("audio_in", 40, 160), code = add ("cpp_code", 300, 160), out = add ("audio_out", 640, 160);
                con (in, 0, code, 0); con (code, 0, out, 0);
                p.settings.voices = 1;
                p.settings.gridMode = sg::GridMode::AudioFX;
                break;
            }
            default:
            {
                sgio::addInitSynth (p);
                break;
            }
        }
        for (auto& n : p.nodes) n.node->snapSmoothing();
        compileNow();
    }
    needsArrange = true;
    ++patchVersion;
}

#if SG_EMBEDDED_PATCH
namespace
{
class ProductEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit ProductEditor (SpectraGridProcessor& processorRef)
        : juce::AudioProcessorEditor (processorRef), panel (processorRef), browser (processorRef)
    {
        setLookAndFeel (&productLookAndFeel);
        setOpaque (true);
        addAndMakeVisible (productBody);
        panel.hideModeButton = true;
        panel.productOnly = true;
        if (panel.isEmpty()) panel.autoBuild();
        panel.setEditMode (false);
        panel.onOpenModuleEditor = [this] (int id) { openModule (id); };
        productBody.addAndMakeVisible (panel);
        for (auto* b : { &browserBtn, &undoBtn, &redoBtn, &historyBtn }) productBody.addAndMakeVisible (*b);
        productBody.addChildComponent (browser);
        productBody.addChildComponent (history);
        productBody.addChildComponent (moduleRandom);
        moduleRandom.setTooltip ("Random module parameters; Shift-click for settings and locks");
        moduleRandom.onPress = [this] (bool menu)
        {
            if (overlayNode < 0 || ! overlay || ! overlay->isVisible()) return;
            const int id = overlayNode;
            auto done = [safe = juce::Component::SafePointer<ProductEditor> (this), id]
            {
                if (! safe) return;
                safe->panel.proc.finishUndoEdit();
                safe->panel.repaint();
                if (safe->overlay && safe->overlayNode == id) safe->overlay->repaint();
            };
            if (menu) sgui::showRandomMenu (panel.proc, id, &moduleRandom, done);
            else if (sgui::randomizeModuleParams (panel.proc, id)) done();
        };
        browser.onClose = [this] { showPage (0); };
        browser.onLoaded = [this] { panel.loadFromPatch(); refreshProductSize(); };
        history.close.onClick = [this] { showPage (0); };
        history.onRestore = [this] (int steps) { if (history.version == panel.proc.getHistoryVersion()) navigate (steps); };
        browserBtn.onClick = [this] { showPage (page == 1 ? 0 : 1); };
        historyBtn.onClick = [this] { showPage (page == 2 ? 0 : 2); };
        undoBtn.onClick = [this] { navigate (-1); };
        redoBtn.onClick = [this] { navigate (1); };
       #if JucePlugin_IsSynth
        voicesLabel.setText ("Number of voices", juce::dontSendNotification);
        voicesLabel.setColour (juce::Label::textColourId, juce::Colours::white);
        productBody.addAndMakeVisible (voicesLabel);
        for (int i = 1; i <= sg::kMaxVoices; ++i) voicesBox.addItem (juce::String (i), i);
        voicesBox.setTooltip ("Maximum instrument polyphony; CPU guard and mono/legato mode still apply");
        productBody.addAndMakeVisible (voicesBox);
        refreshVoices();
        voicesBox.onChange = [this]
        {
            const int count = voicesBox.getSelectedId();
            if (count < 1 || count > sg::kMaxVoices) return;
            {
                const juce::ScopedLock lock (panel.proc.patchLock);
                if (panel.proc.patch.settings.voices == count) return;
                panel.proc.pushUndo ("Number of voices");
                panel.proc.patch.settings.voices = count;
                panel.proc.finishUndoEdit();
            }
            panel.proc.requestCompile();
        };
        activeLabel.setTooltip ("Held voices, matching the Keybed indicator; release tails are excluded");
        productBody.addAndMakeVisible (activeLabel);
       #endif
        masterLabel.setText ("Master Volume", juce::dontSendNotification);
        masterLabel.setJustificationType (juce::Justification::centredRight);
        productBody.addAndMakeVisible (masterLabel);
        masterSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        masterSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        masterSlider.setBufferedToImage (false);
        masterSlider.setTextValueSuffix (" dB");
        masterSlider.setColour (juce::Slider::rotarySliderFillColourId, sgui::col::accent);
        masterSlider.setPopupDisplayEnabled (true, true, this);
        masterSlider.setTooltip ("Master Volume (dB)");
        masterSlider.onValueChange = [this] { refreshMasterValue(); };
        masterSlider.setDoubleClickReturnValue (true, 0.0);
        productBody.addAndMakeVisible (masterSlider);
        masterAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (panel.proc.apvts, "master", masterSlider);
        refreshMasterValue();
        refreshVoices();
        startTimerHz (30);
        setResizable (true, true);
        refreshProductSize();
        // Exported editors use JUCE native component painting; no competing GL surface.
    }

    ~ProductEditor() override
    {
        stopTimer();

        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (sgui::col::panel);
    }

    void resized() override
    {
        if (logicalSize.w <= 0 || logicalSize.h <= 0 || getWidth() <= 0 || getHeight() <= 0) return;
        const auto scale = (float) sgui::productlayout::fitScale (logicalSize, { getWidth(), getHeight() });
        productBody.setBounds (0, 0, logicalSize.w, logicalSize.h);
        productBody.setTransform (juce::AffineTransform::scale (scale).translated (
            (getWidth() - logicalSize.w * scale) * 0.5f, (getHeight() - logicalSize.h * scale) * 0.5f));
        auto content = productBody.getLocalBounds();
        auto toolbar = content.removeFromTop (sgui::productlayout::toolbarHeight).reduced (4);
        if (overlay && overlay->isVisible()) moduleRandom.setBounds (toolbar.removeFromRight (100).reduced (2));
        browserBtn.setBounds (toolbar.removeFromLeft (toolbar.getWidth() * 2 / 5).reduced (2));
        undoBtn.setBounds (toolbar.removeFromLeft (toolbar.getWidth() / 3).reduced (2));
        redoBtn.setBounds (toolbar.removeFromLeft (toolbar.getWidth() / 2).reduced (2));
        historyBtn.setBounds (toolbar.reduced (2));
        auto header = content.removeFromTop (sgui::productlayout::instrumentHeaderHeight).reduced (8, 4);
        const int knob = sgui::productlayout::masterKnobSize;
        auto volume = header.removeFromRight (190);
        masterSlider.setBounds (volume.removeFromRight (knob));
        masterLabel.setBounds (volume.reduced (4, 0));
       #if JucePlugin_IsSynth
        auto voiceRow = header.withSizeKeepingCentre (header.getWidth(), 30);
        voicesLabel.setBounds (voiceRow.removeFromLeft (134));
        voicesBox.setBounds (voiceRow.removeFromLeft (66).reduced (2, 1));
        voiceRow.removeFromLeft (8);
        activeLabel.setBounds (voiceRow.removeFromLeft (130));
       #endif
        panel.setBounds (content);
        browser.setBounds (content);
        history.setBounds (content);
        if (overlay)
        {
            const float scale = juce::jlimit (0.1f, 1.0f, juce::jmin (content.getWidth() / 760.0f, content.getHeight() / 420.0f));
            overlay->setBounds (0, 0, juce::roundToInt (content.getWidth() / scale), juce::roundToInt (content.getHeight() / scale));
            overlay->setTransform (juce::AffineTransform::scale (scale).translated ((float) content.getX(), (float) content.getY()));
        }
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (page != 0 && key.isKeyCode (juce::KeyPress::escapeKey)) { showPage (0); return true; }
        if (! overlay || ! key.isKeyCode (juce::KeyPress::escapeKey)) return false;
        closeModule();
        return true;
    }

private:
    void refreshProductSize()
    {
        const auto next = sgui::productlayout::designSize (panel.model.w, panel.model.h,
                                                           panel.model.pages.size(), JucePlugin_IsSynth);
        if (next == logicalSize) return;
        logicalSize = next;
        double initial = 1.0;
        if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            initial = sgui::productlayout::fitScale (next,
                { juce::roundToInt (0.90 * display->userBounds.getWidth()),
                  juce::roundToInt (0.85 * display->userBounds.getHeight()) }, 1.0);
        const auto minimum = sgui::productlayout::scaledSize (next, std::min (0.6, initial));
        const auto maximum = sgui::productlayout::scaledSize (next, 4.0);
        if (auto* c = getConstrainer()) c->setFixedAspectRatio (double (next.w) / next.h);
        setResizeLimits (minimum.w, minimum.h, maximum.w, maximum.h);
        const auto size = sgui::productlayout::scaledSize (next, initial);
        setSize (size.w, size.h);
        resized();
    }

    void timerCallback() override
    {
        if (! isShowing()) return;
        refreshProductSize();
        refreshVoices();
        refreshMasterValue();
        const bool canUndo = panel.proc.canUndo(), canRedo = panel.proc.canRedo();
        if (undoBtn.isEnabled() != canUndo) undoBtn.setEnabled (canUndo);
        if (redoBtn.isEnabled() != canRedo) redoBtn.setEnabled (canRedo);
        if (page == 2) history.refresh (panel.proc);
    }
    void navigate (int steps)
    {
        if (overlay) closeModule();
        if (panel.proc.restoreHistory (steps)) { panel.loadFromPatch(); refreshProductSize(); browser.library.currentKey.clear(); }
        history.version = -1;
        if (page == 2) history.refresh (panel.proc);
    }
    void showPage (int next)
    {
        if (next == page && ! overlay) return;
        if (overlay) closeModule();
        page = next;
        panel.setVisible (page == 0);
        browser.setVisible (page == 1);
        history.setVisible (page == 2);
        if (page == 2) { panel.proc.finishUndoEdit(); history.refresh (panel.proc); history.toFront (false); }
        if (page == 1) { browser.refresh(); browser.toFront (false); }
    }
    int page = 0;
    juce::TextButton browserBtn { "Preset Browser" }, undoBtn { "Undo" }, redoBtn { "Redo" }, historyBtn { "History" };
    static void setLabelIfChanged (juce::Label& label, const juce::String& value)
    {
        if (label.getText() != value) label.setText (value, juce::dontSendNotification);
    }
    void refreshMasterValue()
    {
        const auto tip = "Master Volume: " + juce::String (masterSlider.getValue(), 1) + " dB";
        if (masterSlider.getTooltip() != tip) masterSlider.setTooltip (tip);
    }
    void refreshVoices()
    {
       #if JucePlugin_IsSynth
        {
            const juce::ScopedTryLock lock (panel.proc.patchLock);
            if (lock.isLocked())
                voicesBox.setSelectedId (juce::jlimit (1, sg::kMaxVoices, panel.proc.patch.settings.voices), juce::dontSendNotification);
        }
        refreshMasterValue();
        const int held = panel.proc.isPausedNow() ? 0 : panel.proc.engine.stats.heldVoices.load (std::memory_order_relaxed);
        setLabelIfChanged (activeLabel, "Active: " + juce::String (held) + " / " + juce::String (voicesBox.getSelectedId()));
       #endif
    }
    juce::Label voicesLabel;
    juce::ComboBox voicesBox;
    juce::Label activeLabel, masterLabel;
    juce::Slider masterSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> masterAttachment;

    void closeModule()
    {
        if (! overlay) return;
        overlay->setVisible (false);
        overlayNode = -1;
        moduleRandom.setVisible (false);
        panel.setVisible (true);
        resized();
        // Visibility changes already invalidate the exposed region.
        // The close button may still be executing its own callback.
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<ProductEditor> (this)]
        {
            if (safe && safe->overlay && ! safe->overlay->isVisible()) safe->overlay.reset();
        });
    }

    template <class Editor>
    bool showModule (int id)
    {
        auto view = std::make_unique<Editor> (panel.proc);
        if constexpr (std::is_same_v<Editor, sgui::PartialEditor>)
            view->setNode (id);
        else if (! view->open (id)) return false;
        view->onClose = [this] { closeModule(); };
        overlay = std::move (view);
        overlayNode = id;
        panel.setVisible (false);
        productBody.addChildComponent (*overlay);
        resized();
        overlay->setWantsKeyboardFocus (true);
        overlay->setVisible (true);
        moduleRandom.setVisible (true);
        resized();
        overlay->toFront (true);
        if (overlay->isShowing()) overlay->grabKeyboardFocus();
        return true;
    }

    void openModule (int id)
    {
        std::shared_ptr<sg::Node> node;
        {
            const juce::ScopedLock guard (panel.proc.patchLock);
            if (auto* entry = panel.proc.patch.find (id)) node = entry->node;
        }
        if (! node) return;
        const auto& ed = node->spec.editor;
        using namespace sgui;
        if (ed == "plugin")
            if (auto* host = dynamic_cast<sghost::HostedPluginNode*> (node.get()); host && host->isLoaded())
            { host->openEditorWindow(); return; }
        if (ed == "partials" && showModule<PartialEditor> (id)) return;
        if (ed == "chronoflow" && showModule<ChronoflowEditor> (id)) return;
        if (ed == "sequencer" && showModule<SequencerEditor> (id)) return;
        if (ed == "wavetable" && showModule<WavetableEditor> (id)) return;
        if (ed == "resonator" && showModule<ResonatorEditor> (id)) return;
        if (ed == "resynth" && showModule<ResynthEditor> (id)) return;
        if (ed == "resynthx" && showModule<ResynthXEditor> (id)) return;
        if (ed == "matrix10" && showModule<Matrix10Editor> (id)) return;
        if (MsegEditor::handles (node->spec) && showModule<MsegEditor> (id)) return;
        if (ModernEditor::handles (node->spec) && showModule<ModernEditor> (id)) return;
        if (OscEditor::handles (node->spec) && showModule<OscEditor> (id)) return;
        showModule<ModuleEditorOverlay> (id);
    }

    sgui::SGLookAndFeel productLookAndFeel;
    juce::TooltipWindow productTooltips { this, 350 };
    juce::Component productBody;
    sgui::productlayout::Size logicalSize { 0, 0 };
    sgui::PanelDesigner panel;
    sgui::PresetBrowser browser;
    sgui::HistoryView history;
    std::unique_ptr<juce::Component> overlay;
    int overlayNode = -1;
    sgui::RandomButton moduleRandom { "Random" };

};
}
#endif

juce::AudioProcessorEditor* SpectraGridProcessor::createEditor()
{
   #if SG_EMBEDDED_PATCH
    return new ProductEditor (*this);
   #else
    return new SpectraGridEditor (*this);
   #endif
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SpectraGridProcessor();
}

//==============================================================================
// v17 tuning
bool SpectraGridProcessor::loadTuningFile (const juce::File& f, bool keyboardMap, juce::String& err)
{
    const auto text = f.loadFileAsString().toStdString();
    sg::Tuning t;
    std::string e;
    const std::string scl = keyboardMap ? patch.settings.tuningScl : text, kbm = keyboardMap ? text : patch.settings.tuningKbm;
    if (! t.set (scl, kbm, e)) { err = juce::String (e); return false; }
    pushUndo ("tuning");
    {
        const juce::ScopedLock sl (patchLock);
        if (keyboardMap) patch.settings.tuningKbm = text; else patch.settings.tuningScl = text;
        patch.settings.tuningName = keyboardMap ? patch.settings.tuningName : f.getFileNameWithoutExtension().toStdString();
        ++patchVersion;
    }
    requestCompile();
    postNotice ("Tuning: " + juce::String (t.name()) + (keyboardMap ? "  (keyboard map " + f.getFileName() + ")" : juce::String()));
    return true;
}

void SpectraGridProcessor::resetTuning()
{
    pushUndo ("tuning");
    {
        const juce::ScopedLock sl (patchLock);
        patch.settings.tuningScl.clear(); patch.settings.tuningKbm.clear(); patch.settings.tuningName.clear();
        ++patchVersion;
    }
    requestCompile();
    postNotice ("Tuning: 12-TET");
}
