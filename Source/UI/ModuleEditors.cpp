#include "PanelBoundsPolicy.h"
#include "ModuleLayoutAudit.h"
#include <unordered_map>
// =============================================================================
//  Spectra Grid - module editors
// =============================================================================
#include <cstring>
#include <map>
#include "../Core/SGSysMem.h"
#include "ModuleEditors.h"
#include "ProductLayout.h"
#include "AudioToMidi.h"
#include "BuildSystem.h"
#include "../Core/SGModulesV44.h"
#include "../Core/SGModMatrix.h"
#include "../Core/SGParamText.h"
#include "UserPresetTrash.h"
#include "ModuleGraphs.h"
#include "ModuleDisplay.h"
#include "OscPreview.h"
#include "../Core/SGNodesExt.h"
#include "MelodyaEditor.h"
#include "../Core/SGSpectralNodes.h"
#include "../Core/SGGranular.h"
#include "../Plugin/JuceDspModules.h"
#include "../Core/SGResynthX.h"
#include "../Core/SGFXPro.h"
#include "../Core/SGSingleCycle.h"
#include "../Core/SGPitchImport.h"
#include "../Core/SGNeuralVoice.h"
#include "../Core/SGRandomize.h"
#include "../Core/SGCompressorCurve.h"
#include "../Core/SGSuppressor.h"
#include "../Core/SGStretch.h"
#include "../Core/SGLocalML.h"
#include <thread>
#include <mutex>
#include <atomic>
#include "../Core/SGProEQ.h"
#include "../Core/SGTransient.h"
#include "../Plugin/PatchIO.h"
#include <algorithm>
#include <array>
#include <juce_dsp/juce_dsp.h>

namespace sgui
{
//==============================================================================
// audio loading
bool isAudioFile (const juce::String& path)
{
    return juce::File (path).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3");
}

bool isNeuralModelFile (const juce::String& path) { return juce::File (path).hasFileExtension ("ognn"); }

bool isImageFile (const juce::String& path)
{
    return juce::File (path).hasFileExtension ("png;jpg;jpeg;gif;bmp");
}

bool imageToSpectrogram (const juce::Image& src, int& w, int& h, std::vector<float>& lum, std::vector<float>& pan)
{
    if (! src.isValid()) return false;
    // big pictures are scaled down first (the model keeps at most 1024 x 256 anyway)
    juce::Image img = src;
    if (img.getWidth() > 2048 || img.getHeight() > 1024)
        img = src.rescaled (juce::jmin (2048, src.getWidth()), juce::jmin (1024, src.getHeight()), juce::Graphics::mediumResamplingQuality);
    w = img.getWidth(); h = img.getHeight();
    lum.assign ((size_t) w * (size_t) h, 0.0f); pan.assign ((size_t) w * (size_t) h, 0.0f);
    const juce::Image::BitmapData bd (img, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const auto c = bd.getPixelColour (x, y);
            const float a = c.getFloatAlpha(), r = c.getFloatRed() * a, g = c.getFloatGreen() * a, b = c.getFloatBlue() * a;
            lum[(size_t) y * (size_t) w + (size_t) x] = juce::jlimit (0.0f, 1.0f, 0.299f * r + 0.587f * g + 0.114f * b);
            pan[(size_t) y * (size_t) w + (size_t) x] = juce::jlimit (-1.0f, 1.0f, (g - r) / juce::jmax (1.0e-3f, juce::jmax (r, g)));
        }
    return true;
}

bool loadIntoResynthX (SpectraGridProcessor& proc, int nodeId, const juce::File& f, bool slotB)
{
    std::shared_ptr<sg::Node> keep;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) keep = n->node;
    }
    auto* rx = dynamic_cast<sg::ResynthXNode*> (keep.get());
    if (rx == nullptr) return false;
    if (isImageFile (f.getFullPathName()))
    {
        int w = 0, h = 0; std::vector<float> lum, pan;
        if (! imageToSpectrogram (juce::ImageFileFormat::loadFrom (f), w, h, lum, pan)) return false;
        proc.pushUndo ("load image");
        if (slotB)
        {
            // B from an image: the same image model, used as the morph target
            auto m = sg::rx::fromImage (w, h, std::move (lum), std::move (pan), f.getFileNameWithoutExtension().toStdString());
            if (m == nullptr) return false;
            rx->loadModelB (std::shared_ptr<sg::rx::Model> (std::move (m)));
        }
        else rx->loadImage (w, h, std::move (lum), std::move (pan), f.getFileNameWithoutExtension().toStdString());
        return true;
    }
    auto a = loadAudioFile (f, 30.0);
    if (! a.ok) return false;
    proc.pushUndo (slotB ? "load B" : "load audio");
    if (slotB) rx->loadAudioB (std::move (a.l), a.sampleRate, a.name.toStdString(), std::move (a.r));
    else { rx->autoSetup.store (true); rx->loadAudio (std::move (a.l), a.sampleRate, a.name.toStdString(), std::move (a.r)); }   // v29.30 automatic setup on drop / load
    return true;
}

// v60: per-audio memory of the user's warp markers (keyed by the audio content, next to the analysis cache)
juce::File rememberedMarkerFile (const sg::SamplerNode& s)
{
    const auto* sd = s.uiSample();
    if (sd == nullptr || sd->length() < 64 || sg::SamplerNode::analysisCacheDir().empty()) return {};
    static std::map<uint64_t, uint64_t> hashes;           // sample id -> content hash (hashing an hour of audio takes ~0.2 s)
    auto it = hashes.find (sd->id);
    if (it == hashes.end())
        it = hashes.emplace (sd->id, sg::stretch::audioHash (sd->ch[0].data(), sd->ch[1].empty() ? sd->ch[0].data() : sd->ch[1].data(), sd->length(), sd->sampleRate)).first;
    return juce::File (juce::String (sg::SamplerNode::analysisCacheDir())).getChildFile (juce::String::toHexString ((juce::int64) it->second) + ".markers");
}


// v68 local learning: a warp marker the user adds / deletes becomes a (confidence-weighted) onset label; every 16 new
// corrections the model is fine-tuned on a background thread and deployed (next start) only if it passes the gate
static void learnFromMarker (const sg::SamplerNode& sm, float sourceNorm, bool added)
{
    const auto* d = sm.uiSample();
    if (d == nullptr || d->length() < 1024 || sg::ml::learn::storePath().empty()) return;
    std::vector<float> mono ((size_t) d->length());
    for (int i = 0; i < d->length(); ++i) mono[(size_t) i] = 0.5f * (d->ch[0][(size_t) i] + (d->ch[1].empty() ? d->ch[0][(size_t) i] : d->ch[1][(size_t) i]));
    // v29.23: the learning step (feature extraction over the whole sample) ran here, on the message thread under the
    // patch lock - adding a marker froze the editor for a moment (the playhead stopped). Now on a worker thread.
    static std::atomic<int> sinceTrain { 0 };
    static std::mutex learnLock;
    const double pos = (double) sourceNorm * (d->length() - 1), sr = d->sampleRate;
    std::thread ([mono = std::move (mono), pos, sr, added]
    {
        std::lock_guard<std::mutex> g (learnLock);
        sg::ml::learn::addCorrection (mono.data(), (int) mono.size(), pos, static_cast<float>(sr), added);
        if (++sinceTrain >= 16) { sinceTrain = 0; (void) sg::ml::learn::retrain(); }
    }).detach();
}

void rememberMarkers (const sg::SamplerNode& s)
{
    auto f = rememberedMarkerFile (s);
    if (f == juce::File()) return;
    juce::String txt;
    for (auto& m : s.uiWarpMarkers()) txt << juce::String (m.source, 7) << " " << juce::String (m.target, 7) << "\n";
    if (txt.isEmpty()) f.deleteFile(); else f.replaceWithText (txt);
}

LoadedAudio loadAudioFile (const juce::File& f, double maxSeconds)
{
    LoadedAudio a;
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return a;
    const int len = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * maxSeconds));
    if (len <= 0) return a;
    juce::AudioBuffer<float> buf (2, len);
    buf.clear();
    rd->read (&buf, 0, len, 0, true, true);
    a.l.assign (buf.getReadPointer (0), buf.getReadPointer (0) + len);
    const int rc = rd->numChannels > 1 ? 1 : 0;
    a.r.assign (buf.getReadPointer (rc), buf.getReadPointer (rc) + len);
    a.sampleRate = (float) rd->sampleRate;
    a.name = f.getFileNameWithoutExtension();
    // v60: tempo stored in the file (WAV ACID chunk / AIFF / Apple loops metadata) - used instead of detecting it
    for (auto key : { "acid tempo", "tempo", "BPM", "bpm", "IBPM" })
    {
        const double t = rd->metadataValues.getValue (key, "0").getDoubleValue();
        if (t >= 40.0 && t <= 320.0) { a.metaTempo = t; break; }
    }
    // v29.24: warp markers embedded by an Open Grid sampler render: WAV cue points labelled "OG Warp ..."
    {
        const auto& md = rd->metadataValues;
        const int nCue = md.getValue ("NumCuePoints", "0").getIntValue(), nLab = md.getValue ("NumCueLabels", "0").getIntValue();
        for (int i = 0; i < nCue; ++i)
        {
            const auto id = md.getValue ("Cue" + juce::String (i) + "Identifier", "");
            bool ours = false;
            for (int k = 0; k < nLab && ! ours; ++k)
                if (md.getValue ("CueLabel" + juce::String (k) + "Identifier", "") == id && md.getValue ("CueLabel" + juce::String (k) + "Text", "").startsWith ("OG Warp")) ours = true;
            const double off = md.getValue ("Cue" + juce::String (i) + "Offset", "-1").getDoubleValue();
            if (ours && off > 0 && off < (double) len) a.warpCues.push_back (off);
        }
        std::sort (a.warpCues.begin(), a.warpCues.end());
    }
    a.ok = true;
    return a;
}

bool nodeAcceptsAudio (SpectraGridProcessor& proc, int nodeId)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return false;
    const auto& e = n->node->spec.editor;
    if (e == "sampler" || e == "resynth" || e == "resynthx" || e == "sample" || e == "wavetable" || e == "convolver") return true;
    return nodeTakesCycle (n->node.get());                // v33: every oscillator with a drawn wave takes a dropped sample
}

bool nodeTakesCycle (sg::Node* node)
{
    return dynamic_cast<sg::SpectralOscNode*> (node) != nullptr || dynamic_cast<sg::AdditiveNode*> (node) != nullptr
        || dynamic_cast<sg::DrawnWaveTarget*> (node) != nullptr;
}

static juce::String& audioLoadInfo() { static juce::String s; return s; }
juce::String lastAudioLoadInfo() { return audioLoadInfo(); }

void cycleToPartials (const std::vector<float>& cycle, std::vector<float>& a, std::vector<float>& ph)
{
    a.assign ((size_t) sg::kMaxPartials + 1, 0.0f); ph.assign ((size_t) sg::kMaxPartials + 1, 0.0f);
    const int L = (int) cycle.size();
    if (L < 4) return;
    int M = 4096; while (M < L && M < 16384) M <<= 1;
    std::vector<std::complex<float>> b ((size_t) M);
    double mean = 0; for (float v : cycle) mean += v; mean /= (double) L;
    for (int i = 0; i < M; ++i)                                   // periodic linear interpolation (no staircase images)
    {
        const double x = (double) i * (double) L / (double) M;
        const int i0 = (int) x; const float f = (float) (x - i0);
        const float v = cycle[(size_t) (i0 % L)] + (cycle[(size_t) ((i0 + 1) % L)] - cycle[(size_t) (i0 % L)]) * f;
        b[(size_t) i] = { (float) (v - mean), 0.0f };
    }
    sg::FFT::get (M).perform (b.data(), false);
    const int top = std::min ({ sg::kMaxPartials, M / 2 - 1, std::max (1, L / 2 - 1) });
    float mx = 1.0e-9f;
    for (int k = 1; k <= top; ++k) { a[(size_t) k] = std::abs (b[(size_t) k]); mx = std::max (mx, a[(size_t) k]); }
    for (int k = 1; k <= top; ++k)
    {
        a[(size_t) k] /= mx; if (a[(size_t) k] < 1.0e-4f) a[(size_t) k] = 0.0f;
        float p = (std::arg (b[(size_t) k]) + (float) sg::kPi * 0.5f) / (float) sg::kTwoPi;
        ph[(size_t) k] = p - std::floor (p);
    }
}

std::vector<float> partialsToCycle (const std::vector<float>& a, const std::vector<float>& ph, int n, float& peak)
{
    std::vector<std::complex<float>> b ((size_t) n);
    const int top = std::min ({ sg::kMaxPartials, n / 2 - 1, (int) a.size() - 1, (int) ph.size() - 1 });
    for (int k = 1; k <= top; ++k)
    {
        if (a[(size_t) k] == 0.0f) continue;
        const auto c = std::polar (a[(size_t) k] * 0.5f, (float) sg::kTwoPi * ph[(size_t) k] - (float) sg::kPi * 0.5f);
        b[(size_t) k] = c; b[(size_t) (n - k)] = std::conj (c);
    }
    sg::FFT::get (n).perform (b.data(), true);
    std::vector<float> y ((size_t) n);
    peak = 1.0e-9f;
    for (int i = 0; i < n; ++i) { y[(size_t) i] = b[(size_t) i].real(); peak = std::max (peak, std::abs (y[(size_t) i])); }
    return y;
}

void applyCycleEdit (const std::vector<float>& seed, const std::vector<float>& drawn, float seedPeak, std::vector<float>& a, std::vector<float>& ph)
{
    const int M = (int) drawn.size();
    if (M < 8 || (int) seed.size() != M || (M & (M - 1)) != 0) { cycleToPartials (drawn, a, ph); return; }
    a.resize ((size_t) sg::kMaxPartials + 1, 0.0f); ph.resize ((size_t) sg::kMaxPartials + 1, 0.0f);
    std::vector<std::complex<float>> d ((size_t) M);
    for (int i = 0; i < M; ++i) d[(size_t) i] = { drawn[(size_t) i] - seed[(size_t) i], 0.0f };
    sg::FFT::get (M).perform (d.data(), false);
    const int top = std::min (sg::kMaxPartials, M / 2 - 1);
    const float half = 0.5f * (float) M;
    float mx = 0.0f;
    for (int k = 1; k <= top; ++k)
    {
        if (std::abs (d[(size_t) k]) < 1.0e-7f * half) { mx = std::max (mx, a[(size_t) k]); continue; }   // untouched: exact
        // the old partial in the drawing's units (peak-normalised cycle), plus what the stroke added
        const auto old = std::polar (a[(size_t) k] * half / seedPeak, (float) sg::kTwoPi * ph[(size_t) k] - (float) sg::kPi * 0.5f);
        const auto nw = old + d[(size_t) k];
        a[(size_t) k] = std::abs (nw) / half * seedPeak;
        if (a[(size_t) k] < 1.0e-6f) { a[(size_t) k] = 0.0f; continue; }
        float p = (std::arg (nw) + (float) sg::kPi * 0.5f) / (float) sg::kTwoPi;
        ph[(size_t) k] = p - std::floor (p);
        mx = std::max (mx, a[(size_t) k]);
    }
    for (int k = top + 1; k <= sg::kMaxPartials; ++k) mx = std::max (mx, a[(size_t) k]);
    if (mx > 1.0f) for (auto& v : a) v /= mx;                       // keep the 0..1 range of the partial editor
}

// v33: one cycle into an oscillator (same targets as drawing on its display). Call with the patch lock held.
bool applyCycleToNode (sg::PatchNode& n, const std::vector<float>& cycle)
{
    auto idx = [&n] (const char* nm) { for (int i = 0; i < n.node->numParams(); ++i) if (n.node->spec.params[(size_t) i].name == nm) return i; return -1; };
    if (auto* so = dynamic_cast<sg::SpectralOscNode*> (n.node.get()))
    {
        so->setDrawnCycle (cycle);
        if (int s = idx ("Source"); s >= 0) n.node->setParam (s, 1.0f);
        return true;
    }
    if (auto* ad = dynamic_cast<sg::AdditiveNode*> (n.node.get()))
    {
        std::vector<float> a, ph;
        cycleToPartials (cycle, a, ph);
        const int m = idx ("Morph A/B");
        ad->setPartials (ad->nearestFrame (m >= 0 ? n.node->p (m) : 0.0f), a, ph);
        return true;
    }
    if (auto* d = dynamic_cast<sg::DrawnWaveTarget*> (n.node.get()))
    {
        d->setDrawnCycle (cycle);
        if (int s = idx ("Wave Source"); s >= 0) n.node->setParam (s, 1.0f);
        return true;
    }
    return false;
}

// v43: sample -> wavetable import (pitch contour, frequency estimation, Serum / Vital / Phase Plant import modes)
int& lastWavetableImportMode() { static int m = 1; return m; }

float parseNoteOrHz (const juce::String& text)
{
    const auto t = text.trim();
    if (t.isEmpty()) return 0.0f;
    if (t.containsAnyOf ("0123456789") && ! t.containsAnyOf ("ABCDEFGabcdefg#")) return juce::jlimit (0.0f, 20000.0f, t.getFloatValue());
    static const int semis[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    const auto c = juce::CharacterFunctions::toUpperCase (t[0]);
    if (c < 'A' || c > 'G') return 0.0f;
    int note = semis[c - 'A'], i = 1;
    if (t[i] == '#') { ++note; ++i; } else if (t[i] == 'b') { --note; ++i; }
    const int octave = t.substring (i).getIntValue();
    const int midi = note + 12 * (octave + 1);
    return 440.0f * std::exp2 ((float) (midi - 69) / 12.0f);
}

void importIntoWavetable (SpectraGridProcessor& proc, int nodeId, const LoadedAudio& a, int mode, float rootHz)
{
    const int len = (int) a.l.size();
    std::vector<std::vector<float>> frames;
    juce::String info;
    double spanMs = 0.0;
    if (mode != 6)
    {
        std::vector<float> mono ((size_t) len);
        for (int i = 0; i < len; ++i) mono[(size_t) i] = 0.5f * (a.l[(size_t) i] + a.r[(size_t) i]);
        sg::pitchimport::Options o;
        o.mode = (sg::pitchimport::Mode) juce::jlimit (0, 3, mode - 1);
        o.rootHz = rootHz;
        auto r = sg::pitchimport::importFrames (mono, (float) a.sampleRate, o);
        if (r.pitched && ! r.frames.empty())
        {
            frames = std::move (r.frames);
            spanMs = (r.endSec - r.startSec) * 1000.0;
            info = a.name + ": " + juce::String (r.info) + " - Scan replays it at the original speed, at any pitch";
        }
        else info = a.name + ": no stable pitch found - imported as raw 2048-sample slices";
    }
    if (frames.empty())
    {
        if (len >= 2048) for (int s0 = 0; s0 + 2048 <= len && frames.size() < 256; s0 += std::max (2048, len / 256)) frames.emplace_back (a.l.begin() + s0, a.l.begin() + s0 + 2048);
        else { std::vector<float> fr (2048); for (int i = 0; i < 2048; ++i) fr[(size_t) i] = a.l[(size_t) (i * std::max (1, len) / 2048)]; frames.push_back (fr); }
        if (info.isEmpty()) info = a.name + ": " + juce::String ((int) frames.size()) + " raw slices";
    }
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* w = n ? dynamic_cast<sg::WavetableNode*> (n->node.get()) : nullptr;
        if (w == nullptr) return;
        w->setUserTable (frames, a.name.toStdString());
        w->setParam (4, (float) sg::builtinWaveBankNames().size());
        if (frames.size() > 1 && spanMs > 0.0 && w->numParams() > sg::WavetableNode::kScanTime)
        {
            w->setParam (sg::WavetableNode::kScan, 1.0f);                 // One Shot over the sound's own length
            w->setParam (sg::WavetableNode::kScanTime, (float) juce::jlimit (10.0, 60000.0, spanMs));
            w->setParam (sg::WavetableNode::kFade, 1.0f);
            w->setParam (5, 0.0f);
        }
    }
    audioLoadInfo() = info;
    ++proc.patchVersion;
}

bool loadFileIntoNode (SpectraGridProcessor& proc, int nodeId, const juce::File& f)
{
    if (isNeuralModelFile (f.getFullPathName()))
    {
        // v44: a Neural Voice model for the Pitch Shifter / Formant Shifter
        juce::MemoryBlock mb;
        if (! f.loadFileAsData (mb)) return false;
        std::vector<uint8_t> bytes ((const uint8_t*) mb.getData(), (const uint8_t*) mb.getData() + mb.getSize());
        std::string err;
        if (! sg::neural::load (bytes.data(), bytes.size(), err)) { audioLoadInfo() = f.getFileName() + ": " + juce::String (err); return false; }
        proc.pushUndo ("load neural model");
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n != nullptr && n->node->spec.id == "neural_net")
        {
            sg::ExtraData d; d.strings["nnModel"] = sg::neural::toBase64 (bytes);     // v45: the Neural Net module's Model mode
            n->node->loadExtra (d);
            n->node->setParam (sg::NeuralNetNode::pMode, 2.0f);
            ++proc.patchVersion;
            audioLoadInfo() = f.getFileName() + ": model loaded into Neural Net (" + juce::String ((int) (bytes.size() / 1024)) + " KB)";
            return true;
        }
        if (n == nullptr || (n->node->spec.id != "pitch_shifter" && n->node->spec.id != "formant_shifter")) return false;
        sg::ExtraData d;
        d.strings["neuralModel"] = sg::neural::toBase64 (bytes);
        d.strings["neuralModelName"] = f.getFileNameWithoutExtension().toStdString();
        n->node->loadExtra (d);
        for (int i = 0; i < n->node->numParams(); ++i)                // switch the module to its Neural Voice engine
        {
            const auto& nm = n->node->spec.params[(size_t) i].name;
            if ((nm == "Mode" && n->node->spec.id == "pitch_shifter") ) n->node->setParam (i, 2.0f);
            if (nm == "Engine" && n->node->spec.id == "formant_shifter") n->node->setParam (i, 1.0f);
        }
        ++proc.patchVersion;
        audioLoadInfo() = f.getFileName() + ": neural voice model loaded (" + juce::String ((int) (bytes.size() / 1024)) + " KB)";
        return true;
    }
    {
        bool isRx = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) isRx = dynamic_cast<sg::ResynthXNode*> (n->node.get()) != nullptr;
        }
        if (isRx) return loadIntoResynthX (proc, nodeId, f, juce::ModifierKeys::getCurrentModifiers().isShiftDown());
    }
    // up to 1 hour of audio when the RAM allows it (the sample + its warp / tempo analysis, ~2.4 MB per second), at least 60 s
    bool isSampler = false, isMelodya = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) {
            isSampler = dynamic_cast<sg::SamplerNode*> (n->node.get()) != nullptr;
            isMelodya = n->node->spec.id == "melodya";
        }
    }
    if (isMelodya) {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
        if (!reader) return false;
        const double rate=reader->sampleRate;
        const bool valid=sg::melodya::validLength(size_t(reader->lengthInSamples),rate);
        if (!valid || reader->lengthInSamples > rate*sg::ramAllowedSeconds(std::max(2.4e6,rate*40.),0.,600.)) {
            audioLoadInfo()=valid?"Insufficient memory for the entire clip.":"MELODYA supports up to 10 minutes at 8-384 kHz.";
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"MELODYA",audioLoadInfo());
            return false;
        }
    }
    auto a = loadAudioFile (f, isMelodya ? sg::melodya::maxSeconds : isSampler ? sg::ramAllowedSeconds (2.4e6, 60.0, 3600.0) : 60.0);   // other modules: 60 s as before
    if (! a.ok) return false;
    audioLoadInfo() = a.name + " loaded" + (a.l.size() > (size_t) (a.sampleRate * 61.0) ? " (" + juce::String ((double) a.l.size() / a.sampleRate / 60.0, 1) + " min)" : juce::String());
    proc.pushUndo ("load audio");
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return false;
    auto* node = n->node.get();
    if (auto* s = dynamic_cast<sg::SamplerNode*> (node))
    {
        s->setSample (a.l, a.r, a.sampleRate, a.name.toStdString());
        s->setMetaTempo (a.metaTempo);
        if (a.metaTempo > 0) audioLoadInfo() << "  -  tempo " << juce::String (a.metaTempo, 1) << " BPM from the file";
        else if (const double nt = sg::stretch::tempoFromName (a.name.toStdString()); nt > 0) audioLoadInfo() << "  -  tempo " << juce::String (nt, 1) << " BPM from the name";
        // v60: warp markers you placed on this same audio before (any patch, any file name) come back
        auto mk = rememberedMarkerFile (*s);
        if (mk.existsAsFile())
        {
            std::vector<sg::SamplerNode::WarpMarker> m;
            juce::StringArray lines; lines.addLines (mk.loadFileAsString());
            for (auto& ln : lines) { auto t = juce::StringArray::fromTokens (ln, " ", ""); if (t.size() == 2) m.push_back ({ t[0].getFloatValue(), t[1].getFloatValue() }); }
            if (! m.empty()) { s->setWarpMarkers (std::move (m)); audioLoadInfo() << "  -  your warp markers restored"; }
        }
        else if (! a.warpCues.empty())
        {   // v29.24: an Open Grid render carries its warp markers as cue points: they come back as markers
            std::vector<sg::SamplerNode::WarpMarker> m;
            const double last = (double) std::max<size_t> (2, a.l.size() - 1);
            for (double c : a.warpCues) m.push_back ({ (float) (c / last), (float) (c / last) });
            s->setWarpMarkers (std::move (m)); rememberMarkers (*s);
            audioLoadInfo() << "  -  " << juce::String ((int) a.warpCues.size()) << " warp markers from the file";
        }
        return true;
    }
    if (auto* r = dynamic_cast<sg::ResynthNode*> (node))
    {
        r->loadAudio (std::move (a.l), a.sampleRate, a.name.toStdString(), std::move (a.r));
        r->setParam (sg::ResynthNode::pMode, 2.0f);   // v29.30 automatic setup: dropped audio plays through the OG Model
        return true;
    }
    if (auto* cv = dynamic_cast<sgdsp::ConvolverNode*> (node)) { cv->setImpulse (a.l, a.r, a.sampleRate, a.name); return true; }
    if (auto* g = dynamic_cast<sg::GranularNode*> (node)) { g->setSample (a.l, a.r, a.sampleRate, a.name.toStdString()); g->setParam (0, 1.0f); return true; }
    if (auto* w = dynamic_cast<sg::WavetableNode*> (node))
    {
        const int len = (int) a.l.size();
        const bool rawTable = len >= 2048 && len % 2048 == 0 && len <= 2048 * 256;     // Serum-style wavetable files
        if (rawTable)
        {
            std::vector<std::vector<float>> frames;
            for (int s0 = 0; s0 + 2048 <= len && frames.size() < 256; s0 += 2048) frames.emplace_back (a.l.begin() + s0, a.l.begin() + s0 + 2048);
            w->setUserTable (frames, a.name.toStdString());
            w->setParam (4, (float) sg::builtinWaveBankNames().size());
            audioLoadInfo() = a.name + ": wavetable file, " + juce::String ((int) frames.size()) + " frames";
            return true;
        }
        // v43: choose how to import, like the drop zones of Serum / Vital and Phase Plant's root pitch
        auto shared = std::make_shared<LoadedAudio> (a);
        juce::PopupMenu m;
        m.addSectionHeader ("Import " + a.name + " as a wavetable");
        m.addItem (1, "Dynamic pitch - follows the pitch (best for most sounds)", true, lastWavetableImportMode() == 1);
        m.addItem (2, "Pitch average - one pitch (steady notes, one-shots)", true, lastWavetableImportMode() == 2);
        m.addItem (3, "Zero snap - raw waveform cycles, cut at zero crossings", true, lastWavetableImportMode() == 3);
        m.addItem (4, "Vocode - harmonic magnitudes only (smooth, formant-like)", true, lastWavetableImportMode() == 4);
        m.addItem (5, "Set the root note yourself...");
        m.addItem (6, "Raw 2048-sample slices (no pitch detection)");
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [&proc, nodeId, shared] (int r)
        {
            if (r == 0) return;
            if (r == 5)
            {
                askText (nullptr, "Root note", "Root of the sound - a note (A3, C#2) or a frequency in Hz:", "C3", [&proc, nodeId, shared] (const juce::String& t)
                {
                    const float hz = parseNoteOrHz (t);
                    if (hz > 0.0f) importIntoWavetable (proc, nodeId, *shared, 1, hz);
                }, false);
                return;
            }
            if (r <= 4) lastWavetableImportMode() = r;
            importIntoWavetable (proc, nodeId, *shared, r, 0.0f);
        });
        audioLoadInfo() = a.name + ": choose how to import it";
        return true;
    }
    if (nodeTakesCycle (node))
    {
        // v33 single-cycle resynthesis: pitch -> steadiest stretch -> harmonics averaged over several periods -> one clean cycle
        const int len = (int) a.l.size();
        std::vector<float> mono ((size_t) len);
        for (int i = 0; i < len; ++i) mono[(size_t) i] = 0.5f * (a.l[(size_t) i] + a.r[(size_t) i]);
        auto r = sg::cycle::extractSingleCycle (mono, (float) a.sampleRate, 2048);
        std::vector<float> cyc = r.cycle;
        if (! r.pitched || cyc.empty())
        {
            // unpitched (drums, noise): the loudest 2048-sample window, faded at the ends so it loops
            int best = 0; double be = -1;
            for (int s0 = 0; s0 + 2048 <= len; s0 += 512) { double e = 0; for (int i = 0; i < 2048; i += 4) e += (double) mono[(size_t) (s0 + i)] * mono[(size_t) (s0 + i)]; if (e > be) { be = e; best = s0; } }
            cyc.assign (2048, 0.0f); float pk = 1.0e-9f;
            for (int i = 0; i < 2048 && best + i < len; ++i) { const float wv = 0.5f - 0.5f * std::cos (sg::kTwoPi * (float) i / 2048.0f); cyc[(size_t) i] = mono[(size_t) (best + i)] * wv; pk = std::max (pk, std::abs (cyc[(size_t) i])); }
            for (auto& v : cyc) v *= 0.95f / pk;
            audioLoadInfo() = a.name + ": no stable pitch found, used the loudest window as the wave";
        }
        else audioLoadInfo() = a.name + ": single cycle resynthesised (" + juce::String (r.f0, 1) + " Hz, clarity " + juce::String (r.clarity, 2) + ")";
        const bool ok = applyCycleToNode (*n, cyc);
        if (ok) ++proc.patchVersion;
        return ok;
    }
    return false;
}

//==============================================================================
// Compact browser used from a module's full editor.
ModuleQuickBrowser::ModuleQuickBrowser (SpectraGridProcessor& p) : proc (p)
{
    list.setMultipleSelectionEnabled (true);                   // v29.27: Ctrl+A / Shift / Ctrl-click, then Delete
    addAndMakeVisible (list);
    list.setRowHeight (28);
    list.onZoomWheel = [this] (float d) { zoomText (d); };
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setOutlineThickness (0);
    addAndMakeVisible (nameBox);
    nameBox.setTextToShowWhenEmpty ("Preset name...", col::textDim);
    nameBox.setFont (uiFont (13.0f));
    nameBox.onReturnKey = [this] { saveCurrent(); };
    for (auto* b : { &saveButton, &loadButton, &deleteButton, &folderButton, &closeButton, (juce::TextButton*) &randomButton }) addAndMakeVisible (*b);
    randomButton.setTooltip ("Random settings for this module (Undo restores them). Right-click: amount, smart ranges, repeat seed, morph, lock parameters.");
    randomButton.onPress = [this] (bool menu)
    {
        if (menu) showRandomMenu (proc, contextNodeId, &randomButton, [this] { buildPreview(); repaint(); if (onApplied) onApplied(); });
        else randomizeModule();
    };
    saveButton.setTooltip ("Save the module's current settings under this name");
    loadButton.setTooltip ("Load the selected preset into the module (double-click a preset does the same)");
    deleteButton.setTooltip ("Delete the selected preset file");
    folderButton.setTooltip ("Show this module's preset folder");
    saveButton.onClick = [this] { saveCurrent(); };
    loadButton.onClick = [this] { applySelected(); };
    deleteButton.onClick = [this] { deleteSelected(); };
    folderButton.onClick = [this] { auto f = folder(); f.createDirectory(); f.startAsProcess(); };
    closeButton.onClick = [this] { close(); };
    setWantsKeyboardFocus (true);
    setVisible (false);
}

ModuleQuickBrowser::~ModuleQuickBrowser() = default;

juce::File ModuleQuickBrowser::presetRoot()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("ModulePresets");
}

juce::File ModuleQuickBrowser::folder() const { return presetRoot().getChildFile (juce::File::createLegalFileName (juce::String (typeId))); }

void ModuleQuickBrowser::close()
{
    setVisible (false);
    preview.reset();
    if (onClose) onClose();
}

void ModuleQuickBrowser::openFor (int nodeId)
{
    contextNodeId = nodeId;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr || n->node == nullptr) return;
        typeId = n->node->spec.id;
        moduleName = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
        cat = n->node->spec.cat;
    }
    loadButton.setColour (juce::TextButton::buttonColourId, categoryColour (cat).withAlpha (0.3f));
    nameBox.setText ({}, juce::dontSendNotification);
    rebuild();
    setVisible (true);
    toFront (true);
    nameBox.grabKeyboardFocus();
}

bool ModuleQuickBrowser::keyPressed (const juce::KeyPress& key)
{
    if (key.isKeyCode (juce::KeyPress::escapeKey)) { close(); return true; }
    if (key.isKeyCode (juce::KeyPress::returnKey) && ! nameBox.hasKeyboardFocus (true)) { applySelected(); return true; }
    if (! nameBox.hasKeyboardFocus (true))
    {
        const int kc = key.getKeyCode();
        if ((key.getModifiers().isCtrlDown() || key.getModifiers().isCommandDown()) && (kc == 'A' || kc == 'a'))
        {   // v29.27: select every saved preset (Default stays out, it cannot be deleted)
            juce::SparseSet<int> all;
            if (entries.size() > 1) all.addRange ({ 1, (int) entries.size() });
            list.setSelectedRows (all);
            return true;
        }
        if (key.isKeyCode (juce::KeyPress::deleteKey) || key.isKeyCode (juce::KeyPress::backspaceKey)) { deleteSelected(); return true; }
    }
    return false;
}

void ModuleQuickBrowser::rebuild (const juce::String& select)
{
    entries.clear();
    entries.push_back ({ "Default (init)", {}, true });
    // v38: presets in subfolders belong to that category
    const auto root = folder();
    auto files = root.findChildFiles (juce::File::findFiles, true, "*.ogmod");
    auto catOf = [root] (const juce::File& f) { return f.getParentDirectory() == root ? juce::String() : f.getParentDirectory().getFileName(); };
    std::sort (files.begin(), files.end(), [catOf] (const juce::File& a, const juce::File& b)
    {
        const auto ca = catOf (a), cb = catOf (b);
        if (ca != cb) return ca.compareNatural (cb) < 0;
        return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0;
    });
    for (auto& f : files) entries.push_back ({ f.getFileNameWithoutExtension(), f, false, catOf (f) });
    list.updateContent();
    int row = 0;
    if (select.isNotEmpty())
        for (int i = 0; i < (int) entries.size(); ++i) if (entries[(size_t) i].name == select) row = i;
    list.selectRow (row, false, true);
    buildPreview();
    repaint();
}

bool ModuleQuickBrowser::readPreset (const Entry& e, std::vector<std::pair<std::string, float>>& params, sg::ExtraData& extra) const
{
    params.clear(); extra = {}; lastSparse = false;
    if (e.factory) return true;
    auto xml = juce::XmlDocument::parse (e.file);
    if (xml == nullptr || ! xml->hasTagName ("ModulePreset")) return false;
    for (auto* pe : xml->getChildWithTagNameIterator ("P"))
        params.emplace_back (pe->getStringAttribute ("n").toStdString(), (float) pe->getDoubleAttribute ("v"));
    lastSparse = xml->getIntAttribute ("sparse", 0) != 0;               // v39: unlisted parameters are at their default
    for (auto* xe : xml->getChildWithTagNameIterator ("Extra"))
        extra.arrays[xe->getStringAttribute ("key").toStdString()] = sgio::base64ToFloats (xe->getStringAttribute ("data"));
    for (auto* xe : xml->getChildWithTagNameIterator ("ExtraS"))
        extra.strings[xe->getStringAttribute ("key").toStdString()] = xe->getStringAttribute ("value").toStdString();
    return true;
}

juce::String ModuleQuickBrowser::formatParam (int index, float v) const
{
    if (preview == nullptr || index < 0 || index >= preview->numParams()) return {};
    const auto& ps = preview->spec.params[(size_t) index];
    if (ps.isChoice())
    {
        const int c = juce::jlimit (0, (int) ps.choices.size() - 1, (int) std::lround (v));
        return juce::String (ps.choices[(size_t) c]);
    }
    juce::String unit (ps.unit);
    if (unit == "Hz" && std::abs (v) >= 1000.0f) return juce::String (v / 1000.0f, 2) + " kHz";
    if (ps.isInt) return juce::String ((int) std::lround (v)) + (unit.isNotEmpty() ? " " + unit : juce::String());
    return juce::String (v, std::abs (v) >= 100.0f ? 0 : 2) + (unit.isNotEmpty() ? " " + unit : juce::String());
}

void ModuleQuickBrowser::buildPreview()
{
    preview.reset(); previewWave.clear(); diffs.clear();
    const int row = list.getSelectedRow();
    if (row < 0 || row >= (int) entries.size() || typeId.empty()) return;
    std::vector<std::pair<std::string, float>> params; sg::ExtraData extra;
    if (! readPreset (entries[(size_t) row], params, extra)) { diffs.add ("This preset file could not be read."); return; }
    try { preview = sg::Registry::get().create (typeId); } catch (...) { preview.reset(); }
    if (preview == nullptr) return;
    for (auto& [nm, v] : params)
        for (int i = 0; i < preview->numParams(); ++i)
            if (preview->spec.params[(size_t) i].name == nm) { preview->setParam (i, v); break; }
    size_t total = 0; for (auto& [k, a] : extra.arrays) total += a.size();
    if (! extra.empty() && total < 400000) preview->loadExtra (extra);
    preview->prepare (48000.0f);
    preview->snapSmoothing();
    preview->collectGarbage();                                 // modules that rebuild tables on the message thread
    for (int i = 0; i < preview->numParams(); ++i)
    {
        const auto& ps = preview->spec.params[(size_t) i];
        if (std::abs (preview->p (i) - ps.defV) > 1.0e-4f * std::max (1.0f, std::abs (ps.maxV - ps.minV)))
            diffs.add (juce::String (ps.name) + ":  " + formatParam (i, preview->p (i)));
    }
    if (diffs.isEmpty()) diffs.add ("All controls at their default values.");
    if (! extra.empty()) diffs.add ("+ drawn / loaded data (curves, waves, tables)");

    // oscillators that have no graph of their own: render two cycles of the real output at C3 (130.8 Hz)
    const auto& gd = graphs::graphFor (preview->spec);
    const bool osc = cat == sg::Category::Osc || cat == sg::Category::Spectral;
    if (gd.kind == graphs::Kind::None && osc && ! preview->spec.outs.empty())
    {
        auto& n = *preview;
        sg::VoiceInfo vi; vi.active = vi.gate = true; vi.note = 48; vi.pitchStart = vi.pitchEnd = 48.0f; vi.velocity = 0.8f; vi.age = 1;
        sg::GlobalInfo gi; gi.sampleRate = 48000.0f; gi.bpm = 120.0;
        n.noteOn (0, vi);
        constexpr int B = 64;
        const int nIn = (int) n.spec.ins.size(), nOut = (int) n.spec.outs.size();
        std::vector<float> inBuf ((size_t) std::max (1, nIn) * 2 * B, 0.0f), outBuf ((size_t) nOut * 2 * B, 0.0f);
        std::vector<const float*> ip ((size_t) std::max (1, nIn) * 2);
        std::vector<float*> op ((size_t) nOut * 2);
        for (size_t i = 0; i < ip.size(); ++i) ip[i] = inBuf.data() + i * B;
        for (size_t i = 0; i < op.size(); ++i) op[i] = outBuf.data() + i * B;
        std::vector<float> y;
        const int N = 4800 + 734;                                // settle 0.1 s, then two cycles at 130.8 Hz
        for (int pos = 0; pos < N; pos += B)
        {
            for (int pi = 0; pi < nIn; ++pi)
            {
                const auto& ps = n.spec.ins[(size_t) pi];
                const float v = pi == 0 && ps.type == sg::SigType::Pitch ? 48.0f : ps.type == sg::SigType::Gate ? 1.0f
                              : ps.param >= 0 ? n.p (ps.param) : ps.defValue;
                std::fill (inBuf.begin() + (pi * 2) * B, inBuf.begin() + (pi * 2 + 2) * B, v);
            }
            sg::Ctx c; c.n = B; c.sr = 48000.0f; c.voice = 0; c.gi = &gi; c.vi = &vi; c.perVoice = true;
            n.beginBlock (gi);
            n.process (c, ip.data(), op.data());
            y.insert (y.end(), outBuf.begin(), outBuf.begin() + B);
        }
        if ((int) y.size() >= N) previewWave.assign (y.begin() + 4800, y.begin() + N);
        for (float& v : previewWave) if (! std::isfinite (v)) v = 0.0f;
    }
}

void ModuleQuickBrowser::applySelected()
{
    const int row = list.getSelectedRow();
    if (row < 0 || row >= (int) entries.size()) return;
    std::vector<std::pair<std::string, float>> params; sg::ExtraData extra;
    if (! readPreset (entries[(size_t) row], params, extra)) return;
    proc.pushUndo ("module preset");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (contextNodeId);
        if (n == nullptr || n->node == nullptr || n->node->spec.id != typeId) return;
        auto& node = *n->node;
        // v39: locked parameters (right-click > Lock in the editor) keep their value
        if (entries[(size_t) row].factory || lastSparse)
            for (int i = 0; i < node.numParams(); ++i) if (! n->isLocked (i)) node.setParam (i, node.spec.params[(size_t) i].defV);
        for (auto& [nm, v] : params)
            for (int i = 0; i < node.numParams(); ++i)
                if (node.spec.params[(size_t) i].name == nm) { if (! n->isLocked (i)) node.setParam (i, v); break; }
        if (! extra.empty() || typeId == "vocoder") node.loadExtra (extra);
        node.collectGarbage();
        ++proc.patchVersion;
    }
    if (onApplied) onApplied();
    repaint();
}

void ModuleQuickBrowser::saveCurrent()
{
    auto name = juce::File::createLegalFileName (nameBox.getText().trim());
    if (name.isEmpty())
    {
        const int row = list.getSelectedRow();
        name = row > 0 && row < (int) entries.size() ? entries[(size_t) row].name : juce::String ("Preset ") + juce::String ((int) entries.size());
    }
    juce::XmlElement xml ("ModulePreset");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (contextNodeId);
        if (n == nullptr || n->node == nullptr) return;
        xml.setAttribute ("type", juce::String (n->node->spec.id));
        xml.setAttribute ("module", juce::String (n->node->spec.name));
        xml.setAttribute ("sparse", 1);                                   // v39: only non-default values, exact and short
        for (int i = 0; i < n->node->numParams(); ++i)
        {
            const auto& ps = n->node->spec.params[(size_t) i];
            if (n->node->p (i) == ps.defV) continue;
            auto* pe = xml.createNewChildElement ("P");
            pe->setAttribute ("n", juce::String (ps.name));
            pe->setAttribute ("v", juce::String (sg::shortFloat (n->node->p (i))));
        }
        sg::ExtraData ex; n->node->saveExtra (ex);
        for (auto& [k, arr] : ex.arrays) { auto* xe = xml.createNewChildElement ("Extra"); xe->setAttribute ("key", juce::String (k)); xe->setAttribute ("data", sgio::floatsToBase64 (arr)); }
        for (auto& [k, v] : ex.strings) { auto* xe = xml.createNewChildElement ("ExtraS"); xe->setAttribute ("key", juce::String (k)); xe->setAttribute ("value", juce::String (v)); }
    }
    auto dir = folder(); dir.createDirectory();
    xml.writeTo (dir.getChildFile (name + ".ogmod"));
    nameBox.setText ({}, juce::dontSendNotification);
    rebuild (name);
}

void ModuleQuickBrowser::deleteSelected()
{
    // v29.27: every selected saved preset (Ctrl+A / Shift / Ctrl-click); "Default (init)" is the module's reset, not a file
    juce::Array<juce::File> files;
    for (int row = 0; row < (int) entries.size(); ++row)
        if (list.isRowSelected (row) && ! entries[(size_t) row].factory) files.add (entries[(size_t) row].file);
    if (files.isEmpty()) return;
    juce::Component::SafePointer<ModuleQuickBrowser> safe (this);
    trashUserItems (*this, files, [safe] { if (safe != nullptr) safe->rebuild(); });
}

int ModuleQuickBrowser::getNumRows() { return (int) entries.size(); }
void ModuleQuickBrowser::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
{
    const ScopedTextScale sts (textScale);
    if (row < 0 || row >= (int) entries.size()) return;
    const auto& e = entries[(size_t) row];
    const auto cc = categoryColour (cat);
    if (selected) drawBrowserSelection (g, w, h, cc);
    g.setColour (e.factory ? col::textDim : cc); g.fillEllipse (12.0f, (float) h * 0.5f - 3.5f, 7.0f, 7.0f);
    int right = w - 8;
    if (e.factory)
    {
        g.setFont (uiFont (9.5f, true));
        const int bw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), "FACTORY") + 12;
        auto chip = juce::Rectangle<float> ((float) (right - bw), (float) h * 0.5f - 8.0f, (float) bw, 16.0f);
        g.setColour (juce::Colour (0xff7bdcff).withAlpha (0.14f)); g.fillRoundedRectangle (chip, 8.0f);
        g.setColour (juce::Colour (0xff7bdcff)); g.drawText ("FACTORY", chip, juce::Justification::centred);
        right = (int) chip.getX() - 6;
    }
    if (e.category.isNotEmpty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        const int cw = juce::jmin (w / 3, juce::GlyphArrangement::getStringWidthInt (uiFont (11.0f), e.category) + 10);
        g.drawText (e.category, right - cw, 0, cw, h, juce::Justification::centredRight, true);
        right -= cw + 6;
    }
    g.setColour (selected ? col::text : (e.factory ? col::text.withAlpha (0.85f) : col::text)); g.setFont (uiFont (12.5f, selected));
    g.drawText (e.name, 26, 0, right - 26, h, juce::Justification::centredLeft, true);
}
void ModuleQuickBrowser::selectedRowsChanged (int)
{
    buildPreview();
    const int row = list.getSelectedRow();
    bool anyUser = false;
    for (int r = 0; r < (int) entries.size(); ++r) if (list.isRowSelected (r) && ! entries[(size_t) r].factory) anyUser = true;
    deleteButton.setEnabled (anyUser);
    juce::ignoreUnused (row);
    repaint();
}
// v38: double-click renames a saved preset (Default loads, as before); right-click = menu
void ModuleQuickBrowser::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (row >= 0 && row < (int) entries.size() && ! entries[(size_t) row].factory) renameRow (row);
    else applySelected();
}

void ModuleQuickBrowser::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) showRowMenu (row);
}

void ModuleQuickBrowser::renameRow (int row)
{
    if (row < 0 || row >= (int) entries.size() || entries[(size_t) row].factory) return;
    const auto e = entries[(size_t) row];
    juce::Component::SafePointer<ModuleQuickBrowser> safe (this);
    askText (this, "Rename preset", "New name for \"" + e.name + "\":", e.name, [safe, e] (const juce::String& nm)
    {
        if (safe == nullptr) return;
        if (! renameFile (e.file, nm)) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Rename preset", "A preset called \"" + nm + "\" already exists here."); return; }
        safe->rebuild (nm);
    });
}

void ModuleQuickBrowser::showRowMenu (int row)
{
    const bool user = row >= 0 && row < (int) entries.size() && ! entries[(size_t) row].factory;
    if (row >= 0 && ! list.isRowSelected (row)) list.selectRow (row);   // keep a multi-selection for Delete selected
    const auto root = folder();
    juce::StringArray cats;
    for (auto& d : root.findChildFiles (juce::File::findDirectories, false)) cats.add (d.getFileName());
    cats.sortNatural();
    juce::PopupMenu m, move;
    m.addItem (1, "Load", row >= 0);
    m.addItem (2, "Rename...", user);
    m.addItem (3, list.getNumSelectedRows() > 1 ? "Delete selected..." : "Delete...", user || list.getNumSelectedRows() > 1);
    move.addItem (100, "No category", user && entries[(size_t) row].category.isNotEmpty());
    for (int i = 0; i < cats.size(); ++i) move.addItem (200 + i, cats[i], user && cats[i] != entries[(size_t) row].category);
    move.addSeparator(); move.addItem (4, "New category...", user);
    m.addSubMenu ("Move to category", move, user);
    m.addSeparator();
    m.addItem (5, "New category (empty)...");
    juce::Component::SafePointer<ModuleQuickBrowser> safe (this);
    const Entry e = user ? entries[(size_t) row] : Entry {};
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, e, cats, root] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto moveTo = [safe, e, root] (const juce::String& cat)
        {
            const auto dir = cat.isEmpty() ? root : root.getChildFile (cat);
            dir.createDirectory();
            const auto target = dir.getChildFile (e.file.getFileName());
            if (! target.exists() && e.file.moveFileTo (target)) safe->rebuild (e.name);
        };
        if (r == 1) safe->applySelected();
        else if (r == 2) safe->renameRow (safe->list.getSelectedRow());
        else if (r == 3) safe->deleteSelected();
        else if (r == 4) askText (safe.getComponent(), "New category", "Name of the new category:", {}, [moveTo] (const juce::String& nm) { moveTo (nm); });
        else if (r == 5) askText (safe.getComponent(), "New category", "Name of the new category:", {}, [safe, root] (const juce::String& nm) { root.getChildFile (nm).createDirectory(); if (safe) safe->rebuild(); });
        else if (r == 100) moveTo ({});
        else if (r >= 200 && r - 200 < cats.size()) moveTo (cats[r - 200]);
    });
}

void ModuleQuickBrowser::drawVisual (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::bg); g.fillRoundedRectangle (r, 6.0f);
    g.setColour (col::outline); g.drawRoundedRectangle (r, 6.0f, 1.0f);
    if (preview == nullptr) return;
    const auto accent = categoryColour (cat);
    const auto& gd = graphs::graphFor (preview->spec);
    auto plot = r.reduced (10.0f, 8.0f);
    if (gd.kind != graphs::Kind::None)
    {
        graphs::draw (g, plot, *preview, gd, accent, -1);
        return;
    }
    if (! previewWave.empty())
    {
        float mx = 1.0e-6f; for (float v : previewWave) mx = std::max (mx, std::abs (v));
        g.setColour (col::grid); g.drawHorizontalLine ((int) plot.getCentreY(), plot.getX(), plot.getRight());
        juce::Path p;
        for (size_t i = 0; i < previewWave.size(); ++i)
        {
            const float x = plot.getX() + plot.getWidth() * (float) i / (float) (previewWave.size() - 1);
            const float y = plot.getCentreY() - previewWave[i] / mx * plot.getHeight() * 0.45f;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (accent); g.strokePath (p, juce::PathStrokeType (1.8f));
        return;
    }
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawText ("No graph for this module - the settings are listed below", plot, juce::Justification::centred);
}

void ModuleQuickBrowser::paint (juce::Graphics& g)
{
    const ScopedTextScale sts (textScale);
    const auto cc = categoryColour (cat);
    // 2026 card: deep surface, hairline border, category accent along the top
    auto card = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (card, 10.0f);
    g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (card.reduced (0.5f), 10.0f, 1.0f);
    g.setColour (cc.withAlpha (0.85f)); g.fillRoundedRectangle (card.getX() + 12.0f, card.getY(), card.getWidth() - 24.0f, 2.5f, 1.25f);
    auto head = getLocalBounds().reduced (16, 10).removeFromTop (26).withTrimmedRight (40);
    g.setColour (col::text); g.setFont (uiFont (16.0f, true));
    g.drawText ("Module Presets", head, juce::Justification::centredLeft);
    const int tw = juce::GlyphArrangement::getStringWidthInt (uiFont (16.0f, true), "Module Presets") + 12;
    g.setFont (uiFont (11.0f, true));
    const int mw = juce::jmin (head.getWidth() - tw, juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), moduleName) + 18);
    auto chip = juce::Rectangle<float> ((float) (head.getX() + tw), (float) head.getCentreY() - 9.0f, (float) juce::jmax (0, mw), 18.0f);
    g.setColour (cc.withAlpha (0.16f)); g.fillRoundedRectangle (chip, 9.0f);
    g.setColour (cc); g.drawText (moduleName, chip, juce::Justification::centred, true);
    // list card + its header
    {
        auto lc = list.getBounds().toFloat().expanded (1.0f).withTop ((float) list.getY() - 24.0f);
        g.setColour (col::panel); g.fillRoundedRectangle (lc, 7.0f);
        g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (lc.reduced (0.5f), 7.0f, 1.0f);
        g.setColour (juce::Colour (0xff9ba9b9)); g.setFont (uiFont (10.5f, true));
        g.drawText (juce::String::fromUTF8 ("PRESETS  \xc2\xb7  ") + juce::String ((int) entries.size()), lc.removeFromTop (24.0f).reduced (12.0f, 0.0f), juce::Justification::centredLeft);
    }
    auto right = getLocalBounds().reduced (12).withTrimmedTop (44).withTrimmedBottom (46);
    right.removeFromLeft ((int) ((float) getWidth() * 0.40f) + 12);
    {
        auto pc = right.toFloat();
        g.setColour (col::panel); g.fillRoundedRectangle (pc, 7.0f);
        g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (pc.reduced (0.5f), 7.0f, 1.0f);
    }
    right.reduce (10, 8);
    g.setColour (juce::Colour (0xff9ba9b9)); g.setFont (uiFont (10.5f, true));
    g.drawText ("PREVIEW", right.removeFromTop (16), juce::Justification::centredLeft);
    auto vis = right.removeFromTop (juce::jmin (160, right.getHeight() / 2)).toFloat();
    g.setColour (juce::Colour (0xff0b0e13)); g.fillRoundedRectangle (vis, 5.0f);
    drawVisual (g, vis.reduced (4.0f));
    right.removeFromTop (10);
    const int row = list.getSelectedRow();
    g.setColour (col::text); g.setFont (uiFont (13.5f, true));
    if (row >= 0 && row < (int) entries.size()) g.drawText (entries[(size_t) row].name, right.removeFromTop (20), juce::Justification::centredLeft, true);
    else { g.setColour (col::textDim); g.setFont (uiFont (12.0f)); g.drawText ("Select a preset to preview it", right.removeFromTop (20), juce::Justification::centredLeft, true); }
    right.removeFromTop (4);
    g.setColour (col::textDim); g.setFont (uiFont (11.5f));
    const int lineH = 16, cols = right.getWidth() > 300 ? 2 : 1;
    const int perCol = juce::jmax (1, right.getHeight() / lineH);
    for (int i = 0; i < diffs.size() && i < perCol * cols; ++i)
    {
        const int c = i / perCol, k = i % perCol;
        g.drawText (diffs[i], right.getX() + c * (right.getWidth() / cols), right.getY() + k * lineH, right.getWidth() / cols - 6, lineH,
                    juce::Justification::centredLeft, true);
    }
}

RandomState& randomStateFor (SpectraGridProcessor& proc, int nodeId)
{
    return proc.moduleRandomStates[nodeId];
}

bool randomizeModuleParams (SpectraGridProcessor& proc, int nodeId, bool newSeed)
{
    if (nodeId < 0) return false;
    auto& st = randomStateFor (proc, nodeId);
    proc.pushUndo ("random module settings");
    sg::NodeSpec spec; std::vector<float> cur; sg::ExtraData extra; sg::rnd::Options o;
    bool generator = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return false;
        spec = n->node->spec;
        if (st.locked.size() != spec.params.size())
        {
            st.locked.assign (spec.params.size(), uint8_t{0});
            for (size_t i = 0; i < spec.params.size(); ++i) st.locked[i] = sg::rnd::keepByDefault (spec.params[i]) ? 1 : 0;
        }
        if (newSeed || st.seed == 0) st.seed = (uint32_t) juce::Random::getSystemRandom().nextInt() | 1u;
        for (int i = 0; i < n->node->numParams(); ++i) cur.push_back (n->node->p (i));
        o.amount = st.amount; o.seed = st.seed; o.smart = st.smart; o.locked = st.locked;
        for (int p : n->lockedParams) if (p >= 0 && p < (int) o.locked.size()) o.locked[(size_t) p] = 1;   // v39: editor locks
        // v29.20: a sound source (audio out, no audio in) is loudness-checked after randomising
        bool audioIn = false; for (auto& in : spec.ins) audioIn |= in.type == sg::SigType::Audio && in.name != "PM";
        generator = ! spec.outs.empty() && spec.outs[0].type == sg::SigType::Audio && ! audioIn;
        if (generator) n->node->saveExtra (extra);
    }
    st.before = cur;
    st.after = sg::rnd::randomize (spec, cur, o);
    if (generator)
    {
        // v29.20: random settings that make a source much quieter (sources reported "very quiet") are re-rolled; the
        // closest to the old loudness is kept, and if it is still quieter the Level is raised to match (within its range)
        OscRenderer r;
        auto rms = [&] (const std::vector<float>& prm) -> double
        {
            std::vector<float> y;
            if (! r.render (spec.id, prm, extra, 60, 2400, 9600, y)) return -1.0;
            double e = 0; for (float v : y) e += (double) v * v;
            return std::sqrt (e / (double) std::max<size_t> (1, y.size()));
        };
        const double ref = rms (cur);
        if (ref > 1e-5)
        {
            double best = rms (st.after);
            auto bestP = st.after;
            for (int tries = 0; tries < 7 && best < 0.5 * ref; ++tries)
            {
                o.seed = o.seed * 1664525u + 1013904223u;
                auto cand = sg::rnd::randomize (spec, cur, o);
                const double l = rms (cand);
                if (l > best) { best = l; bestP = cand; }
            }
            st.after = bestP;
            st.seed = o.seed;
            if (best > 1e-6 && best < 0.7 * ref)
                for (int i = 0; i < (int) spec.params.size(); ++i)
                    if (spec.params[(size_t) i].name == "Level" && ! spec.params[(size_t) i].isChoice() && ! o.locked[(size_t) i])
                    {
                        const auto& ps = spec.params[(size_t) i];
                        st.after[(size_t) i] = juce::jlimit (ps.minV, ps.maxV, (float) (st.after[(size_t) i] * std::min (4.0, ref / best)));
                        break;
                    }
        }
    }
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr || n->node->numParams() != (int) st.after.size()) return false;
        for (int i = 0; i < (int) st.after.size(); ++i) if (! n->isLocked (i) && st.after[(size_t) i] != cur[(size_t) i]) n->node->setParam (i, st.after[(size_t) i]);
        // v29.25: on a sound source that can play a drawn cycle, Random also draws a brand-new oscillator shape
        if (generator && nodeTakesCycle (n->node.get()) && o.amount > 0.0f && std::any_of (o.locked.begin(), o.locked.end(), [] (uint8_t v) { return v == 0; }) && [&] { for (size_t i = 0; i < spec.params.size(); ++i) if (o.locked[i] && (spec.params[i].name == "Source" || spec.params[i].name == "Wave Source" || spec.params[i].name == "Morph A/B")) return false; return true; }())
        {
            uint32_t x = st.seed * 2654435761u + 0x9e3779b9u;
            auto rnd = [&x] { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return (float) (x >> 8) / 16777216.0f; };
            const int N = 2048;
            std::vector<float> cyc ((size_t) N, 0.0f);
            const int recipe = (int) (rnd() * 4.0f);
            const int H = 4 + (int) (rnd() * 60.0f);
            const float slope = 0.4f + rnd() * 1.6f;                       // spectral tilt (1/k^slope)
            const float oddBias = rnd();                                   // 0 = all harmonics .. 1 = odd only
            std::vector<float> amp ((size_t) H + 1), ph ((size_t) H + 1);
            for (int k = 1; k <= H; ++k)
            {
                float a = std::pow ((float) k, -slope) * (0.25f + 0.75f * rnd());
                if ((k % 2) == 0) a *= 1.0f - oddBias;
                if (rnd() < 0.15f) a *= 2.5f;                               // a few formant-like bumps
                amp[(size_t) k] = a; ph[(size_t) k] = rnd() * 6.2831853f;
            }
            for (int i = 0; i < N; ++i)
            {
                const float t = (float) i / (float) N;
                float v = 0.0f;
                for (int k = 1; k <= H; ++k) v += amp[(size_t) k] * std::sin (6.2831853f * (float) k * t + ph[(size_t) k]);
                cyc[(size_t) i] = v;
            }
            float pk = 1e-9f; for (float v : cyc) pk = std::max (pk, std::abs (v));
            for (auto& v : cyc) v /= pk;
            if (recipe == 1) { const float d = 1.0f + rnd() * 5.0f; for (auto& v : cyc) v = std::tanh (d * v) / std::tanh (d); }      // driven
            else if (recipe == 2) { const float f = 1.0f + rnd() * 2.5f; for (auto& v : cyc) v = std::sin (1.5707963f * f * v); }       // folded
            else if (recipe == 3)
            {   // stepped / segment shape blended with the harmonic one
                const int seg = 3 + (int) (rnd() * 13.0f); std::vector<float> lv ((size_t) seg); for (auto& l : lv) l = rnd() * 2.0f - 1.0f;
                const float mix = 0.3f + 0.5f * rnd();
                for (int i = 0; i < N; ++i) { const float u = (float) i / N * (float) seg; const int a = (int) u; const float fr = u - (float) a;
                    const float sv = lv[(size_t) a] + (lv[(size_t) ((a + 1) % seg)] - lv[(size_t) a]) * (0.5f - 0.5f * std::cos (3.1415926f * fr));
                    cyc[(size_t) i] = (1.0f - mix) * cyc[(size_t) i] + mix * sv; }
            }
            double mean = 0; for (float v : cyc) mean += v; mean /= N;
            pk = 1e-9f; for (auto& v : cyc) { v -= (float) mean; pk = std::max (pk, std::abs (v)); }
            for (auto& v : cyc) v /= pk;
            applyCycleToNode (*n, cyc);
        }
    }
    ++proc.patchVersion;
    proc.finishUndoEdit();
    return true;
}

bool morphRandom (SpectraGridProcessor& proc, int nodeId, float t)
{
    auto& st = randomStateFor (proc, nodeId);
    if (st.before.empty() || st.after.size() != st.before.size()) return false;
    proc.pushUndo ("random morph");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr || n->node->numParams() != (int) st.before.size()) return false;
        const auto v = sg::rnd::morph (n->node->spec, st.before, st.after, t);
        for (int i = 0; i < (int) v.size(); ++i) if (! n->isLocked (i) && (i >= (int) st.locked.size() || ! st.locked[(size_t) i])) n->node->setParam (i, v[(size_t) i]);
    }
    ++proc.patchVersion;
    proc.finishUndoEdit();
    return true;
}

void showRandomMenu (SpectraGridProcessor& proc, int nodeId, juce::Component* target, std::function<void()> onChange)
{
    if (nodeId < 0) return;
    auto& st = randomStateFor (proc, nodeId);
    std::vector<std::string> names;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return;
        for (auto& ps : n->node->spec.params) names.push_back (ps.name);
        if (st.locked.size() != names.size())
        {
            st.locked.assign (names.size(), uint8_t{0});
            for (size_t i = 0; i < names.size(); ++i) st.locked[i] = sg::rnd::keepByDefault (n->node->spec.params[i]) ? 1 : 0;
        }
    }
    juce::PopupMenu m, amt, lock, mor;
    m.addSectionHeader ("Random");
    m.addItem (1, "New random settings");
    m.addItem (2, "Repeat seed #" + juce::String ((int) (st.seed % 100000)) + " (same result again)", st.seed != 0);
    const int amounts[] = { 10, 25, 50, 75, 100 };
    for (int k = 0; k < 5; ++k) amt.addItem (10 + k, juce::String (amounts[k]) + " %", true, std::abs (st.amount * 100.0f - (float) amounts[k]) < 0.5f);
    m.addSubMenu ("Amount (" + juce::String (juce::roundToInt (st.amount * 100.0f)) + " %)", amt);
    m.addItem (3, "Smart ranges (musical, no screaming resonance)", true, st.smart);
    for (int k = 1; k <= 3; ++k) mor.addItem (20 + k, juce::String (k * 25) + " % of the way from before to random", ! st.before.empty());
    mor.addItem (24, "Back to before", ! st.before.empty());
    m.addSubMenu ("Morph", mor, ! st.before.empty());
    lock.addItem (40, "Lock all"); lock.addItem (41, "Unlock all"); lock.addSeparator();
    for (size_t i = 0; i < names.size() && i < 200; ++i) lock.addItem (100 + (int) i, juce::String (names[i]), true, st.locked[i] != 0);
    m.addSubMenu ("Lock parameters", lock);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target), [&proc, nodeId, onChange, safe = juce::Component::SafePointer<juce::Component> (target)] (int r)
    {
        if (! safe || r == 0) return;
        auto& s2 = randomStateFor (proc, nodeId);
        bool changed = false;
        if (r == 1) changed = randomizeModuleParams (proc, nodeId, true);
        else if (r == 2) changed = randomizeModuleParams (proc, nodeId, false);
        else if (r == 3) s2.smart = ! s2.smart;
        else if (r >= 10 && r < 15) { const int a[] = { 10, 25, 50, 75, 100 }; s2.amount = (float) a[r - 10] / 100.0f; }
        else if (r >= 21 && r <= 23) changed = morphRandom (proc, nodeId, (float) (r - 20) * 0.25f);
        else if (r == 24) changed = morphRandom (proc, nodeId, 0.0f);
        else if (r == 40) std::fill (s2.locked.begin(), s2.locked.end(), (uint8_t) 1);
        else if (r == 41) std::fill (s2.locked.begin(), s2.locked.end(), (uint8_t) 0);
        else if (r >= 100 && r - 100 < (int) s2.locked.size()) s2.locked[(size_t) (r - 100)] ^= 1;
        if (changed && onChange) onChange();
    });
}

void ModuleQuickBrowser::randomizeModule()
{
    if (! randomizeModuleParams (proc, contextNodeId)) return;
    buildPreview();
    repaint();
    if (onApplied) onApplied();
}

void ModuleQuickBrowser::resized()
{
    auto top = getLocalBounds().reduced (10).removeFromTop (34);
    closeButton.setBounds (top.removeFromRight (30).reduced (2));
    auto body = getLocalBounds().reduced (12).withTrimmedTop (44);
    auto footer = body.removeFromBottom (36);
    body.removeFromBottom (10);
    auto lb = body.removeFromLeft ((int) ((float) getWidth() * 0.40f));
    list.setBounds (lb.withTrimmedTop (24).reduced (1, 0).withTrimmedBottom (1));     // the card header sits above the list
    auto leftFoot = footer.removeFromLeft ((int) ((float) getWidth() * 0.40f));
    deleteButton.setBounds (leftFoot.removeFromLeft (70).reduced (1));
    leftFoot.removeFromLeft (4);
    folderButton.setBounds (leftFoot.removeFromLeft (70).reduced (1));
    leftFoot.removeFromLeft (4);
    randomButton.setBounds (leftFoot.removeFromLeft (76).reduced (1));
    footer.removeFromLeft (12);
    loadButton.setBounds (footer.removeFromRight (76).reduced (1));
    footer.removeFromRight (6);
    saveButton.setBounds (footer.removeFromRight (70).reduced (1));
    footer.removeFromRight (6);
    nameBox.setBounds (footer.reduced (1));
}

//==============================================================================
// CurveEditor
CurveEditor::CurveEditor()
{
    curve = sg::Curve::preset (sg::Curve::ADSR);
    setWantsKeyboardFocus (false);
}

int CurveEditor::hitPoint (juce::Point<float> p) const
{
    for (int i = (int) curve.pts.size() - 1; i >= 0; --i)
        if (toPx (curve.pts[(size_t) i].x, curve.pts[(size_t) i].y).getDistanceFrom (p) < 8.0f) return i;
    return -1;
}

int CurveEditor::hitHandle (juce::Point<float> p) const
{
    for (int i = 0; i + 1 < (int) curve.pts.size(); ++i)
    {
        const auto& a = curve.pts[(size_t) i]; const auto& b = curve.pts[(size_t) i + 1];
        if (b.x - a.x < 0.01f) continue;
        const float mx = (a.x + b.x) * 0.5f;
        if (toPx (mx, curve.eval (mx)).getDistanceFrom (p) < 7.0f) return i;
    }
    return -1;
}

void CurveEditor::paint (juce::Graphics& g)
{
    const auto a = area();
    g.setColour (col::bg); g.fillRoundedRectangle (a.expanded (6.0f), 6.0f);
    // grid
    for (int i = 0; i <= gridX; ++i)
    {
        const float x = a.getX() + a.getWidth() * (float) i / (float) gridX;
        g.setColour (i % 4 == 0 ? col::gridMajor.brighter (0.15f) : col::grid.brighter (0.1f));
        g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
    }
    for (int i = 0; i <= gridY; ++i)
    {
        const float y = a.getY() + a.getHeight() * (float) i / (float) gridY;
        g.setColour (i == gridY / 2 && bipolar ? col::outline.brighter (0.3f) : col::grid.brighter (0.1f));
        g.drawHorizontalLine ((int) y, a.getX(), a.getRight());
    }
    // loop region
    if (showLoop)
    {
        const float x0 = a.getX() + loopS * a.getWidth(), x1 = a.getX() + loopE * a.getWidth();
        g.setColour (col::accent2.withAlpha (0.08f)); g.fillRect (juce::Rectangle<float> (x0, a.getY(), x1 - x0, a.getHeight()));
        g.setColour (col::accent2);
        for (float x : { x0, x1 })
        {
            g.drawVerticalLine ((int) x, a.getY() - 10.0f, a.getBottom());
            juce::Path tri; tri.addTriangle (x - 6, a.getY() - 14, x + 6, a.getY() - 14, x, a.getY() - 4); g.fillPath (tri);
        }
        g.setFont (uiFont (10.0f, true));
        g.drawText ("LOOP", juce::Rectangle<float> (x0 + 4, a.getY() - 16, 40, 12), juce::Justification::centredLeft);
    }
    // curve path + fill
    juce::Path p, fill;
    const int N = std::max (64, (int) a.getWidth());
    for (int i = 0; i <= N; ++i)
    {
        const float x = (float) i / (float) N;
        const auto pt = toPx (x, curve.eval (x));
        if (i == 0) { p.startNewSubPath (pt); fill.startNewSubPath (a.getX(), bipolar ? a.getCentreY() : a.getBottom()); fill.lineTo (pt); }
        else { p.lineTo (pt); fill.lineTo (pt); }
    }
    fill.lineTo (a.getRight(), bipolar ? a.getCentreY() : a.getBottom()); fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (colour.withAlpha (0.35f), a.getX(), a.getY(), colour.withAlpha (0.02f), a.getX(), a.getBottom(), false));
    g.fillPath (fill);
    g.setColour (colour.withAlpha (0.25f)); g.strokePath (p, juce::PathStrokeType (6.0f));
    g.setColour (colour); g.strokePath (p, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // curve handles and points (a freehand drawing has too many to show: just the line)
    const bool dense = (int) curve.pts.size() > 40;
    for (int i = 0; i + 1 < (int) curve.pts.size() && ! dense; ++i)
    {
        const auto& s0 = curve.pts[(size_t) i]; const auto& s1 = curve.pts[(size_t) i + 1];
        if (s1.x - s0.x < 0.01f) continue;
        const float mx = (s0.x + s1.x) * 0.5f;
        const auto h = toPx (mx, curve.eval (mx));
        const bool hot = i == hoverHandle || i == dragHandle;
        juce::Path d; d.addPolygon (h, 4, hot ? 6.0f : 4.5f, juce::MathConstants<float>::pi * 0.25f);
        g.setColour (hot ? col::text : colour.withAlpha (0.7f)); g.strokePath (d, juce::PathStrokeType (1.4f));
    }
    // points
    for (int i = 0; i < (int) curve.pts.size() && ! dense; ++i)
    {
        const auto pt = toPx (curve.pts[(size_t) i].x, curve.pts[(size_t) i].y);
        const bool hot = i == hoverPoint || i == dragPoint;
        g.setColour (col::bg); g.fillEllipse (pt.x - 6, pt.y - 6, 12, 12);
        g.setColour (hot ? col::select : colour); g.drawEllipse (pt.x - 5, pt.y - 5, 10, 10, 2.0f);
        if (hot) { g.setColour (col::select.withAlpha (0.3f)); g.fillEllipse (pt.x - 10, pt.y - 10, 20, 20); }
    }
    // playhead
    if (playhead >= 0.0f)
    {
        const auto ph = toPx (playhead, curve.eval (playhead));
        g.setColour (col::text.withAlpha (0.35f)); g.drawVerticalLine ((int) ph.x, a.getY(), a.getBottom());
        g.setColour (col::text); g.fillEllipse (ph.x - 4, ph.y - 4, 8, 8);
    }
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText (xLabel, a.withTop (a.getBottom() + 2).withHeight (14), juce::Justification::centredRight);
    if (dragPoint >= 0)
    {
        const auto& pt = curve.pts[(size_t) dragPoint];
        g.setColour (col::text); g.setFont (monoFont (11.0f));
        g.drawText ("x " + juce::String (pt.x, 3) + "  y " + juce::String (bipolar ? pt.y * 2 - 1 : pt.y, 3), a.withHeight (14).translated (0, -16), juce::Justification::centredLeft);
    }
}

void CurveEditor::freehandTo (juce::Point<float> p)
{
    // replace the curve between the previous and the current mouse position with the stroke
    auto a = toVal (lastDraw), b = toVal (p);
    a.x = juce::jlimit (0.0f, 1.0f, a.x); b.x = juce::jlimit (0.0f, 1.0f, b.x);
    a.y = juce::jlimit (0.0f, 1.0f, a.y); b.y = juce::jlimit (0.0f, 1.0f, b.y);
    lastDraw = p;
    if (b.x < a.x) std::swap (a, b);
    constexpr float step = 1.0f / 128.0f;
    auto& pts = curve.pts;
    const float lo = a.x - step * 0.5f, hi = b.x + step * 0.5f;
    pts.erase (std::remove_if (pts.begin(), pts.end(), [&] (const sg::CurvePoint& q) { return q.x >= lo && q.x <= hi; }), pts.end());
    const int n = std::max (1, (int) std::ceil ((b.x - a.x) / step));
    for (int i = 0; i <= n; ++i)
    {
        const float t = (float) i / (float) n;
        pts.push_back ({ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, 0.0f });
    }
    // keep the ends of the curve
    const bool hasStart = std::any_of (pts.begin(), pts.end(), [] (const sg::CurvePoint& q) { return q.x <= 0.0f; });
    const bool hasEnd = std::any_of (pts.begin(), pts.end(), [] (const sg::CurvePoint& q) { return q.x >= 1.0f; });
    if (! hasStart) pts.push_back ({ 0.0f, curve.eval (0.0f), 0.0f });
    if (! hasEnd) pts.push_back ({ 1.0f, curve.eval (1.0f), 0.0f });
    curve.sanitize();
}

void CurveEditor::smoothDrawing()
{
    // resample to 64 points with a short moving average (tames a shaky freehand line)
    sg::Curve c = curve;
    std::vector<float> y (65);
    for (int i = 0; i <= 64; ++i) y[(size_t) i] = c.eval ((float) i / 64.0f);
    curve.pts.clear();
    for (int i = 0; i <= 64; ++i)
    {
        float acc = 0, w = 0;
        for (int k = -2; k <= 2; ++k) { const int j = juce::jlimit (0, 64, i + k); const float ww = 3.0f - (float) std::abs (k); acc += y[(size_t) j] * ww; w += ww; }
        curve.pts.push_back ({ (float) i / 64.0f, acc / w, 0.0f });
    }
    curve.sanitize(); repaint();
    if (onChange) onChange();
}

void CurveEditor::pencilAt (juce::Point<float> p)
{
    const auto v = toVal (p);
    const int c = juce::jlimit (0, gridX - 1, (int) (v.x * (float) gridX));
    const float x0 = (float) c / (float) gridX, x1 = (float) (c + 1) / (float) gridX - 0.0005f;
    const float y = snapY (juce::jlimit (0.0f, 1.0f, v.y), snap);
    auto& pts = curve.pts;
    pts.erase (std::remove_if (pts.begin(), pts.end(), [&] (const sg::CurvePoint& q) { return q.x >= x0 - 1e-5f && q.x <= x1 + 1e-5f && q.x > 0.0f && q.x < 1.0f; }), pts.end());
    pts.push_back ({ x0, y, 0 }); pts.push_back ({ x1, y, 0 });
    curve.sanitize();
    if (c == 0) curve.pts.front().y = y;
    if (c == gridX - 1) curve.pts.back().y = y;
}

void CurveEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto a = area();
    dragPoint = dragHandle = dragLoop = -1;
    if (showLoop && e.position.y < a.getY() + 2.0f)
    {
        const float xs = a.getX() + loopS * a.getWidth(), xe = a.getX() + loopE * a.getWidth();
        if (std::abs (e.position.x - xs) < 9.0f) { dragLoop = 0; return; }
        if (std::abs (e.position.x - xe) < 9.0f) { dragLoop = 1; return; }
    }
    if (e.mods.isPopupMenu())
    {
        const int hp = hitPoint (e.position);
        if (hp < 0) return;
        juce::PopupMenu m;
        m.addItem (1, "Delete point", hp > 0 && hp < (int) curve.pts.size() - 1);
        m.addItem (2, "Linear segment");
        m.addItem (3, "Hold (step) segment", hp < (int) curve.pts.size() - 1);
        juce::Component::SafePointer<CurveEditor> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, hp] (int r)
        {
            if (! safe || hp >= (int) safe->curve.pts.size()) return;
            auto& pts = safe->curve.pts;
            if (r == 1) pts.erase (pts.begin() + hp);
            else if (r == 2) pts[(size_t) hp].curve = 0.0f;
            else if (r == 3 && hp + 1 < (int) pts.size()) { const float x = pts[(size_t) hp + 1].x - 0.0005f; pts.insert (pts.begin() + hp + 1, { x, pts[(size_t) hp].y, 0 }); }
            safe->curve.sanitize(); safe->repaint();
            if (safe->onChange) safe->onChange();
        });
        return;
    }
    if (freehand) { lastDraw = e.position; freehandTo (e.position); repaint(); if (onChange) onChange(); return; }
    if (pencil) { pencilAt (e.position); repaint(); if (onChange) onChange(); return; }
    dragPoint = hitPoint (e.position);
    if (dragPoint < 0)
    {
        dragHandle = hitHandle (e.position);
        if (dragHandle >= 0) { handleStartCurve = curve.pts[(size_t) dragHandle].curve; dragStartY = e.position.y; }
    }
}

void CurveEditor::mouseDrag (const juce::MouseEvent& e)
{
    const bool s = snap && ! e.mods.isShiftDown();
    if (dragLoop >= 0)
    {
        const float x = snapX (juce::jlimit (0.0f, 1.0f, toVal (e.position).x), s);
        if (dragLoop == 0) loopS = std::min (x, loopE - 0.01f); else loopE = std::max (x, loopS + 0.01f);
        if (onLoopChange) onLoopChange (loopS, loopE);
        repaint(); return;
    }
    if (freehand) { freehandTo (e.position); repaint(); if (onChange) onChange(); return; }
    if (pencil) { pencilAt (e.position); repaint(); if (onChange) onChange(); return; }
    if (dragPoint >= 0)
    {
        auto v = toVal (e.position);
        auto& pts = curve.pts;
        auto& pt = pts[(size_t) dragPoint];
        const bool first = dragPoint == 0, last = dragPoint == (int) pts.size() - 1;
        if (! first && ! last)
        {
            const float lo = pts[(size_t) dragPoint - 1].x, hi = pts[(size_t) dragPoint + 1].x;
            pt.x = juce::jlimit (lo, hi, snapX (v.x, s));
        }
        pt.y = juce::jlimit (0.0f, 1.0f, snapY (v.y, s));
        repaint(); if (onChange) onChange();
    }
    else if (dragHandle >= 0)
    {
        auto& a = curve.pts[(size_t) dragHandle]; const auto& b = curve.pts[(size_t) dragHandle + 1];
        const float dir = b.y >= a.y ? 1.0f : -1.0f;
        a.curve = juce::jlimit (-1.0f, 1.0f, handleStartCurve + (e.position.y - dragStartY) * dir / 120.0f);
        repaint(); if (onChange) onChange();
    }
}

void CurveEditor::mouseUp (const juce::MouseEvent&)
{
    dragPoint = dragHandle = dragLoop = -1;
    curve.sanitize();
    repaint();
}

void CurveEditor::mouseMove (const juce::MouseEvent& e)
{
    const int hp = hitPoint (e.position), hh = hp < 0 ? hitHandle (e.position) : -1;
    if (hp != hoverPoint || hh != hoverHandle) { hoverPoint = hp; hoverHandle = hh; repaint(); }
    setMouseCursor (hp >= 0 ? juce::MouseCursor::DraggingHandCursor : (hh >= 0 ? juce::MouseCursor::UpDownResizeCursor
                    : (pencil || freehand ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor)));
}

void CurveEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (freehand) return;
    const int hp = hitPoint (e.position);
    auto& pts = curve.pts;
    if (hp > 0 && hp < (int) pts.size() - 1) pts.erase (pts.begin() + hp);
    else if (hp < 0)
    {
        const auto v = toVal (e.position);
        const bool s = snap && ! e.mods.isShiftDown();
        pts.push_back ({ juce::jlimit (0.001f, 0.999f, snapX (v.x, s)), juce::jlimit (0.0f, 1.0f, snapY (v.y, s)), 0.0f });
    }
    curve.sanitize();
    repaint();
    if (onChange) onChange();
}

//==============================================================================
// Overlay
ModuleEditorOverlay::ModuleEditorOverlay (SpectraGridProcessor& p) : proc (p)
{
    addChildComponent (vocoderDepth);
    vocoderDepth.setClickingTogglesState (true);
    vocoderDepth.setTooltip ("Switch between per-band gain and bipolar Band Mod depth");
    vocoderDepth.onClick = [this] { repaint (compressorGraphArea().getSmallestIntegerContainer()); };
    addChildComponent (compressorDelta);
    compressorDelta.setClickingTogglesState (true);
    compressorDelta.setTooltip ("Listen to the signal removed by gain reduction");
    compressorDelta.onClick = [this]
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId); entry != nullptr && entry->node->spec.id == "compressor")
        {
            proc.pushUndo ("Compressor Delta");
            entry->node->setParam (13, compressorDelta.getToggleState() ? 1.0f : 0.0f);
        }
    };
    setWantsKeyboardFocus (true);
    addChildComponent (curveEd);
    for (auto* c : { (juce::Component*) &curveSel, (juce::Component*) &gridBox, (juce::Component*) &presetBtn, (juce::Component*) &opsBtn,
                     (juce::Component*) &snapBtn, (juce::Component*) &pencilBtn, (juce::Component*) &loadBtn, (juce::Component*) &closeBtn })
        addChildComponent (c);
    closeBtn.setVisible (true);
    for (auto* b : { &drawFilterBtn, &drawRezBtn, &drawOpsBtn }) addChildComponent (*b);
    samplerParams = std::make_unique<ParamPanel> (proc);
    samplerParams->cellW = 66; samplerParams->cellH = 80;
    addChildComponent (*samplerParams);
    granularParams = std::make_unique<ParamPanel> (proc);
    granularParams->cellW = 68; granularParams->cellH = 78;
    addChildComponent (*granularParams);
    juceDspParams = std::make_unique<ParamPanel> (proc);
    juceDspParams->cellW = 84; juceDspParams->cellH = 100;
    addChildComponent (*juceDspParams);
    envelopeParams = std::make_unique<ParamPanel> (proc);
    envelopeParams->cellW = 88; envelopeParams->cellH = 96;
    addChildComponent (*envelopeParams);
    genericParams = std::make_unique<ParamPanel> (proc);
    genericParams->cellW = 88; genericParams->cellH = 96;
    addChildComponent (*genericParams);
    for (auto* b : { &bpmDouble, &bpmHalf, &bpmAuto, &rootBtn, &onsetSnapBtn, &samplePencilBtn, &samplePlayBtn, &sampleInfiniteBtn, &autoWarpBtn }) addChildComponent (*b);
    autoWarpBtn.setTooltip ("Place warp markers on the detected attacks, each pulled to its place on the loop's own detected grid (swing, dotted, triplets, 32nds - the groove is kept, only timing errors are tightened). "
                            "Placed automatically when a sample is analysed. Right-click: clear all warp markers");
    addChildComponent (markerDensity);
    markerDensity.setRange (0.0, 1.0, 0.01);
    markerDensity.setValue ((double) toolchain::settings().getDoubleValue ("learnedMarkerDensity", 0.6), juce::dontSendNotification);
    markerDensity.setDoubleClickReturnValue (true, 0.6);
    markerDensity.setTitle ("Marker density");
    markerDensity.setTooltip ("Marker density: how many detected attacks get a warp marker. Low = only the strongest, on beats; "
                              "middle = more, on a 1/8 grid; high = nearly every attack, on a 1/16 grid. The markers update live.");
    markerDensity.setColour (juce::Slider::trackColourId, juce::Colour (0xffa29bfe).withAlpha (0.55f));
    markerDensity.onDragStart = [this] { proc.pushUndo ("marker density"); densityUndoPushed = true; };
    markerDensity.onDragEnd = [this] { densityUndoPushed = false; toolchain::settings().setValue ("learnedMarkerDensity", markerDensity.getValue()); };   // v60: your usual density becomes the default
    markerDensity.onValueChange = [this] { placeAutoWarpMarkers (true, ! densityUndoPushed); };
    markerDensity.textFromValueFunction = [] (double v) { return "Density " + juce::String (juce::roundToInt (v * 100.0)) + " %"; };
    autoWarpBtn.onClick = [this]
    {
        if (juce::ModifierKeys::currentModifiers.isPopupMenu())
        {
            proc.pushUndo ("clear warp markers");
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->setWarpMarkers ({});
            repaint(); return;
        }
        placeAutoWarpMarkers (true);
    };
    addChildComponent (transcribeTab);
    transcribeTab.setColour (juce::TextButton::textColourOffId, col::accent);
    transcribeTab.setTooltip ("Detect polyphonic notes in the full original sample and save a MIDI file");
    midiDrag.onDrag = [this]
    {
        if (transcriptionBusy || !transcribedMidi.existsAsFile()) return;
        {
            const juce::ScopedLock lock (proc.patchLock);
            auto* entry = proc.patch.find (nodeId);
            auto* sm = entry ? dynamic_cast<sg::SamplerNode*> (entry->node.get()) : nullptr;
            if (!sm || sm->transcriptionSource() != transcribedSource.lock()) return;
        }
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ transcribedMidi.getFullPathName() }, false, &transcribeTab);
    };
    transcribeTab.addMouseListener (&midiDrag, false);
    transcribeTab.onClick = [this]
    {
        std::shared_ptr<const sg::SampleData> source;
        double bpm = 120;
        {
            const juce::ScopedLock lock (proc.patchLock);
            if (auto* entry = proc.patch.find (nodeId))
                if (auto* sm = dynamic_cast<sg::SamplerNode*> (entry->node.get()))
                { source = sm->transcriptionSource(); bpm = samplerSourceBpm (*sm); }
        }
        if (!source || source->length() == 0)
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Transcribe to MIDI", "Load a sample first.");
            return;
        }
        if (transcriptionBusy) return;
        if (transcribedMidi.existsAsFile() && source == transcribedSource.lock()
            && !juce::ModifierKeys::currentModifiers.isShiftDown()) return;
        transcribedMidi = juce::File();
        transcribedSource = source;
        transcriptionBusy = true;
        const auto generation = ++transcriptionGeneration;
        transcribeTab.setButtonText ("Transcribing...");
        transcribeTab.setEnabled (false);
        auto name = juce::File::createLegalFileName (juce::String (source->name));
        if (name.isEmpty()) name = "Sampler";
        openTranscription (juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (name), bpm, source,
            [safe = juce::Component::SafePointer<ModuleEditorOverlay> (this), generation] (juce::File file)
            {
                if (auto* self = safe.getComponent(); self && self->transcriptionGeneration == generation)
                {
                    self->transcriptionBusy = false;
                    self->transcribedMidi = file;
                    self->transcribeTab.setEnabled (true);
                    self->transcribeTab.setButtonText (file.existsAsFile() ? "Drag MIDI to DAW" : "Transcribe to MIDI");
                    self->transcribeTab.setTooltip (file.existsAsFile() ? "Drag MIDI into your DAW. Shift-click to transcribe again." : "Detect polyphonic notes in the original sample.");
                }
            });
    };
    addChildComponent (sampleRenderBtn);
    sampleRenderBtn.setTooltip ("Click to render the current (warped) region to WAV, then drag this button into the DAW or a folder");
    renderDrag.onDrag = [this]
    {
        if (! renderedSamplerFile.existsAsFile()) return;
        const auto f = renderedSamplerFile;
        juce::Component::SafePointer<ModuleEditorOverlay> safe (this);
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, &sampleRenderBtn,
            [safe] { if (auto* self = safe.getComponent()) { self->renderedSamplerFile = juce::File(); self->sampleRenderBtn.setButtonText ("Render / Drag"); } });
    };
    sampleRenderBtn.addMouseListener (&renderDrag, false);
    sampleRenderBtn.onClick = [this]
    {
        if (samplerRenderBusy) return;
        if (renderedSamplerFile.existsAsFile()) return;          // v29.23: rendered - drag the button out (see renderDrag)
        std::vector<float> l, r; std::vector<sg::SamplerNode::WarpMarker> markers;
        double sr = 48000, speed = 1, pitch = 1, start = 0, end = 1, outBpm = 0; bool reverse = false, warped = false;
        sg::stretch::Player::Settings settings;
        {
            const juce::ScopedLock lock (proc.patchLock);
            auto* n = proc.patch.find (nodeId); auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
            if (!sm || !sm->uiSample()) return;
            using S = sg::SamplerNode; const auto* d = sm->uiSample();
            l = d->ch[0]; r = d->ch[1]; sr = d->sampleRate; markers = sm->uiWarpMarkers();
            start = sm->p(S::pStart); end = sm->p(S::pEnd); if (end < start) std::swap(start,end);
            speed = sm->p(S::pSpeed); pitch = std::exp2((sm->p(S::pTune)+sm->p(S::pFine)*0.01)/12.0);
            reverse = sm->pi(S::pReverse)==1; warped = sm->pi(S::pWarp)>0;
            const double bpm = sm->p(S::pBpm)>0.5f ? sm->p(S::pBpm) : sm->detectedBpm();
            if (sm->pi(S::pSync)==1 && bpm>1) speed *= proc.engine.bpm.load()/bpm;
            outBpm = (warped && bpm>1) ? bpm*speed : 0.0;
            settings.keepFormants = sm->pi(S::pFormants)==1; settings.formantShift = sm->p(S::pFormantShift);
            settings.formantAmount = sm->p(S::pFormantAmt); settings.transients = sm->p(S::pTransients);
            settings.allowDirect = std::abs(settings.formantShift)<0.001f || settings.formantAmount<0.001f;
        }
        if (l.size()<64 || !std::isfinite(speed) || speed<=0) return;
        samplerRenderBusy = true; sampleRenderBtn.setButtonText ("Rendering...");
        juce::Component::SafePointer<ModuleEditorOverlay> safe(this);
        std::thread ([safe,l=std::move(l),r=std::move(r),markers=std::move(markers),sr,speed,pitch,start,end,reverse,warped,settings,outBpm]() mutable
        {
            juce::File file;
            try {
                const int len = (int)l.size(); const float* right = r.empty()?l.data():r.data();
                settings.startS = start*len; settings.endS = end*len; settings.speed = speed; settings.pitch = pitch; settings.outRate = sr;
                std::vector<double> xs{0}, ys{0};
                for (auto m:markers) if (m.source*len>xs.back()+1 && m.target*len>ys.back()+1 && m.source<1 && m.target<1) { xs.push_back(m.source*len); ys.push_back(m.target*len); }
                xs.push_back(len); ys.push_back(len);
                auto map = [&](double x){ auto it=std::upper_bound(xs.begin(),xs.end(),x); size_t k=std::clamp<size_t>(it-xs.begin(),1,xs.size()-1)-1; return ys[k]+(ys[k+1]-ys[k])*(x-xs[k])/(xs[k+1]-xs[k]); };
                if (warped && xs.size()>2) { settings.warpMarkerCount=(int)xs.size(); settings.warpSource=xs.data(); settings.warpTarget=ys.data(); }
                const double frames = warped ? (map(settings.endS)-map(settings.startS))/speed : (settings.endS-settings.startS)/pitch;
                if (frames>0 && frames<sr*3600) {
                    std::unique_ptr<sg::stretch::Analysis> analysis;
                    if (warped) analysis=sg::stretch::Analysis::analyze(l.data(),right,len,(float)sr,nullptr,len/sr+1);
                    if (!warped || (analysis && analysis->length==len)) {
                        file=juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("OpenGrid-render", ".wav");
                        juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> os(file.createOutputStream());
                        // v29.24: the warp markers travel with the file (WAV cue points labelled "OG Warp n", at their rendered
                        // positions) and the tempo as an ACID chunk - loading the render brings the markers back
                        juce::StringPairArray meta;
                        {
                            std::vector<double> at;
                            for (auto m:markers)
                            {
                                const double src=(double)m.source*len;
                                if (src<settings.startS || src>=settings.endS) continue;
                                const double o = warped ? (map(src)-map(settings.startS))/speed : (src-settings.startS)/pitch;
                                const double oo = reverse ? frames-o : o;
                                if (oo>0 && oo<frames) at.push_back(oo);
                            }
                            std::sort(at.begin(),at.end());
                            meta.set("NumCuePoints",juce::String((int)at.size())); meta.set("NumCueLabels",juce::String((int)at.size()));
                            for (int k=0;k<(int)at.size();++k)
                            {
                                const auto ks=juce::String(k), idv=juce::String(k+1);
                                meta.set("Cue"+ks+"Identifier",idv); meta.set("Cue"+ks+"Offset",juce::String((juce::int64)std::llround(at[(size_t)k])));
                                meta.set("Cue"+ks+"Order",ks); meta.set("Cue"+ks+"ChunkID","1635017060"); meta.set("Cue"+ks+"ChunkStart","0"); meta.set("Cue"+ks+"BlockStart","0");
                                meta.set("Cue"+ks+"SampleOffset",juce::String((juce::int64)std::llround(at[(size_t)k])));
                                meta.set("CueLabel"+ks+"Identifier",idv); meta.set("CueLabel"+ks+"Text","OG Warp "+idv);
                            }
                            if (outBpm>0) meta.set(juce::WavAudioFormat::acidTempo, juce::String(outBpm,3));
                        }
                        std::unordered_map<juce::String,juce::String> md; for (auto& key : meta.getAllKeys()) md[key]=meta[key];   // v29.33: the options take a map, not a StringPairArray
                        const auto wopts=juce::AudioFormatWriterOptions().withSampleRate(sr).withNumChannels(2).withBitsPerSample(24).withMetadataValues(md);
                        std::unique_ptr<juce::AudioFormatWriter> writer=wav.createWriterFor(os,wopts);
                        if (writer) {
                            auto player=std::make_unique<sg::stretch::Player>();
                            if (analysis) player->reset(*analysis,settings,reverse?settings.endS-1:settings.startS,reverse?-1:1);
                            juce::AudioBuffer<float> buf(2,512); bool ok=true;
                            for (int64_t offset=0,total=(int64_t)std::ceil(frames);offset<total;offset+=512) {
                                int count=(int)std::min<int64_t>(512,total-offset);
                                if (analysis) player->render(*analysis,settings,buf.getWritePointer(0),buf.getWritePointer(1),count,l.data(),right,len);
                                else for(int i=0;i<count;++i) { double x=reverse?settings.endS-1-(offset+i)*pitch:settings.startS+(offset+i)*pitch; x=std::clamp(x,0.0,(double)len-1); int k=(int)x,j=std::min(k+1,len-1); float f=(float)(x-k); buf.setSample(0,i,l[k]+f*(l[j]-l[k])); buf.setSample(1,i,right[k]+f*(right[j]-right[k])); }
                                if (!writer->writeFromAudioSampleBuffer(buf,0,count)) {ok=false;break;}
                            }
                            writer.reset(); if(!ok){file.deleteFile();file=juce::File();}
                        } else {file.deleteFile();file=juce::File();}
                    }
                }
            } catch (...) { if(file.existsAsFile()) file.deleteFile(); file=juce::File(); }
            juce::MessageManager::callAsync ([safe,file] { if(auto* self=safe.getComponent()) { self->samplerRenderBusy=false; self->renderedSamplerFile=file; self->sampleRenderBtn.setButtonText(file.existsAsFile()?"Drag WAV":"Render failed - retry"); } });
        }).detach();
    };
    addChildComponent (samplerMetro); addChildComponent (samplerMetroVol);
    samplerMetroAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "metroEnabled", samplerMetro);
    samplerMetroVolAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "metroVolume", samplerMetroVol);
    samplerMetroVol.setTooltip ("Sampler metronome volume");
    samplerMetroVol.setPopupDisplayEnabled (true, true, this);
    samplePlayBtn.setClickingTogglesState (true);
    samplePlayBtn.setTooltip ("Play or pause a preview note through the current patch");
    sampleInfiniteBtn.setClickingTogglesState (true);
    sampleInfiniteBtn.setTooltip ("Loop the sample continuously while previewing (endless playback)");
    samplePlayBtn.onClick = [this]
    {
        if (samplePlayBtn.getToggleState())
        {
            if (kind == "sample")
            {
                int note = 60;
                bool ready = false;
                {
                    const juce::ScopedLock sl (proc.patchLock);
                    auto* n = proc.patch.find (nodeId);
                    auto* gr = n ? dynamic_cast<sg::GranularNode*> (n->node.get()) : nullptr;
                    if (gr != nullptr && gr->uiSample() != nullptr && gr->uiSample()->length() > 16)
                    {
                        granularOriginalSource = gr->pi (sg::GranularNode::pSource);
                        granularSourceOverride = granularOriginalSource != 1;
                        gr->setParam (sg::GranularNode::pSource, 1.0f);
                        float start = gr->p (sg::GranularNode::pPosition);
                        if (start >= 0.999f) start = 0.0f;
                        gr->setParam (sg::GranularNode::pPosition, start);
                        const float duration = (float) gr->uiSample()->length() / juce::jmax (1.0f, gr->uiSample()->sampleRate);
                        gr->setPreviewTransport (true, infinitePreview, 1.0f / juce::jmax (0.01f, duration));
                        gr->seekSample (start);          // v57: (setUiPlayhead left a stale seek: the preview ended at once)
                        sg::GranularNode::previewSolo.store (gr);
                        ready = true;
                    }
                }
                if (! ready) { samplePlayBtn.setToggleState (false, juce::dontSendNotification); return; }
                auditionNote = note;
                proc.keyboardState.noteOn (1, auditionNote, 0.8f);
                previewStarted = juce::Time::getMillisecondCounter();
                samplePlayBtn.setButtonText ("Pause");
                return;
            }
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (nodeId);
            auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
            if (sm == nullptr || sm->uiSample() == nullptr) { samplePlayBtn.setToggleState (false, juce::dontSendNotification); return; }
            if (! infinitePreview)
            {
                originalLoopMode = sm->pi (sg::SamplerNode::pLoop);
                sm->setParam (sg::SamplerNode::pLoop, 0.0f);
                loopPreviewOverride = true;
            }
            sg::GranularNode::previewSolo.store (sm);
            proc.samplerPreviewBpm.store ((sm->pi (sg::SamplerNode::pWarp) && sm->pi (sg::SamplerNode::pSync) ? proc.engine.bpm.load() : samplerSourceBpm (*sm)) * (sm->pi (sg::SamplerNode::pWarp) ? sm->p (sg::SamplerNode::pSpeed) : 1.0));
            auditionNote = juce::jlimit (0, 127, sm->pi (sg::SamplerNode::pRoot));
            proc.keyboardState.noteOn (1, auditionNote, 0.8f);
            previewStarted = juce::Time::getMillisecondCounter();
            samplePlayBtn.setButtonText ("Pause");
        }
        else stopSamplerPreview();
    };
    sampleInfiniteBtn.onClick = [this]
    {
        if (kind == "sample")
        {
            infinitePreview = sampleInfiniteBtn.getToggleState();
            if (! samplePlayBtn.getToggleState())
            {
                if (infinitePreview)
                {
                    samplePlayBtn.setToggleState (true, juce::dontSendNotification);
                    samplePlayBtn.onClick();
                }
                return;
            }
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
                if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get()))
                {
                    const float duration = gr->uiSample() != nullptr
                        ? (float) gr->uiSample()->length() / juce::jmax (1.0f, gr->uiSample()->sampleRate) : 1.0f;
                    gr->setPreviewTransport (true, infinitePreview, 1.0f / juce::jmax (0.01f, duration));
                }
            return;
        }
        if (sampleInfiniteBtn.getToggleState())
        {
            // v55: (re)start so the preview plays the loop area from Loop Start, endlessly
            if (samplePlayBtn.getToggleState()) stopSamplerPreview();
            sampleInfiniteBtn.setToggleState (true, juce::dontSendNotification);
            { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (nodeId)) { if (! loopPreviewOverride) originalLoopMode = n->node->pi (sg::SamplerNode::pLoop); n->node->setParam (sg::SamplerNode::pLoop, 1.0f); loopPreviewOverride = true;
                if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->startAtLoop.store (true); } }
            infinitePreview = true;
            samplePlayBtn.setToggleState (true, juce::dontSendNotification); samplePlayBtn.onClick();
        }
        else
        {
            infinitePreview = false;
            { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (nodeId)) { n->node->setParam (sg::SamplerNode::pLoop, 0.0f);
                if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->startAtLoop.store (false); } }
        }
    };
    samplePencilBtn.setClickingTogglesState (true);
    samplePencilBtn.setTooltip ("Pencil: draw on the waveform (top half = left channel, bottom = right, hold Alt for both). "
                          "Best on short samples and single cycles (Cycles engine). Ctrl+Z undoes.");
    rootBtn.setTooltip ("Set Root (and Fine) from the pitch detected in the sample, so it plays in tune with the keys");
    rootBtn.onClick = [this]
    {
        proc.pushUndo ("detect root");
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->applyDetectedRoot();
        repaint();
    };
    onsetSnapBtn.setClickingTogglesState (true);
    onsetSnapBtn.setToggleState (true, juce::dontSendNotification);
    onsetSnapBtn.setTooltip ("Start / End / Loop markers snap to the detected attacks and beats (hold Shift to place freely)");
    bpmDouble.setTooltip ("x2: double time - plays twice as fast (the BPM knob doubles, up to 200 BPM)");
    bpmHalf.setTooltip ("/2: half time - plays half as fast (the BPM knob halves, down to 50 BPM)");
    bpmAuto.setTooltip ("Use the detected BPM again");
    auto curBpm = [this]
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
        if (sm == nullptr) return 0.0;
        const double set = sm->p (sg::SamplerNode::pBpm);
        return set > 0.5 ? set : sm->detectedBpm();
    };
    // v52: x2 / /2 act on the playback tempo (double / half time), as the buttons read - they used to change the
    // sample's own BPM, which (tempo kept) made x2 play slower and /2 faster
    (void) curBpm;
    auto scaleTempo = [this] (double factor)
    {
        proc.pushUndo (factor > 1.0 ? "double time" : "half time");
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
        {
            const double src = samplerSourceBpm (*n->node);
            const double tempo = juce::jlimit (50.0, 200.0, n->node->p (sg::SamplerNode::pSpeed) * src * factor);
            n->node->setParam (sg::SamplerNode::pSpeed, juce::jlimit (0.125f, 8.0f, (float) (tempo / std::max (1.0, src))));
            // v29.26: x2 / /2 also double / halve the warp markers. x2 puts a marker half-way between neighbours (only where
            // they are more than 2 x the minimum gap apart: 1/8 beat or 40 ms, whichever is longer - so pressing it again and
            // again stops once the grid is fine enough); /2 keeps every other marker (never fewer than 2).
            if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get()); sm != nullptr && sm->uiSample() != nullptr)
            {
                auto m = sm->uiWarpMarkers();
                const double len = (double) juce::jmax (2, sm->uiSample()->length() - 1);
                const auto* wi = sm->uiWarp();
                const double beatS = wi != nullptr && wi->beat.period > 0 ? wi->beat.period : 0.5 * sm->uiSample()->sampleRate;
                const double minGap = std::max (beatS / 8.0, 0.04 * sm->uiSample()->sampleRate) / len;
                std::sort (m.begin(), m.end(), [] (const auto& x, const auto& y) { return x.source < y.source; });
                if (factor > 1.0 && m.size() >= 2 && m.size() < 4096)
                {
                    std::vector<sg::SamplerNode::WarpMarker> out;
                    for (size_t k = 0; k < m.size(); ++k)
                    {
                        out.push_back (m[k]);
                        if (k + 1 < m.size() && m[k + 1].source - m[k].source > 2.0 * minGap && out.size() < 4095)
                            out.push_back ({ 0.5f * (m[k].source + m[k + 1].source), 0.5f * (m[k].target + m[k + 1].target) });
                    }
                    if (out.size() > m.size()) { sm->setWarpMarkers (std::move (out)); rememberMarkers (*sm); }
                }
                else if (factor < 1.0 && m.size() >= 3)
                {
                    std::vector<sg::SamplerNode::WarpMarker> out;
                    for (size_t k = 0; k < m.size(); k += 2) out.push_back (m[k]);
                    if (out.size() >= 2 && out.size() < m.size()) { sm->setWarpMarkers (std::move (out)); rememberMarkers (*sm); }
                }
            }
        }
        repaint();
    };
    bpmDouble.onClick = [scaleTempo] { scaleTempo (2.0); };
    bpmHalf.onClick = [scaleTempo] { scaleTempo (0.5); };
    // v53: the Sample BPM knob is gone - the BPM knob is the only tempo control. The sample's own tempo is detected;
    // when the detector is wrong it is corrected here (Auto BPM menu), and the playback tempo stays where it is.
    bpmAuto.setTooltip ("Sample tempo: re-detect it, or correct a wrong detection (double / half time, or type it). The BPM knob keeps your playback tempo.");
    bpmAuto.onClick = [this, curBpm]
    {
        juce::PopupMenu m;
        const double b = curBpm();
        m.addSectionHeader ("Sample tempo" + (b > 0 ? juce::String (": ") + juce::String (b, 2) + " BPM" : juce::String()));
        m.addItem (1, "Re-detect (automatic)");
        m.addItem (2, "Detected half time - sample is x2", b > 0);
        m.addItem (3, "Detected double time - sample is /2", b > 0);
        m.addItem (4, "Type the sample's BPM...");
        juce::Component::SafePointer<ModuleEditorOverlay> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&bpmAuto), [safe, b] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r == 1) safe->setSampleBpm (0.0);
            else if (r == 2) safe->setSampleBpm (std::min (400.0, b * 2.0));
            else if (r == 3) safe->setSampleBpm (std::max (20.0, b * 0.5));
            else
            {
                auto* w = new juce::AlertWindow ("Sample BPM", "The tempo the sample was recorded at (20 - 400):", juce::MessageBoxIconType::NoIcon);
                w->addTextEditor ("bpm", b > 0 ? juce::String (b, 2) : juce::String ("120"));
                w->addButton ("Set", 1, juce::KeyPress (juce::KeyPress::returnKey));
                w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
                w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int res)
                {
                    if (safe != nullptr && res == 1)
                    {
                        const double v = w->getTextEditorContents ("bpm").getDoubleValue();
                        if (v >= 20.0 && v <= 400.0) safe->setSampleBpm (v);
                    }
                }), true);
            }
        });
    };
    for (auto* b : { &drawFilterBtn, &drawRezBtn }) { b->setClickingTogglesState (true); b->setRadioGroupId (811); }
    drawFilterBtn.setToggleState (true, juce::dontSendNotification);
    drawFilterBtn.onClick = [this] { drawRez = false; };
    drawRezBtn.onClick = [this] { drawRez = true; };
    drawFilterBtn.setTooltip ("Drawing on the response view shapes the filter (switches Filter to Custom)");
    drawRezBtn.setTooltip ("Drawing on the response view shapes the resonance (switches Rez to Custom)");
    drawOpsBtn.onClick = [this]
    {
        juce::PopupMenu m;
        m.addItem (1, "Smooth the drawn curve");
        m.addItem (2, "Reset to flat");
        juce::Component::SafePointer<ModuleEditorOverlay> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (drawOpsBtn), [safe] (int r) { if (safe && r > 0) safe->applyDrawOp (r); });
    };
    for (int g : { 4, 8, 16, 32, 64 }) gridBox.addItem ("Grid " + juce::String (g), g);
    gridBox.setSelectedId (16, juce::dontSendNotification);
    gridBox.onChange = [this] { curveEd.gridX = gridBox.getSelectedId(); curveEd.gridY = juce::jmin (16, gridBox.getSelectedId() / 2 + 4); curveEd.repaint(); };
    snapBtn.setClickingTogglesState (true); snapBtn.setToggleState (true, juce::dontSendNotification);
    snapBtn.onClick = [this] { curveEd.snap = snapBtn.getToggleState(); };
    pencilBtn.setClickingTogglesState (true);
    pencilBtn.onClick = [this] { curveEd.pencil = pencilBtn.getToggleState(); };
    curveSel.onChange = [this]
    {
        curveIndex = juce::jmax (0, curveSel.getSelectedId() - 1);
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get())) curveEd.setCurve (h->getCurve (curveIndex));
    };
    curveEd.onChange = [this] { curveDirty = true; };
    curveEd.onLoopChange = [this] (float s, float e)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get()))
            {
                if (h->loopStartParam (curveIndex) >= 0) n->node->setParam (h->loopStartParam (curveIndex), s);
                if (h->loopEndParam (curveIndex) >= 0) n->node->setParam (h->loopEndParam (curveIndex), e);
            }
    };
    presetBtn.onClick = [this]
    {
        juce::PopupMenu m, del;
        const auto names = sg::Curve::presetNames();
        const auto hidden = hiddenfactory::load ("FunctionPresets");  // v29.27: same list as the MSEG editor
        for (int i = 0; i < (int) names.size(); ++i)
            if (! hidden.contains (juce::String (names[(size_t) i]))) { m.addItem (i + 1, names[(size_t) i]); del.addItem (5000 + i, names[(size_t) i]); }
        m.addSeparator();
        m.addSubMenu ("Delete", del, del.getNumItems() > 0);
        if (! hidden.isEmpty()) m.addItem (4999, "Restore factory presets (" + juce::String (hidden.size()) + " hidden)");
        juce::Component::SafePointer<ModuleEditorOverlay> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetBtn), [safe, names] (int r)
        {
            if (! safe || r <= 0) return;
            if (r == 4999) { hiddenfactory::restore ("FunctionPresets"); return; }
            if (r >= 5000) { hiddenfactory::confirmHide (*safe.getComponent(), "FunctionPresets", juce::StringArray (juce::String (names[(size_t) (r - 5000)]))); return; }
            safe->proc.pushUndo ("curve preset");
            safe->curveEd.setCurve (sg::Curve::preset (r - 1, (uint32_t) juce::Random::getSystemRandom().nextInt()));
            safe->curveDirty = true; safe->pushCurve();
        });
    };
    opsBtn.onClick = [this]
    {
        juce::PopupMenu m;
        m.addItem (1, "Flip vertical"); m.addItem (2, "Reverse (flip horizontal)"); m.addItem (3, "Make all segments linear");
        m.addItem (4, "Smooth (soft curves)"); m.addItem (5, "Double (repeat x2)"); m.addItem (6, "Clear");
        juce::Component::SafePointer<ModuleEditorOverlay> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (opsBtn), [safe] (int r)
        {
            if (! safe || r <= 0) return;
            safe->proc.pushUndo ("curve edit");
            auto c = safe->curveEd.getCurve();
            auto& pts = c.pts;
            if (r == 1) for (auto& p_ : pts) { p_.y = 1.0f - p_.y; p_.curve = -p_.curve; }
            else if (r == 2)
            {
                std::vector<sg::CurvePoint> q;
                for (int i = (int) pts.size() - 1; i >= 0; --i) q.push_back ({ 1.0f - pts[(size_t) i].x, pts[(size_t) i].y, i > 0 ? -pts[(size_t) i - 1].curve : 0.0f });
                pts = q;
            }
            else if (r == 3) for (auto& p_ : pts) p_.curve = 0.0f;
            else if (r == 4) for (size_t i = 0; i + 1 < pts.size(); ++i) { pts[i].curve = pts[i + 1].y > pts[i].y ? -0.25f : 0.25f; }
            else if (r == 5)
            {
                std::vector<sg::CurvePoint> q;
                for (int rep = 0; rep < 2; ++rep) for (auto& p_ : pts) q.push_back ({ p_.x * 0.5f + 0.5f * (float) rep - (rep == 1 && p_.x == 0.0f ? -0.0005f : 0.0f), p_.y, p_.curve });
                pts = q;
            }
            else if (r == 6) c = sg::Curve::preset (sg::Curve::Flat);
            c.sanitize();
            safe->curveEd.setCurve (c);
            safe->curveDirty = true; safe->pushCurve();
        });
    };
    loadBtn.onClick = [this] { loadAudio(); };
    loadBBtn.onClick = [this] { loadAudioB(); };
    clearBBtn.onClick = [this]
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* r = dynamic_cast<sg::ResynthNode*> (n->node.get())) { r->clearB(); repaint(); }
    };
    loadBBtn.setTooltip ("Load a second sample (B) for spectral morphing - use the Morph A/B knob or the Morph port");
    addChildComponent (loadBBtn); addChildComponent (clearBBtn);
    closeBtn.onClick = [this] { if (kind != "sampler") stopSamplerPreview(); pushCurve(); if (onClose) onClose(); };
    startTimerHz (30);
}

ModuleEditorOverlay::~ModuleEditorOverlay() { transcribeTab.removeMouseListener (&midiDrag); sampleRenderBtn.removeMouseListener (&renderDrag); stopSamplerPreview(); stopTimer(); }

bool ModuleEditorOverlay::open (int id)
{
    if (kind == "sampler" && id == nodeId && auditionNote >= 0) return true;
    stopSamplerPreview();
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (id);
    if (! n) return false;
    const auto& ed = n->node->spec.editor;
    const auto& moduleId = n->node->spec.id;
    showFilterPreview = ed != "specfilter" && ed != "proeq" && (n->node->spec.cat == sg::Category::Filter
                                             || moduleId == "eq3" || moduleId == "shape_filter");
    filterPreviewRate = 0.0f;
    filterPreviewCurves.clear();
    heroHistN = 0; heroHistPos = 0; heroLastMs = 0.0;
    heroAudio = ! n->node->spec.outs.empty() && n->node->spec.outs[0].type == sg::SigType::Audio;
    const bool envelope = moduleId == "adsr" || moduleId == "ad";
    const bool specialized = envelope || ed == "steps" || ed == "curve" || ed == "specfilter" || ed == "sampler" || ed == "resynth"
                          || ed == "sample" || ed == "juce_dsp" || ed == "compressor" || ed == "vocoder" || ed == "delay" || ed == "suppressor"
                          || ed == "limiter" || ed == "proeq" || ed == "transient";
    // Read-only scopes and meters still have meaningful fullscreen views.
    const bool nativeMonitor = ed=="scope" || ed=="scope4" || ed=="spectrum_view" ||
                               ed=="xy_view" || ed=="eq_spectrogram" || ed=="readout";
    if (!specialized && n->node->numParams()==0 && !nativeMonitor &&
        n->node->displayRing()==nullptr && dynamic_cast<const sg::PitchReadout*>(n->node.get())==nullptr)
        return false;
    nodeId = id; kind = envelope ? juce::String (moduleId) : specialized ? juce::String (ed) : juce::String ("generic"); title = n->node->spec.name;
    showHero = (kind == "generic" || kind == "juce_dsp" || kind == "delay") && ! showFilterPreview;
    {   // v33 insights
        if (fnPlot.getParentComponent() == nullptr) addChildComponent (fnPlot);
        if (specPreview.getParentComponent() == nullptr) addChildComponent (specPreview);
        const auto& gdef = graphs::graphFor (n->node->spec);
        fnPlot.setVisible (showHero && !nativeMonitor && gdef.kind == graphs::Kind::None && insight::FunctionPlot::suits (*n->node));
        specPreview.setVisible (showHero && !nativeMonitor && insight::SpectrumPreview::suits (*n->node));
        layoutInsights();
    }
    stepLane = 0;
    const auto configureSteps = [this, n] (juce::ComboBox& box, int param, const juce::String& name)
    {
        if (box.getParentComponent() == nullptr) addChildComponent (box);
        box.setVisible (kind == "steps");
        if (kind != "steps") return;
        box.clear (juce::dontSendNotification);
        const auto& choices = n->node->spec.params[(size_t) param].choices;
        if (param == 0) for (int i = 1; i <= 16; ++i) box.addItem (juce::String (i) + " steps", i);
        else for (int i = 0; i < (int) choices.size(); ++i) box.addItem (name + juce::String (choices[(size_t) i]), i + 1);
        box.setSelectedId (n->node->pi (param) + (param == 0 ? 0 : 1), juce::dontSendNotification);
        box.onChange = [this, &box, param]
        {
            const juce::ScopedLock lock (proc.patchLock);
            if (auto* node = proc.patch.find (nodeId); node && node->type == "step_seq" && box.getSelectedId() > 0)
            {
                if(!testingSteps) proc.pushUndo ("Step sequencer settings");
                node->node->setParam (param, (float) (box.getSelectedId() - (param == 0 ? 0 : 1)));
                repaint();
            }
        };
    };
    configureSteps (stepCountBox, 0, {});
    configureSteps (stepRateBox, 1, "Rate ");
    configureSteps (stepClockBox, 3, "Clock ");
    const bool isCurve = ed == "curve" || ed == "specfilter";
    compressorDelta.setVisible (ed == "compressor");
    vocoderDepth.setVisible (ed == "vocoder");
    editingVocoderBands = false;
    lastVocoderBand = -1;
    if (ed == "compressor") compressorDelta.setToggleState (n->node->pi (13) != 0, juce::dontSendNotification);
    for (auto* c : { (juce::Component*) &curveEd, (juce::Component*) &presetBtn, (juce::Component*) &opsBtn, (juce::Component*) &snapBtn,
                     (juce::Component*) &pencilBtn, (juce::Component*) &gridBox })
        c->setVisible (isCurve);
    loadBtn.setVisible (ed == "sampler" || ed == "resynth" || ed == "sample");
    const bool smp = ed == "sampler";
    const bool granular = ed == "sample";
    if (ed == "resynth") { sampleZoom = 1.0f; sampleViewStart = 0.0f; }
    melodya.reset();
    if (moduleId == "melodya") {
        melodya = std::make_unique<MelodyaEditor>(proc,id);
        addAndMakeVisible(*melodya);
    }
    samplerParams->setVisible (smp && !melodya);
    granularParams->setVisible (granular);
    juceDspParams->setVisible (ed == "juce_dsp" || ed == "compressor" || ed == "vocoder" || ed == "delay" || ed == "suppressor" || ed == "limiter" || ed == "proeq" || ed == "transient");
    envelopeParams->setVisible (envelope);
    const bool curveParameters = ed == "curve" || ed == "specfilter" || ed == "steps";
    genericParams->setVisible ((!specialized || curveParameters) && sgui::panelbounds::hasControls(n->node->spec.params));
    if (genericParams->isVisible())
    {
        std::vector<int> allParams;
        allParams.reserve ((size_t) n->node->numParams());
        for (int i = 0; i < n->node->numParams(); ++i)
            {
            const auto& name = n->node->spec.params[(size_t) i].name;
            if (name == "Unused") continue;
            allParams.push_back (i);
            }
        if (ed == "steps")
        {
            std::vector<int> hidden {0,1,3};
            for (int i=5;i<n->node->numParams();++i) hidden.push_back(i);
            genericParams->setNode(id, {{"Step controls",{2,4},categoryColour(n->node->spec.cat)},
                                        {"__hidden__",std::move(hidden),{}}}, "Step sequencer");
        }
        else
        {
            std::vector<int> knobs, choices;
            for (int p:allParams) (n->node->spec.params[(size_t)p].isChoice()?choices:knobs).push_back(p);
            genericParams->setNode(id, {{"Parameters",std::move(knobs),categoryColour(n->node->spec.cat)},
                                        {"Modes",std::move(choices),col::accent2}}, "module parameter");
        }
    }
    if (moduleId == "adsr")
        envelopeParams->setNode (id, { ParamPanel::Group { "Envelope", { 0, 1, 4, 2, 3 }, categoryColour (n->node->spec.cat) },
                                       ParamPanel::Group { "Character", { 5 }, juce::Colour (0xff5ee8d2) },
                                       ParamPanel::Group { "Response", { 6 }, juce::Colour (0xffa29bfe) } }, "ADHSR");
    else if (moduleId == "ad")
        envelopeParams->setNode (id, { ParamPanel::Group { "Time", { 0, 1 }, juce::Colour (0xffb48ead) },
                                       ParamPanel::Group { "Shape", { 3, 4 }, juce::Colour (0xff5ee8d2) } }, "AD envelope");
    for (auto* b : { &bpmDouble, &bpmHalf, &bpmAuto, &rootBtn, &onsetSnapBtn, &autoWarpBtn }) b->setVisible (smp);
    samplePencilBtn.setVisible (false); samplePencilBtn.setToggleState (false, juce::dontSendNotification);   // v55: removed (redundant)
    markerDensity.setVisible (smp);
    transcribeTab.setVisible (smp);
    ++transcriptionGeneration;
    transcriptionBusy = false;
    transcribedMidi = juce::File();
    transcribedSource.reset();
    transcribeTab.setEnabled (true);
    transcribeTab.setButtonText ("Transcribe to MIDI");
    transcribeTab.setTooltip ("Detect polyphonic notes in the original sample.");
    sampleRenderBtn.setVisible (smp); renderedSamplerFile = juce::File();
    samplerMetro.setVisible (smp); samplerMetroVol.setVisible (smp);
    samplePlayBtn.setVisible (smp || granular);
    sampleInfiniteBtn.setVisible (smp || granular);
    if (smp)
    {
        sampleZoom = 1.0f; sampleViewStart = 0.0f; cachedWaveStart = -1.0f;
        using G = ParamPanel::Group;
        using S = sg::SamplerNode;
        samplerParams->clearDisplays();
        {
            // v48: "Speed" is shown and edited as the playback tempo in BPM (50 - 200), like a DAW's warp:
            // speed = tempo / the sample's BPM (the DSP keeps the speed, patches stay compatible)
            ParamPanel::Display d;
            d.name = "BPM"; d.suffix = " BPM"; d.lo = 50.0; d.hi = 200.0; d.decimals = 1;
            auto srcBpm = [this]
            {
                const juce::ScopedLock sl (proc.patchLock);
                auto* nn = proc.patch.find (nodeId);
                return nn != nullptr && nn->node != nullptr ? samplerSourceBpm (*nn->node) : 120.0;
            };
            d.toParam = [srcBpm] (double tempo) { return tempo / std::max (1.0, srcBpm()); };
            d.fromParam = [srcBpm] (double speed) { return speed * srcBpm(); };
            samplerParams->setDisplay (S::pSpeed, d);
        }
        setupSamplerGroups (id);
        if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->requestAnalysis();      // BPM + grid even with Warp off
        lastWarpState = -1;
    }
    if (granular)
    {
        sampleZoom = 1.0f; sampleViewStart = 0.0f; cachedWaveStart = -1.0f; waveFor = nullptr;
        samplePlayBtn.setTooltip ("Play or pause one pass of the sample through the patch");
        sampleInfiniteBtn.setTooltip ("Loop the granular sample continuously");
        using G = ParamPanel::Group;
        auto findParams = [n] (std::initializer_list<const char*> names)
        {
            std::vector<int> found;
            for (auto* name : names)
                for (int i = 0; i < n->node->numParams(); ++i)
                    if (n->node->spec.params[(size_t) i].name == name) { found.push_back (i); break; }
            return found;
        };
        granularParams->setNode (id, { G { "Grain source", findParams ({ "Mode", "Source", "Position", "Scan", "Spray", "Freeze", "Quality" }), juce::Colour (0xff5ee8d2) },
                                        G { "Grain motion", findParams ({ "Size", "Density", "Pitch", "Pitch Rand", "Rand Quant", "Key Track", "Reverse", "Window", "Skew", "Jitter" }), juce::Colour (0xfffeca57) },
                                        G { "Stereo & output", findParams ({ "Pan Spread", "Pan Mode", "Stereo Pitch", "Mix", "Level" }), juce::Colour (0xffa29bfe) },
                                        G { "__hidden__", findParams ({ "FM Amt", "FM Mode" }), juce::Colour() } }, "granular");   // v57: no "More" group with the FM knob   // v42
    }
    if (ed == "compressor")
    {
        compressorHistoryNext = compressorHistoryCount = 0;
        compressorHistoryTime = 0.0;
        using G = ParamPanel::Group;
        juceDspParams->setNode (id, { G { "Dynamics", { sg::dynamics::modeParam, 0, 1, 2, 3, 4, sg::dynamics::rangeParam, 9, 10, sg::dynamics::gripHarmonicsParam, 20, 21, 8, 18, 19, 12, 7 }, juce::Colour (0xff5ee8d2) },
                                      G { "Output", { 11, 5, 6, 14 }, juce::Colour (0xffffc857) } }, "Compressor", 13);
        if (auto* menu = juceDspParams->comboFor (20))
            menu->setTooltip ("Modern: per-channel log-domain smooth branching detector (clean gain riding, Stereo Link, Lookahead). Classic: the original detector. "
                              "Spectral (1024 bands): every band compresses on its own (program-dependent release); Adaptive sets each band's threshold "
                              "relative to the material's own long-term spectrum, so the tonal balance stays and only the band dynamics are tamed. Latency 2048 samples.");
        if (auto* menu = juceDspParams->comboFor (9))
            menu->setTooltip ("Iron Grip: broad knee at low ratios, drum crush at high ratios. Clear Summit: clean mastering response with adaptive transient attack.");
        if (auto* menu = juceDspParams->comboFor (sg::dynamics::gripHarmonicsParam))
        {
            menu->setTooltip ("Iron Grip only. Clean, predominantly even harmonics, or predominantly odd harmonics.");
            menu->setEnabled (n->node->pi (9) == sg::dynamics::ironGrip);
        }
    }
    else if (ed == "limiter")
    {
        compressorHistoryNext = compressorHistoryCount = 0;
        compressorHistoryTime = 0.0;
        using G = ParamPanel::Group;
        juceDspParams->setNode (id, { G { "Limiting", { 0, 1, 2, 7 }, juce::Colour (0xffff6b6b) },
                                      G { "Detection", { 3, 4, 5, 6 }, juce::Colour (0xff5ee8d2) },
                                      G { "Output", { 8 }, juce::Colour (0xffffc857) } }, "Limiter");
        if (auto* menu = juceDspParams->comboFor (5))
            menu->setTooltip ("True-peak detection resolution: 4x finds the inter-sample peaks a DAC or an MP3 / AAC encoder would create.");
        if (auto* menu = juceDspParams->comboFor (7))
            menu->setTooltip ("Auto: short release on transients, longer release on dense material (no pumping). Manual: the Release knob.");
    }
    else if (ed == "transient")
    {
        transientDrag = transientHover = -1;
        using G = ParamPanel::Group;
        using T = sg::TransientShaperNode;
        juceDspParams->setNode (id, { G { "Shape", { T::pAttack, T::pBody, T::pSustain }, juce::Colour (0xffff6b6b) },
                                      G { "Timing", { T::pAttackTime, T::pBodyTime, T::pLook }, juce::Colour (0xfffeca57) },
                                      G { "Detector", { T::pSens, T::pLink, T::pFocus }, juce::Colour (0xff5ee8d2) },
                                      G { "Output", { T::pClip, T::pMix, T::pOutput }, juce::Colour (0xffffc857) } }, "Transient Shaper");
    }
    else if (ed == "proeq")
    {
        proEqMatchCapture=false; proEqMatchFrames=0; proEqSpecPre.clear(); proEqSpecPost.clear(); proEqDrag = proEqHover = -1; proEqListenHeld = false;
        nodeId = id;
        proEqSelected.fill(false); proEqBoxSelecting=false; proEqCursorValid=false; proEqSelect (-1);
    }
    else if (ed == "vocoder")
    {
        using G = ParamPanel::Group;
        juceDspParams->setNode (id, { G { "Analysis", { 6, 7, 8, 0, 2, 3, 14, 12 }, juce::Colour (0xff5ee8d2) },
                                      G { "Carrier & clarity", { 1, 13, 9, 10, 11 }, juce::Colour (0xffa29bfe) },
                                      G { "Output", { 4, 5 }, juce::Colour (0xffffc857) } }, "Vocoder");
    }
    else if (ed == "suppressor")
    {
        using G = ParamPanel::Group;
        using SS = sg::SpectralSuppressorNode;
        juceDspParams->setNode (id, { G { "Suppression", { SS::pDepth, SS::pMaxCut, SS::pSharp, SS::pSelect, SS::pThreshold, SS::pMode }, juce::Colour (0xffff6b6b) },
                                      G { "Time & ear", { SS::pAttack, SS::pRelease, SS::pPsycho }, juce::Colour (0xff5ee8d2) },
                                      G { "Focus & stereo", { SS::pFocusLo, SS::pFocusHi, SS::pStereo, SS::pRes }, juce::Colour (0xff54a0ff) },
                                      G { "Output", { SS::pDelta, SS::pMix, SS::pOutput }, juce::Colour (0xffffc857) } }, "Spectral Suppressor");
    }
    else if (ed == "delay")
    {
        using G = ParamPanel::Group;
        juceDspParams->setNode (id, { G { "Routing", { 14, 4, 9, 10 }, juce::Colour (0xff5ee8d2) },
                                      G { "Left / linked", { 1, 2, 0, 3 }, juce::Colour (0xff54a0ff) },
                                      G { "Right", { 16, 17, 15, 18, 11 }, juce::Colour (0xffa29bfe) },
                                      G { "Feedback tone", { 5, 6 }, juce::Colour (0xffffc857) },
                                      G { "Modulation", { 7, 8, 12, 13 }, juce::Colour (0xfffeca57) } }, "Delay");
        updateDelayControls (*n->node);
    }
    else if (ed == "juce_dsp")
    {
        using G = ParamPanel::Group;
        const auto& idName = n->node->spec.id;
        if (idName == "juce_compressor")
            juceDspParams->setNode (id, { G { "Dynamics", { 0, 1, 2, 3 }, juce::Colour (0xff5ee8d2) },
                                          G { "Output", { 4, 5 }, juce::Colour (0xfffeca57) } }, "compressor");
        else if (idName == "ott")
            juceDspParams->setNode (id, { G { "Dynamics", { 0, 1, 2, 3 }, juce::Colour (0xffff6b6b) },
                                          G { "Bands", { 4, 5, 6 }, juce::Colour (0xff9c88ff) } }, "Multiband Dynamics");
        else if (idName == "juce_limiter")
            juceDspParams->setNode (id, { G { "Limiter", { 0, 1 }, juce::Colour (0xffff6b6b) },
                                          G { "Output", { 2 }, juce::Colour (0xfffeca57) } }, "limiter");
        else if (idName == "juce_reverb")
            juceDspParams->setNode (id, { G { "Room", { 0, 1, 2, 3 }, juce::Colour (0xff9c88ff) },
                                          G { "Output", { 4, 5 }, juce::Colour (0xff5ee8d2) } }, "reverb");
        else
            juceDspParams->setNode (id, { G { "Filter", { 0, 1, 2 }, juce::Colour (0xff54a0ff) } }, "TPT filter");
    }
    loadBBtn.setVisible (ed == "resynth"); clearBBtn.setVisible (ed == "resynth");
    for (auto* b : { &drawFilterBtn, &drawRezBtn, &drawOpsBtn }) b->setVisible (ed == "specfilter");
    curveSel.setVisible (false);
    curveIndex = 0;
    if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get()))
    {
        curveSel.clear (juce::dontSendNotification);
        for (int i = 0; i < h->numCurves(); ++i) curveSel.addItem (h->curveName (i), i + 1);
        curveSel.setSelectedId (1, juce::dontSendNotification);
        curveSel.setVisible (h->numCurves() > 1);
        curveEd.setCurve (h->getCurve (0));
        curveEd.setBipolar (h->bipolarDisplay (0));
        curveEd.setXLabel (h->xAxisLabel (0));
        curveEd.colour = categoryColour (n->node->spec.cat);
        const bool loop = h->loopStartParam (0) >= 0;
        curveEd.setLoop (loop, loop ? n->node->p (h->loopStartParam (0)) : 0.0f, loop ? n->node->p (h->loopEndParam (0)) : 1.0f);
    }
    resized();
    repaint();
    return true;
}

// Warp markers on the detected attacks: every attack close to a beat (a quarter beat, max 60 ms) becomes a marker whose
// target is that beat, so the attacks land on the grid when Warp = Stretch. One marker per beat (the strongest
// attack), strictly increasing, no limit on their number.
// force = false: only once per newly analysed sample and never over markers the user already has.
int ModuleEditorOverlay::placeAutoWarpMarkers (bool force, bool withUndo)
{
    std::vector<sg::SamplerNode::WarpMarker> out;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
        if (sm == nullptr || sm->uiSample() == nullptr) return 0;
        const auto* wi = sm->uiWarp();
        const auto id = sm->uiSample()->id;
        if (wi == nullptr || wi->sampleId != id || wi->onsets.empty()) { if (! force) sm->requestAnalysis(); return 0; }
        if (! force && (autoWarpSample == id || ! sm->uiWarpMarkers().empty())) { autoWarpSample = id; return 0; }
        // v29.24: a freshly analysed loop (a clear tempo, at least two bars long) follows the host transport tempo by
        // default: Warp on, Sync = Host Tempo (one-shots and unclear material are left alone)
        if (! force && autoWarpSample != id && wi->beat.bpm > 0 && wi->beat.confidence >= 0.5
            && (double) sm->uiSample()->length() >= 7.5 * wi->beat.period && sm->pi (sg::SamplerNode::pSync) == 0)
        {
            if (sm->pi (sg::SamplerNode::pWarp) == 0) sm->setParam (sg::SamplerNode::pWarp, 1.0f);
            sm->setParam (sg::SamplerNode::pSync, 1.0f);
        }
        autoWarpSample = id;
        const double len = (double) juce::jmax (2, sm->uiSample()->length() - 1);
        const double userBpm = sm->p (sg::SamplerNode::pBpm);
        double period = wi->beat.period;
        // v52: the marker grid always comes from the detected beat grid, which is fitted to the audio. A typed Sample BPM
        // that is not a whole octave of it (e.g. 160 for a 155 BPM loop) used to scale the grid: it drifted against the
        // audio and the markers bent the tempo differently at every position of the playhead. Only double / half time
        // corrections of the detected tempo change the grid now; any other typed BPM just sets the playback speed.
        if (userBpm > 0.5 && wi->beat.bpm > 0)
        {
            const double r = userBpm / wi->beat.bpm, oct = std::exp2 (std::round (std::log2 (r)));
            if (std::abs (r / oct - 1.0) < 0.02) period = wi->beat.period / oct;
        }
        if (period <= 1.0) return 0;
        // v48 marker density (0..1): which attacks get a marker and on which grid. Low: only the strongest attacks,
        // pulled to beats; middle: more attacks, 1/8 grid; high: nearly every attack, 1/16 grid.
        const double density = juce::jlimit (0.0, 1.0, markerDensity.getValue());
        // v54: one fixed 1/16 grid for every density, so a higher density only ADDS markers (the weaker attacks) and
        // never moves the ones already placed (it used to switch between 1/4, 1/8 and 1/16 grids)
        period /= 4.0;
        float strengthFloor = 0.0f;
        if (! wi->onsetStrength.empty())
        {
            std::vector<float> st (wi->onsetStrength);
            std::sort (st.begin(), st.end());
            // v29.24: density reaches the weak attacks much sooner (the floor follows (1 - density)^2: 60 % keeps the
            // strongest 84 %, 90 % keeps 99 %) - small peaks got no marker at the default density before
            const double cut = std::pow (1.0 - std::max (0.05, density), 2.0);
            const size_t qi = (size_t) juce::jlimit (0.0, (double) st.size() - 1.0, std::floor (cut * (double) st.size()));
            strengthFloor = st[qi];
        }
        struct Pick { double src, dst; float strength; };
        std::map<long long, Pick> perBeat;
        // v29.22: markers sit on the loop's OWN rhythmic grid - the detected swing (8th / 16th, dotted = 3:1), 8th and
        // 16th triplets, 32nds - found automatically by the groove detector. The fixed straight 1/16 grid used before
        // pulled swung, triplet and dotted hits onto straight 16ths (the auto warp flattened the groove) or dropped them.
        const auto& G = wi->groove;
        (void) period;
        for (size_t i = 0; i < wi->onsets.size(); ++i)
        {
            const double o = wi->onsets[i];
            const auto sn = sg::groove::snap (wi->beat, G, o);
            if (! sn.ok) continue;
            const double beat = sn.time;
            if (std::abs (o - beat) > 0.03 * (double) sm->uiSample()->sampleRate || beat <= 1.0 || beat >= len - 1.0) continue;
            const long long k = (long long) std::llround (sn.beats * 96.0);        // one marker per grid point (96 per beat: 32nds and triplets)
            const float st = i < wi->onsetStrength.size() ? wi->onsetStrength[i] : 1.0f;
            auto it = perBeat.find (k);
            if (it == perBeat.end() || st > it->second.strength) perBeat[k] = { o, beat, st };
        }
        std::vector<Pick> picks;
        for (auto& [k, pk] : perBeat) picks.push_back (pk);
        double lastS = -1.0, lastT = -1.0;
        for (auto& pk : picks)
        {
            if (pk.src <= lastS + 1.0 || pk.dst <= lastT + 1.0) continue;      // strictly increasing (the player needs it)
            if (lastS >= 0.0)
            {
                // v53: markers correct drift, they must not bend the groove: no segment more than 6 % off the global tempo
                // (was 0.8 - 1.25x: every marker could swing the tempo by 25 %, so the stretch changed along the file)
                const double localRate = (pk.src - lastS) / (pk.dst - lastT);
                if (localRate < 0.94 || localRate > 1.06) continue;
            }
            lastS = pk.src; lastT = pk.dst;
            // the full (density 100 %) set is validated first, then filtered by strength: nested sets
            if (pk.strength < strengthFloor) continue;
            out.push_back ({ (float) (pk.src / len), (float) ((force ? pk.dst : pk.src) / len) });
        }
        if (out.empty()) return 0;
    }
    if (force && withUndo) proc.pushUndo ("auto warp markers");
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) { sm->setWarpMarkers (out); rememberMarkers (*sm); }
    }
    repaint();
    return (int) out.size();
}

// v58: the sampler's knob groups; the Granular group only shows while Warp = Granular
void ModuleEditorOverlay::setupSamplerGroups (int id)
{
    using G = ParamPanel::Group;
    using S = sg::SamplerNode;
    int warp = 1;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (id)) warp = n->node->pi (S::pWarp);
    }
    shownSamplerWarp = warp;
    std::vector<G> groups { G { "Play", { S::pTune, S::pFine, S::pRoot, S::pKeyTrack, S::pLevel, S::pVel, S::pAttack, S::pRelease, S::pInterp }, juce::Colour (0xff5ee8d2) },
                            G { "Region", { S::pStart, S::pEnd, S::pLoop, S::pLoopStart, S::pLoopEnd, S::pXfade, S::pReverse }, juce::Colour (0xfffeca57) } };
    std::vector<int> warpG { S::pWarp };
    if (warp >= 1) { warpG.push_back (S::pSpeed); warpG.push_back (S::pFormants); warpG.push_back (S::pFormantShift); warpG.push_back (S::pFormantAmt); }
    groups.push_back (G { "Warp", warpG, juce::Colour (0xffa29bfe) });
    std::vector<int> hidden { S::pFmAmt, S::pFmMode, S::pBpm, S::pSync, S::pTransients, S::pEngine, S::pCharacter, S::pSliceMode, S::pSlices, S::pSliceKey, S::pLoopRel,
                              S::pScan, S::pCycles, S::pBellFreq, S::pBellGain, S::pBellQ };
    const std::vector<int> grain { S::pGrainSize, S::pDensity, S::pSpray, S::pSpread, S::pGrainPitchRand, S::pGrainQuant, S::pGrainFreeze };
    if (warp == 2) groups.push_back (G { "Granular", grain, juce::Colour (0xffff9ff3) });
    else hidden.insert (hidden.end(), grain.begin(), grain.end());
    const std::vector<int> holdG { S::pHoldResynth, S::pHoldMotion, S::pHoldPoint, S::pHoldPartials, S::pHoldTilt, S::pHoldOddEven, S::pHoldStretch };
    if (warp == 3) groups.push_back (G { "Hold", holdG, juce::Colour (0xff74b9ff) });   // v29.27/28 One Shot hybrid hold
    else hidden.insert (hidden.end(), holdG.begin(), holdG.end());
    if (warp == 0) { hidden.push_back (S::pSpeed); hidden.push_back (S::pFormants); hidden.push_back (S::pFormantShift); hidden.push_back (S::pFormantAmt); }
    groups.push_back (G { "__hidden__", hidden, juce::Colour() });
    samplerParams->setNode (id, groups, "sampler");
}

// the sample's own tempo: the typed Sample BPM, else the detected one, else 120
double ModuleEditorOverlay::samplerSourceBpm (sg::Node& node)
{
    if (auto* sm = dynamic_cast<sg::SamplerNode*> (&node))
    {
        if (sm->p (sg::SamplerNode::pBpm) > 0.5f) return sm->p (sg::SamplerNode::pBpm);
        if (const auto* wi = sm->uiWarp(); wi != nullptr && wi->beat.bpm > 1.0) return wi->beat.bpm;
    }
    return 120.0;
}

void ModuleEditorOverlay::setSampleBpm (double bpm)
{
    proc.pushUndo ("sample BPM");
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId))
    {
        // v48: the BPM knob is the playback tempo (like Ableton / Studio One / Nuendo): correcting the sample's own
        // BPM keeps the tempo you set and changes the speed instead
        const double oldBpm = samplerSourceBpm (*n->node);
        // v60 learning: a correction of the detected tempo teaches the detector (double / half time habits etc.)
        if (bpm > 1.0)
            if (auto* smn = dynamic_cast<sg::SamplerNode*> (n->node.get()))
                if (const auto* wi = smn->uiWarp(); wi != nullptr && wi->beat.bpm > 1.0) sg::stretch::learnTempoCorrection (wi->beat.bpm, bpm);
        const double tempo = n->node->p (sg::SamplerNode::pSpeed) * oldBpm;
        n->node->setParam (sg::SamplerNode::pBpm, (float) bpm);
        if (bpm > 1.0) n->node->setParam (sg::SamplerNode::pSpeed, juce::jlimit (0.125f, 8.0f, (float) (tempo / bpm)));
    }
    repaint();
}

void ModuleEditorOverlay::stopSamplerPreview()
{
    if (kind == "sampler") proc.samplerPreviewBpm.store (0.0);
    if (auditionNote >= 0)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
        { const sg::Node* expected = n->node.get(); sg::GranularNode::previewSolo.compare_exchange_strong (expected, nullptr); }
    }
    if (auditionNote >= 0) { proc.keyboardState.noteOff (1, auditionNote, 0.0f); auditionNote = -1; }
    samplePlayBtn.setToggleState (false, juce::dontSendNotification);
    samplePlayBtn.setButtonText ("Play");
    if (kind == "sample")
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get()))
            {
                gr->setPreviewTransport (false, false);
                if (granularSourceOverride) gr->setParam (sg::GranularNode::pSource, (float) granularOriginalSource);
                // Retain the last audition position so Play resumes at the cursor.
                gr->setParam (sg::GranularNode::pPosition, gr->uiPlayhead());
            }
        granularSourceOverride = false;
    }
    if (loopPreviewOverride)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) n->node->setParam (sg::SamplerNode::pLoop, (float) originalLoopMode);
    }
    loopPreviewOverride = false;
    infinitePreview = false;
    sampleInfiniteBtn.setToggleState (false, juce::dontSendNotification);
    if (kind == "sampler")
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) sm->startAtLoop.store (false);
    }
}

float ModuleEditorOverlay::samplePositionAtX (float x) const
{
    const auto a = waveArea();
    const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
    return juce::jlimit (0.0f, 1.0f, sampleViewStart + (x - a.getX()) / juce::jmax (1.0f, a.getWidth()) * span);
}

float ModuleEditorOverlay::sampleXAtPosition (float position, juce::Rectangle<float> a) const
{
    const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
    return a.getX() + (position - sampleViewStart) / span * a.getWidth();
}

void ModuleEditorOverlay::pushCurve()
{
    if (! curveDirty) return;
    curveDirty = false;
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId))
        if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get())) h->setCurve (curveIndex, curveEd.getCurve());
}

void ModuleEditorOverlay::timerCallback()
{
    if (! isVisible() && !(kind == "sampler" && auditionNote >= 0)) return;
    if (kind == "sampler" && (transcriptionBusy || transcribedMidi != juce::File()))
    {
        bool changed;
        {
            const juce::ScopedLock lock (proc.patchLock);
            auto* entry = proc.patch.find (nodeId);
            auto* sm = entry ? dynamic_cast<sg::SamplerNode*> (entry->node.get()) : nullptr;
            changed = !sm || !transcribedSource.lock() || sm->transcriptionSource() != transcribedSource.lock();
        }
        if (changed)
        {
            ++transcriptionGeneration;
            transcriptionBusy = false;
            transcribedMidi = juce::File();
            transcribedSource.reset();
            transcribeTab.setEnabled (true);
            transcribeTab.setButtonText ("Transcribe to MIDI");
            transcribeTab.setTooltip ("Detect polyphonic notes in the original sample.");
        }
    }
    if (kind == "sampler" && auditionNote >= 0)
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
        if (!sm) { stopSamplerPreview(); return; }
        proc.samplerPreviewBpm.store ((sm->pi (sg::SamplerNode::pWarp) && sm->pi (sg::SamplerNode::pSync) ? proc.engine.bpm.load() : samplerSourceBpm (*sm)) * (sm->pi (sg::SamplerNode::pWarp) ? sm->p (sg::SamplerNode::pSpeed) : 1.0));
    }
    pushCurve();
    // v29.13.2: markers are detected automatically again on the first analysis of a sample. They sit on the attacks
    // without moving time (source = target), and since v29.13 such identity markers play bit-identically to the plain
    // stretch factor - they are ready to drag, and saved with the patch and in the per-file marker memory.
    if (kind == "sampler") placeAutoWarpMarkers (false);
    if (kind == "sampler" && auditionNote >= 0 && ! infinitePreview && (uint32_t) (juce::Time::getMillisecondCounter() - previewStarted) > 250)
    {
        bool active = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
                if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get()))
                    for (int v = 0; v < sg::kMaxVoices; ++v) active |= sm->uiVoiceHead (v) >= 0.0f;
        }
        if (! active) stopSamplerPreview();
    }
    if (!isVisible()) return;
    if (kind == "sampler")
    {
        int w = -1;
        { const juce::ScopedLock sl (proc.patchLock); if (auto* n = proc.patch.find (nodeId)) w = n->node->pi (sg::SamplerNode::pWarp); }
        if (w >= 0 && w != shownSamplerWarp) { setupSamplerGroups (nodeId); resized(); }
    }
    if (kind == "sample" && auditionNote >= 0 && ! infinitePreview)
    {
        bool playing = false;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
                if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get())) playing = gr->isPreviewPlaying();
        }
        if (! playing) stopSamplerPreview();
    }
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (n == nullptr) { if (onClose) onClose(); return; }
    if (kind == "compressor")
    {
        compressorDelta.setToggleState (n->node->pi (13) != 0, juce::dontSendNotification);
        if (auto* menu = juceDspParams->comboFor (sg::dynamics::gripHarmonicsParam))
        {
            const bool enabled = n->node->pi (9) == sg::dynamics::ironGrip;
            if (menu->isEnabled() != enabled) menu->setEnabled (enabled);
        }
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - compressorHistoryTime >= 33.0)
        {
            compressorHistoryTime = now;
            const auto meter = n->node->dynamicsMeter();
            compressorHistory[compressorHistoryNext] = meter;
            compressorHistoryNext = (compressorHistoryNext + 1) % compressorHistorySize;
            compressorHistoryCount = std::min (compressorHistorySize, compressorHistoryCount + 1);
            repaint (compressorGraphArea().getSmallestIntegerContainer());
        }
    }
    if (kind == "limiter")
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - compressorHistoryTime >= 33.0)
        {
            compressorHistoryTime = now;
            compressorHistory[compressorHistoryNext] = n->node->dynamicsMeter();
            compressorHistoryNext = (compressorHistoryNext + 1) % compressorHistorySize;
            compressorHistoryCount = std::min (compressorHistorySize, compressorHistoryCount + 1);
            repaint (compressorGraphArea().getSmallestIntegerContainer());
        }
    }
    if (kind == "transient")
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - proEqLastFft >= 33.0) { proEqLastFft = now; repaint (compressorGraphArea().getSmallestIntegerContainer()); }
    }
    if (kind == "proeq")
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - proEqLastFft >= 33.0)
        {
            proEqLastFft = now;
            proEqUpdateSpectrum();
            repaint (compressorGraphArea().getSmallestIntegerContainer());
        }
    }
    if (kind == "delay") updateDelayControls (*n->node);
    if (showHero)
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (now - heroLastMs >= 33.0)
        {
            heroLastMs = now;
            float v;
            if (heroAudio)
            {
                float lv = 0.0f;
                for (int o = 0; o < std::min (8, (int) n->node->spec.outs.size()); ++o) lv = std::max (lv, n->node->outLevel[o].load (std::memory_order_relaxed));
                v = juce::jlimit (-72.0f, 6.0f, 20.0f * std::log10 (lv + 1.0e-6f));
            }
            else v = n->node->lastOut.load (std::memory_order_relaxed);
            if (! std::isfinite (v)) v = 0.0f;
            heroHist[(size_t) heroHistPos] = v;
            heroHistPos = (heroHistPos + 1) % (int) heroHist.size();
            heroHistN = std::min ((int) heroHist.size(), heroHistN + 1);
            repaint (heroArea().getSmallestIntegerContainer());
            if (fnPlot.isVisible()) fnPlot.refresh (proc, nodeId);
            if (specPreview.isVisible()) specPreview.refresh (proc, nodeId);
        }
    }
    if (kind == "vocoder" || kind == "suppressor") repaint (compressorGraphArea().getSmallestIntegerContainer());
    if (kind == "steps")
    {
        const auto sync = [] (juce::ComboBox& box, int value)
        {
            if (box.getSelectedId() != value) box.setSelectedId (value, juce::dontSendNotification);
        };
        sync (stepCountBox, n->node->pi (0));
        sync (stepRateBox, n->node->pi (1) + 1);
        sync (stepClockBox, n->node->pi (3) + 1);
    }
    if (auto* h = dynamic_cast<sg::CurveHost*> (n->node.get()))
    {
        curveEd.setPlayhead (h->playhead (curveIndex));
        if (h->loopStartParam (curveIndex) >= 0)
            curveEd.setLoop (true, n->node->p (h->loopStartParam (curveIndex)), n->node->p (h->loopEndParam (curveIndex)));
    }
    if (kind == "curve") return;
    // v26: repaint only while sound plays (live playheads / meters) or when a value shown here changed
    const bool live = proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0 || auditionNote >= 0;
    uint64_t sig = 1469598103934665603ull;
    auto mixf = [&sig] (float f) { uint32_t u; std::memcpy (&u, &f, 4); sig = (sig ^ u) * 1099511628211ull; };
    for (int i = 0; i < n->node->numParams(); ++i) mixf (n->node->p (i));
    mixf (n->node->displayValue.load (std::memory_order_relaxed));
    sig ^= (uint64_t) proc.patchVersion * 0x9e3779b97f4a7c15ull;
    if (live || sig != liveSig) { liveSig = sig; repaint(); }
}

void ModuleEditorOverlay::loadAudio()
{
    chooser = std::make_unique<juce::FileChooser> ("Load audio", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    const int id = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, id] (const juce::FileChooser& fc)
    {
        if (fc.getResult().existsAsFile()) { loadFileIntoNode (proc, id, fc.getResult()); repaint(); }
    });
}

void ModuleEditorOverlay::loadAudioB()
{
    chooser = std::make_unique<juce::FileChooser> ("Load morph target (B)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    const int id = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, id] (const juce::FileChooser& fc)
    {
        if (! fc.getResult().existsAsFile()) return;
        auto a = loadAudioFile (fc.getResult(), 30.0);
        if (! a.ok) return;
        proc.pushUndo ("load B");
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (id))
                if (auto* r = dynamic_cast<sg::ResynthNode*> (n->node.get())) r->loadAudioB (std::move (a.l), (float) a.sampleRate, a.name.toStdString(), std::move (a.r));
        }
        repaint();
    });
}

juce::Rectangle<float> ModuleEditorOverlay::waveArea() const
{
    auto r = getLocalBounds().toFloat().reduced (16.0f,0.0f).withTrimmedTop ((float)editorBodyTop).withTrimmedBottom (30.0f);
    if (samplerParams != nullptr && samplerParams->isVisible() && samplerParams->getHeight() > 0)
        r.setBottom (std::min (r.getBottom(), (float) samplerParams->getY() - 8.0f));
    if (granularParams != nullptr && granularParams->isVisible() && granularParams->getHeight() > 0)
        r.setBottom (std::min (r.getBottom(), (float) granularParams->getY() - 8.0f));
    return r;
}

void ModuleEditorOverlay::layoutInsights()
{
    if (! fnPlot.isVisible() && ! specPreview.isVisible()) return;
    auto area = heroArea();
    std::shared_ptr<sg::Node> node;
    { const juce::ScopedLock lock (proc.patchLock); if (auto* e = proc.patch.find (nodeId)) node = e->node; }
    const bool hasLeft = fnPlot.isVisible() || (node && (graphs::graphFor (node->spec).kind != graphs::Kind::None || node->displayRing() != nullptr
                                                         || dynamic_cast<const sg::PitchReadout*> (node.get()) != nullptr));
    auto left = hasLeft ? area.removeFromLeft (area.getWidth() * 0.58f) : juce::Rectangle<float>();
    if (hasLeft) area.removeFromLeft (10.0f);
    if (fnPlot.isVisible()) fnPlot.setBounds (left.getSmallestIntegerContainer());
    if (specPreview.isVisible()) specPreview.setBounds (area.getSmallestIntegerContainer());
}

void ModuleEditorOverlay::resized()
{
    auto full = getLocalBounds().reduced(14, 0);
    const int rowHeight = juce::jmax(34, juce::roundToInt(30.f * juce::jmax(1.f, textScaleRef())));
    editorHeaderHeight = rowHeight;
    auto header = full.withY(10).withHeight(rowHeight);
    closeBtn.setBounds(header.removeFromRight(juce::jmin(85, header.getWidth())).reduced(2));
    modulePresetsButton.setBounds(header.removeFromRight(juce::jmin(175, header.getWidth())).reduced(2));
    // Keep the title independent from the toolbar. All optional controls share
    // wrap-aware rows; the workspace starts below the last occupied row.
    int y = header.getBottom() + 4, x = full.getX();
    bool used = false;
    auto place = [&](juce::Component& c, int naturalWidth)
    {
        if (!c.isVisible()) { c.setBounds({}); return; }
        const int w = juce::jmin(full.getWidth(), juce::roundToInt(naturalWidth * juce::jmax(1.f, textScaleRef()) * .9f));
        if (x != full.getX() && x + w > full.getRight()) { x = full.getX(); y += rowHeight; }
        c.setBounds(juce::Rectangle<int>(x,y,w,rowHeight).reduced(2,2));
        x += w; used = true;
    };
    place(loadBtn,138); place(loadBBtn,112); place(clearBBtn,90);
    place(samplePlayBtn,84); place(sampleInfiniteBtn,92); place(samplerMetro,78); place(samplerMetroVol,46);
    place(sampleRenderBtn,132); place(transcribeTab,190);
    place(bpmHalf,56); place(bpmDouble,56); place(bpmAuto,106); place(rootBtn,106);
    place(onsetSnapBtn,122); place(autoWarpBtn,105); place(markerDensity,130);
    badgeBpm = badgeKey = badgeFormant = {};
    if (bpmAuto.isVisible())
    {
        const int badgeWidth = juce::roundToInt(100.f * juce::jmax(1.f,textScaleRef()));
        if (full.getRight()-x >= badgeWidth*2) {
            badgeBpm = juce::Rectangle<int>(x,y,badgeWidth,rowHeight).reduced(2).toFloat();
            badgeKey = juce::Rectangle<int>(x+badgeWidth,y,badgeWidth,rowHeight).reduced(2).toFloat();
        }
    }
    place(compressorDelta,104); place(vocoderDepth,180);
    place(drawFilterBtn,110); place(drawRezBtn,100); place(drawOpsBtn,115);
    place(curveSel,220); place(presetBtn,95); place(opsBtn,80); place(gridBox,112); place(snapBtn,74); place(pencilBtn,84);
    if (kind == "steps") { place(stepCountBox,120); place(stepRateBox,150); place(stepClockBox,160); }
    editorBodyTop = y + (used ? rowHeight : 0) + 6;
    auto body = full.withTop(juce::jmin(full.getBottom(), editorBodyTop)).withTrimmedBottom(30);
    auto panelAtBottom = [&](ParamPanel& panel, juce::Rectangle<int> area, int percent)
    {
        const int height = productlayout::fittedPanelHeight(area.getHeight(), panel.idealHeight(area.getWidth()), percent);
        panel.setBounds(area.removeFromBottom(height));
    };
    if (melodya) melodya->setBounds(body);
    if (samplerParams->isVisible()) panelAtBottom(*samplerParams, body, 50);
    if (granularParams->isVisible()) panelAtBottom(*granularParams, body, 50);
    if (juceDspParams->isVisible())
    {
        if (kind == "proeq")
        {
            auto pb = body.reduced(4,0);
            const int width = std::min(pb.getWidth(), 560);
            const int height = productlayout::fittedPanelHeight(pb.getHeight(),juceDspParams->idealHeight(width));
            juceDspParams->setBounds(pb.removeFromBottom(height).withSizeKeepingCentre(width,height));
            juceDspParams->toFront(false);
        }
        else panelAtBottom(*juceDspParams, body.reduced(4,0), 50);
    }
    if (envelopeParams->isVisible()) panelAtBottom(*envelopeParams,body.reduced(6,0),50);
    if (genericParams->isVisible()) panelAtBottom(*genericParams,body.reduced(4,0),
                                                 kind == "specfilter" || kind == "curve" || kind == "steps" ? 38 : 50);
    if (curveEd.isVisible())
    {
        auto plot = curveWorkspace();
        if (kind == "specfilter") plot.removeFromTop(plot.getHeight()*2/5);
        curveEd.setBounds(plot);
    }
    layoutInsights();
}

void ModuleEditorOverlay::auditStepBindings(juce::XmlElement& test)
{
    if(kind!="steps") return;
    auto* entry=proc.patch.find(nodeId);
    if(!entry || !entry->node || entry->type!="step_seq") return;
    auto node=entry->node;
    juce::ScopedValueSetter<bool> guard(testingSteps,true);
    auto check=[&](juce::ComboBox& box,int param){
        const int saved=box.getSelectedId(), original=node->pi(param);
        const int target=saved==1?box.getNumItems():1;
        const int offset=param==0?0:1;
        const bool available=box.isVisible() && box.isEnabled() && box.getNumItems()>1;
        if(available)box.setSelectedId(target,juce::sendNotificationSync);
        const bool changed=available && saved==original+offset && node->pi(param)==target-offset;
        box.setSelectedId(saved,juce::dontSendNotification);
        node->setParam(param,float(original));
        if(!changed || node->pi(param)!=original)
            layoutaudit::finding(test,"FAIL","STEP_SELECTOR","Source/UI/ModuleEditors.cpp",
                juce::String(node->spec.params[(size_t)param].name),"Selector writes and restores its parameter",
                "Unavailable or mismatched selector","Check the selected ID mapping and change callback.",box.getBounds());
    };
    check(stepCountBox,0); check(stepRateBox,1); check(stepClockBox,3);
    test.setAttribute("stepSelectorsTested",3);
}

void ModuleEditorOverlay::auditLayout(juce::XmlElement& test, juce::Rectangle<int>* plot) const
{
    const auto source = "Source/UI/ModuleEditors.cpp: ModuleEditorOverlay::resized";
    juce::Rectangle<int> graph, controls;
    if (showFilterPreview)
    {
        graph = filterPreviewArea();
        const auto* panel = genericParams->isVisible() ? genericParams.get() : juceDspParams.get();
        if (panel->isVisible()) controls = panel->getBounds();
    }
    else if (envelopeParams->isVisible())
    {
        graph = envelopeGraphArea().getSmallestIntegerContainer();
        controls = envelopeParams->getBounds();
    }
    else if (genericParams->isVisible() && showHero)
    { graph = heroArea().getSmallestIntegerContainer(); controls=genericParams->getBounds(); }
    else if (curveEd.isVisible() && genericParams->isVisible())
    { graph=curveWorkspace(); controls=genericParams->getBounds(); }
    else if (kind == "steps" && genericParams->isVisible())
    { graph=stepArea().getSmallestIntegerContainer(); controls=genericParams->getBounds(); }
    else if ((kind == "sample" || kind == "sampler") && !melodya)
    { graph=waveArea().getSmallestIntegerContainer(); controls=(kind=="sample"?granularParams:samplerParams)->getBounds(); }
    else if (juceDspParams->isVisible() && kind != "proeq")
    { graph=(showHero?heroArea():compressorGraphArea()).getSmallestIntegerContainer(); controls=juceDspParams->getBounds(); }
    else return;
    if(plot) *plot=graph;
    test.setAttribute("graphBounds", layoutaudit::rect(graph));
    test.setAttribute("controlBounds", layoutaudit::rect(controls));
    layoutaudit::checkBounds(test, source, "Graph", graph, getLocalBounds());
    if (!controls.isEmpty())
    {
        layoutaudit::checkBounds(test, source, "Parameters", controls, getLocalBounds());
        const int gap = controls.getY() - graph.getBottom();
        if (gap < -1)
            layoutaudit::finding(test, "FAIL", "GRAPH_OVERLAP", source, "Graph / parameters", "No overlap",
                                 juce::String(-gap) + " px overlap", "Use one layout for graph painting and panel positioning.", graph);
        else if (gap > 24)
            layoutaudit::finding(test, "WARN", "EXCESS_GRAPH_GAP", source, "Graph / parameters", "Gap <= 24 px",
                                 juce::String(gap) + " px", "Place parameters immediately below the display.", graph);
        const int bottom = getHeight() - controls.getBottom();
        if (bottom > 48)
            layoutaudit::finding(test, "WARN", "EXCESS_BOTTOM_GAP", source, "Parameters / editor bottom", "Padding <= 48 px",
                                 juce::String(bottom) + " px", "Reallocate unused height to the graph or compact the view.", controls);
    }
}

juce::Rectangle<float> ModuleEditorOverlay::stepArea() const
{
    auto r = getLocalBounds().toFloat().reduced(24.f, 0.f).withTrimmedTop((float)editorBodyTop).withTrimmedBottom(30.f);
    if (genericParams->isVisible()) r.setBottom(juce::jmax(r.getY(),float(genericParams->getY()-8)));
    return r;
}

void ModuleEditorOverlay::drawSteps (juce::Graphics& g)
{
    const juce::ScopedLock lock (proc.patchLock);
    const auto* node = proc.patch.find (nodeId);
    if (! node) return;
    auto& seq = *node->node;
    const auto r = stepArea();
    const auto accent = categoryColour (seq.spec.cat);
    const int length = seq.pi (0);
    const int playhead = (int) seq.displayValue.load (std::memory_order_relaxed);
    const float width = r.getWidth() / 16.0f;
    const float valueHeight = juce::jmax(1.f,r.getHeight()-42.f);
    const float zero = r.getY() + valueHeight * .5f;
    g.setFont (uiFont (12.0f, true));
    for (int i = 0; i < 16; ++i)
    {
        auto cell = r.withX (r.getX() + i * width).withWidth (width).reduced (1.5f, 0.0f);
        auto gate = cell.removeFromBottom (28.0f).reduced (2.0f, 2.0f);
        cell.removeFromBottom (14.0f);
        g.setColour (i == playhead ? accent.withAlpha (0.16f) : col::panel);
        g.fillRoundedRectangle (cell, 4.0f);
        const float y = zero - seq.p (5 + i) * valueHeight * .5f;
        g.setColour (accent.withAlpha (i < length ? 0.75f : 0.20f));
        g.fillRect (cell.getX() + 3.0f, std::min (y, zero), std::max (1.0f, cell.getWidth() - 6.0f), std::max (1.0f, std::abs (y - zero)));
        g.setColour (col::outline);
        g.drawHorizontalLine ((int) zero, cell.getX(), cell.getRight());
        g.setColour (seq.pi (21 + i) ? accent.withAlpha (i < length ? 0.45f : 0.16f) : col::panel);
        g.fillRoundedRectangle (gate, 4.0f);
        g.setColour (col::text);
        g.drawText (juce::String (i + 1), gate, juce::Justification::centred);
    }
    g.setColour (col::textDim);
    g.drawText ("Drag the columns to draw values. Drag the numbered gates to enable or mute steps. Right-drag to erase.",
                getLocalBounds().reduced (24).removeFromBottom (24), juce::Justification::centredLeft, true);
}

void ModuleEditorOverlay::editSteps (juce::Point<float> pt, bool start, bool erase)
{
    const auto r = stepArea();
    if (start && ! r.contains (pt)) return;
    const juce::ScopedLock lock (proc.patchLock);
    auto* node = proc.patch.find (nodeId);
    if (! node || node->type != "step_seq") return;
    auto& seq = *node->node;
    const int index = std::clamp ((int) ((pt.x - r.getX()) * 16.0f / r.getWidth()), 0, 15);
    if (start)
    {
        proc.pushUndo ("Draw step sequence");
        stepLane = pt.y >= r.getBottom() - 30.0f ? 2 : 1;
        stepErase = erase || (stepLane == 2 && seq.pi (21 + index) != 0);
        previousDrawStep = index;
        previousDrawValue = stepLane == 1 ? seq.p (5 + index) : 0.0f;
    }
    const float value = stepLane == 2 ? (stepErase ? 0.0f : 1.0f)
        : stepErase ? 0.0f : juce::jlimit (-1.0f, 1.0f, 1.0f - 2.0f * (pt.y - r.getY()) / std::max (1.0f, r.getHeight() - 42.0f));
    const int lo = std::min (previousDrawStep, index), hi = std::max (previousDrawStep, index);
    for (int i = lo; i <= hi; ++i)
    {
        const float t = hi == lo ? 1.0f : (float) (i - previousDrawStep) / (float) (index - previousDrawStep);
        seq.setParam ((stepLane == 2 ? 21 : 5) + i, stepLane == 2 ? value : sg::lerpf (previousDrawValue, value, t));
    }
    previousDrawStep = index;
    previousDrawValue = value;
    repaint();
}

juce::Rectangle<float> ModuleEditorOverlay::envelopeGraphArea() const
{
    auto area = getLocalBounds().reduced (20, 0).withTrimmedTop(editorBodyTop).withTrimmedBottom(30).toFloat();
    if (envelopeParams != nullptr && envelopeParams->isVisible()) area.setBottom ((float) envelopeParams->getY() - 6.0f);
    return area;
}

juce::Rectangle<int> ModuleEditorOverlay::curveWorkspace() const
{
    auto body = getLocalBounds().reduced(14,0).withTrimmedTop(editorBodyTop).withTrimmedBottom(30);
    if (genericParams->isVisible()) body.setBottom(juce::jmax(body.getY(),genericParams->getY()-8));
    return body;
}

juce::Rectangle<float> ModuleEditorOverlay::responsePanel() const
{
    auto body = curveWorkspace().toFloat();
    return body.removeFromTop(body.getHeight()*0.4f).withTrimmedBottom(8.0f);
}

void ModuleEditorOverlay::drawOnResponse (juce::Point<float> pt, bool start)
{
    const auto a = responsePlot();
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* sf = n ? dynamic_cast<sg::SpectralFilterNode*> (n->node.get()) : nullptr;
    if (sf == nullptr) return;
    using SF = sg::SpectralFilterNode;
    const int target = drawRez ? 1 : 0;
    if (start)
    {
        // switch the filter (or the rez) to its drawable shape and sample the current curve densely
        if (! drawRez && sf->pi (SF::pMode) != 7) sf->setParam (SF::pMode, 7.0f);
        if (drawRez)
        {
            if (sf->pi (SF::pRezMode) != 3) sf->setParam (SF::pRezMode, 3.0f);
            if (sf->p (SF::pRezAmt) < 1.0f) sf->setParam (SF::pRezAmt, 12.0f);
        }
        const auto cur = sf->getCurve (target);
        drawVals.assign (129, 0.0f);
        for (int i = 0; i <= 128; ++i) drawVals[(size_t) i] = cur.eval ((float) i / 128.0f);
        lastDrawCx = -1.0f;
        ++proc.patchVersion;
    }
    if (drawVals.size() != 129) return;
    // Both custom curves use the same fixed logarithmic axis as the plot.
    const float cx = juce::jlimit (0.0f, 1.0f, (pt.x - a.getX()) / a.getWidth());
    float v;
    if (! drawRez)
    {
        const float db = 24.0f - (pt.y - a.getY()) / a.getHeight() * 84.0f;        // the response view spans +24 .. -60 dB
        v = db <= -59.0f ? 0.0f : std::sqrt (sg::dbToGain (juce::jmin (0.0f, db)));  // gain = curve^2
    }
    else
    {
        const float db = juce::jmax (0.0f, 24.0f - (pt.y - a.getY()) / a.getHeight() * 84.0f);
        const float maximumBoost = sg::dbToGain (sf->p (SF::pRezAmt)) - 1.0f;
        v = (sg::dbToGain (db) - 1.0f) / std::max (1e-6f, maximumBoost);
    }
    v = juce::jlimit (0.0f, 1.0f, v);
    auto put = [this] (float x, float val) { const int i = (int) std::lround (x * 128.0f); if (i >= 0 && i <= 128) drawVals[(size_t) i] = val; };
    if (lastDrawCx < 0.0f) put (cx, v);
    else
    {
        // fill every curve sample between the previous and this mouse position
        const int i0 = (int) std::lround (lastDrawCx * 128.0f), i1 = (int) std::lround (cx * 128.0f);
        const int step = i1 >= i0 ? 1 : -1;
        for (int i = i0; ; i += step)
        {
            const float t = i1 == i0 ? 1.0f : (float) (i - i0) / (float) (i1 - i0);
            if (i >= 0 && i <= 128) drawVals[(size_t) i] = lastDrawV + (v - lastDrawV) * t;
            if (i == i1) break;
        }
    }
    lastDrawCx = cx; lastDrawV = v;
    sg::Curve c;
    for (int i = 0; i <= 128; ++i) c.pts.push_back ({ (float) i / 128.0f, drawVals[(size_t) i], 0.0f });
    c.sanitize();
    sf->setCurve (target, c);
    if (curveIndex == target) curveEd.setCurve (c);
    repaint();
}

void ModuleEditorOverlay::applyDrawOp (int op)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* sf = n ? dynamic_cast<sg::SpectralFilterNode*> (n->node.get()) : nullptr;
    if (sf == nullptr) return;
    proc.pushUndo ("draw");
    const int target = drawRez ? 1 : 0;
    std::vector<float> v (129);
    const auto cur = sf->getCurve (target);
    for (int i = 0; i <= 128; ++i) v[(size_t) i] = op == 2 ? (drawRez ? 0.0f : 1.0f) : cur.eval ((float) i / 128.0f);
    if (op == 1)
        for (int pass = 0; pass < 3; ++pass)
        {
            auto w = v;
            for (int i = 1; i < 128; ++i) w[(size_t) i] = 0.25f * v[(size_t) i - 1] + 0.5f * v[(size_t) i] + 0.25f * v[(size_t) i + 1];
            v = w;
        }
    sg::Curve c;
    if (op == 2) c.pts = { { 0.0f, v[0], 0.0f }, { 1.0f, v[0], 0.0f } };
    else for (int i = 0; i <= 128; ++i) c.pts.push_back ({ (float) i / 128.0f, v[(size_t) i], 0.0f });
    c.sanitize();
    sf->setCurve (target, c);
    if (curveIndex == target) curveEd.setCurve (c);
    ++proc.patchVersion;
    repaint();
}

void ModuleEditorOverlay::drawResponse (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setColour (col::panel); g.fillRoundedRectangle (r, 6.0f);
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* sf = n ? dynamic_cast<sg::SpectralFilterNode*> (n->node.get()) : nullptr;
    if (! sf) return;
    auto a = r.reduced (10.0f, 14.0f);
    g.setFont (uiFont (10.0f));
    for (float db : { 24.0f, 12.0f, 0.0f, -12.0f, -24.0f, -48.0f })
    {
        const float y = a.getY() + (24.0f - db) / 84.0f * a.getHeight();
        g.setColour (db == 0.0f ? col::outline.brighter (0.3f) : col::grid.brighter (0.15f));
        g.drawHorizontalLine ((int) y, a.getX(), a.getRight());
        g.setColour (col::textDim); g.drawText (juce::String ((int) db) + " dB", (int) a.getX(), (int) y - 12, 50, 12, juce::Justification::left);
    }
    for (float f : { 100.0f, 1000.0f, 10000.0f })
    {
        const float x = a.getX() + a.getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
        g.setColour (col::grid.brighter (0.15f)); g.drawVerticalLine ((int) x, a.getY(), a.getBottom());
        g.setColour (col::textDim); g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + " kHz" : juce::String ((int) f) + " Hz", (int) x + 3, (int) a.getBottom() - 12, 60, 12, juce::Justification::left);
    }
    juce::Path p, fill;
    const int N = (int) a.getWidth();
    for (int i = 0; i <= N; i += 2)
    {
        const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) N);
        const float db = juce::jlimit (-60.0f, 24.0f, sg::gainToDb (sf->responseGain (hz, 60.0f)));
        const float x = a.getX() + (float) i, y = a.getY() + (24.0f - db) / 84.0f * a.getHeight();
        if (i == 0) { p.startNewSubPath (x, y); fill.startNewSubPath (x, a.getBottom()); fill.lineTo (x, y); } else { p.lineTo (x, y); fill.lineTo (x, y); }
    }
    fill.lineTo (a.getRight(), a.getBottom()); fill.closeSubPath();
    const auto c = categoryColour (sg::Category::Filter);
    g.setGradientFill (juce::ColourGradient (c.withAlpha (0.35f), a.getX(), a.getY(), c.withAlpha (0.0f), a.getX(), a.getBottom(), false));
    g.fillPath (fill);
    g.setColour (c); g.strokePath (p, juce::PathStrokeType (2.0f));
    g.setColour (col::text); g.setFont (uiFont (11.0f, true));
    g.drawText ("RESPONSE  (filter x rez x tilt, note C4)", r.reduced (10.0f, 2.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (10.5f));
    g.drawText (drawRez ? "Draw resonance   |   Rez Freq blends 0–100%" : "Draw filter   |   Cutoff blends 0–100%",
                r.reduced (10.0f, 2.0f).removeFromTop (14.0f), juce::Justification::centredRight);
}

// v57: the sample waveform as the Sampler draws it (rainbow sweep, L above R), cached; shared by Sampler and Granular
void ModuleEditorOverlay::drawSampleWave (juce::Graphics& g, const sg::SampleData* sd, juce::Rectangle<float> a)
{
    if (waveSampleId != sd->id || waveFor != sd || waveW != (int) a.getWidth() || cachedWaveZoom != sampleZoom || cachedWaveStart != sampleViewStart)
    {
        waveFor = sd; waveSampleId = sd->id; waveW = (int) a.getWidth(); cachedWaveZoom = sampleZoom; cachedWaveStart = sampleViewStart;
        waveImage = juce::Image (juce::Image::ARGB, juce::jmax (1, waveW), juce::jmax (1, (int) a.getHeight()), true);
        juce::Graphics wg (waveImage);
        const int len = sd->length(); const float h = (float) waveImage.getHeight();
        const double viewSpan = 1.0 / (double) juce::jmax (1.0f, sampleZoom);
        const int viewStart = juce::jlimit (0, len - 1, (int) std::floor ((double) sampleViewStart * (len - 1)));
        const int viewEnd = juce::jlimit (viewStart + 1, len, (int) std::ceil (((double) sampleViewStart + viewSpan) * (len - 1)));
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto& d = sd->ch[ch].empty() ? sd->ch[0] : sd->ch[ch];
            const float cy = h * (ch == 0 ? 0.27f : 0.73f), amp = h * 0.22f;
            for (int x = 0; x < waveW; ++x)
            {
                const int i0 = viewStart + (int) ((int64_t) x * (viewEnd - viewStart) / waveW);
                const int i1 = std::min (viewEnd, std::max (i0 + 1, viewStart + (int) ((int64_t) (x + 1) * (viewEnd - viewStart) / waveW)));
                float mn = 0, mx = 0;
                for (int i = i0; i < i1; i += std::max (1, (i1 - i0) / 64)) { mn = std::min (mn, d[(size_t) i]); mx = std::max (mx, d[(size_t) i]); }
                wg.setColour (juce::Colour::fromHSV (0.55f + 0.28f * std::sin ((float) x / (float) juce::jmax (1, waveW) * juce::MathConstants<float>::twoPi), 0.72f, 0.96f, 0.95f));
                wg.drawVerticalLine (x, cy - mx * amp, cy - mn * amp + 1.0f);
            }
        }
    }
    g.drawImageAt (waveImage, (int) a.getX(), (int) a.getY());
}

void ModuleEditorOverlay::drawSampler (juce::Graphics& g)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
    if (! sm) return;
    const auto* sd = sm->uiSample();
    auto a = waveArea();
    g.setColour (col::panel); g.fillRoundedRectangle (a, 6.0f);
    if (sd == nullptr || sd->length() == 0)
    {
        g.setColour (col::textDim); g.setFont (uiFont (15.0f));
        g.drawText ("Drop an audio file here or on the module, or press 'Load audio...'", a, juce::Justification::centred);
        return;
    }
    drawSampleWave (g, sd, a);
    auto xOf = [&] (float v) { return sampleXAtPosition (v, a); };
    const int loop = sm->pi (sg::SamplerNode::pLoop);
    if (loop > 0)
    {
        const float x0 = xOf (sm->p (sg::SamplerNode::pLoopStart)), x1 = xOf (sm->p (sg::SamplerNode::pLoopEnd));
        g.setColour (col::accent2.withAlpha (0.12f)); g.fillRect (juce::Rectangle<float> (x0, a.getY(), x1 - x0, a.getHeight()));
    }
    struct M { int param; juce::Colour c; const char* name; };
    const M ms[] = { { sg::SamplerNode::pStart, juce::Colour (0xff1dd1a1), "START" }, { sg::SamplerNode::pEnd, juce::Colour (0xffff6b6b), "END" },
                     { sg::SamplerNode::pLoopStart, col::accent2, "LOOP" }, { sg::SamplerNode::pLoopEnd, col::accent2, "" } };
    for (int i = 0; i < 4; ++i)
    {
        if (i >= 2 && loop == 0) continue;
        const float x = xOf (sm->p (ms[i].param));
        g.setColour (ms[i].c); g.drawLine (x, a.getY(), x, a.getBottom(), dragMarker == i ? 2.5f : 1.5f);
        g.fillRect (juce::Rectangle<float> (x - 5.0f, a.getY(), 10.0f, 10.0f));
        g.setFont (uiFont (10.0f, true)); g.drawText (ms[i].name, (int) x + 7, (int) a.getY(), 60, 12, juce::Justification::left);
    }
    for (const auto& marker : sm->uiWarpMarkers())
    {
        const float x = xOf (marker.target);
        if (x < a.getX() - 5.0f || x > a.getRight() + 5.0f) continue;
        const auto mc = juce::Colour::fromHSV (0.80f, 0.78f, 1.0f, 0.95f);
        g.setColour (mc.withAlpha (0.18f)); g.drawLine (x, a.getY() + 12.0f, x, a.getBottom() - 10.0f, 5.0f);
        g.setColour (mc); g.drawLine (x, a.getY() + 10.0f, x, a.getBottom() - 10.0f, 1.6f);
        juce::Path diamond; diamond.addQuadrilateral (x, a.getY() + 3.0f, x + 5.0f, a.getY() + 8.0f, x, a.getY() + 13.0f, x - 5.0f, a.getY() + 8.0f);
        g.fillPath (diamond);
    }
    // beat grid (bars brighter, numbered) and the sample-accurate attacks, from the warp analysis
    const auto* wi = sm->uiWarp();
    const double lenS = (double) std::max (1, sd->length() - 1);
    const double userBpm = sm->p (sg::SamplerNode::pBpm);
    {   // tempo badge, visible as soon as the sample is analysed (top-right of the waveform)
        const auto ws0 = sm->warpState();
        // v54: the big value is the playback tempo - it follows the BPM knob (speed x the sample's own tempo)
        const double srcBpm = userBpm > 0.5 ? userBpm : (wi != nullptr && wi->sampleId != 0 ? wi->beat.bpm : 0.0);
        const double shownBpm = srcBpm > 0.0 ? srcBpm * sm->p (sg::SamplerNode::pSpeed) : 0.0;
        const juce::String big = shownBpm > 0.0 ? juce::String (shownBpm, 1) : (ws0 == sg::SamplerNode::WarpState::Analysing ? juce::String ("...") : juce::String::fromUTF8 ("\xe2\x80\x94"));
        auto badge = badgeBpm;
        if (! badge.isEmpty())
        {
            g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (badge, 6.0f);
            g.setColour (col::accent.withAlpha (0.6f)); g.drawRoundedRectangle (badge.reduced (0.5f), 6.0f, 1.0f);
            g.setColour (col::accent); g.setFont (uiFont (17.0f, true));
            g.drawText (big + (shownBpm > 0.0 ? " BPM" : ""), badge, juce::Justification::centred);   // v56: no small caption
            // v29.22 detected groove (automatic): swing / dotted / triplets / 32nds, under the tempo badge
            if (wi != nullptr && wi->sampleId != 0 && wi->groove.hits > 0)
            {
                g.setFont (uiFont (10.5f)); g.setColour (col::accent.withAlpha (0.85f));
                g.drawText (juce::String (wi->groove.describe()), badge.translated (-60.0f, badge.getHeight() + 1.0f).withWidth (badge.getWidth() + 120.0f).withHeight (13.0f),
                            juce::Justification::centred, true);
            }

        }
    }
    if (wi != nullptr && wi->sampleId != 0)
    {   // key badge (global key, confidence and the material's tuning) under the tempo badge
        const auto& K = wi->keys;
        auto kb = badgeKey;
        if (! kb.isEmpty()) {
        g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (kb, 6.0f);
        const auto kc = juce::Colour (0xfffeca57);
        g.setColour (kc.withAlpha (0.6f)); g.drawRoundedRectangle (kb.reduced (0.5f), 6.0f, 1.0f);
        g.setColour (kc); g.setFont (uiFont (17.0f, true));
        g.drawText (K.key >= 0 ? juce::String (sg::keydetect::keyName (K.key)) : juce::String::fromUTF8 ("\xe2\x80\x94"), kb, juce::Justification::centred);
        }
    }
    if (sd->id != 0)
    {   // v48 live formant view under the key badge: the sample's average spectral envelope (dim) and where the
        // formant engine moves it now (Pitch, Keep formants, Formant Shift and Formant Amt), redrawn in real time
        constexpr int nB = 72; constexpr double fLo = 80.0, fHi = 12000.0;
        if (formantSpectrumFor != sd->id || formantSpectrum.size() != (size_t) nB)
        {
            formantSpectrumFor = sd->id;
            formantSpectrum.assign ((size_t) nB, 0.0f);
            constexpr int M = 2048;
            const int len = sd->length();
            const int frames = juce::jlimit (1, 160, len / M);
            std::vector<std::complex<float>> b ((size_t) M);
            std::vector<double> acc ((size_t) (M / 2), 0.0);
            for (int f = 0; f < frames; ++f)
            {
                const int st = len > M ? (int) ((long long) f * (len - M) / std::max (1, frames - 1)) : 0;
                for (int i = 0; i < M; ++i)
                {
                    const int idx = st + i;
                    float v = idx < len ? sd->ch[0][(size_t) idx] : 0.0f;
                    if (! sd->ch[1].empty() && idx < (int) sd->ch[1].size()) v = 0.5f * (v + sd->ch[1][(size_t) idx]);
                    const float w = 0.5f - 0.5f * std::cos ((float) sg::kTwoPi * (float) i / (float) M);
                    b[(size_t) i] = { v * w, 0.0f };
                }
                sg::FFT::get (M).perform (b.data(), false);
                for (int k = 0; k < M / 2; ++k) acc[(size_t) k] += (double) std::norm (b[(size_t) k]);
            }
            const double binHz = sd->sampleRate / (double) M;
            for (int j = 0; j < nB; ++j)
            {   // log-spaced bands, each the peak-ish (power mean) of its bins: an envelope, not single harmonics
                const double f0 = fLo * std::pow (fHi / fLo, (double) j / nB), f1 = fLo * std::pow (fHi / fLo, (double) (j + 1) / nB);
                const int k0 = juce::jlimit (1, M / 2 - 1, (int) (f0 / binHz)), k1 = juce::jlimit (k0 + 1, M / 2, (int) std::ceil (f1 / binHz));
                double e = 1.0e-12; for (int k = k0; k < k1; ++k) e = std::max (e, acc[(size_t) k]);
                formantSpectrum[(size_t) j] = (float) (10.0 * std::log10 (e));
            }
            std::vector<float> sm2 (formantSpectrum);   // gentle smoothing across bands
            for (int j = 0; j < nB; ++j)
            {
                double t = 0, wsum = 0;
                for (int d = -2; d <= 2; ++d) { const int q = juce::jlimit (0, nB - 1, j + d); const double w = 3 - std::abs (d); t += w * sm2[(size_t) q]; wsum += w; }
                formantSpectrum[(size_t) j] = (float) (t / wsum);
            }
        }
        const double pitchSt = sm->p (sg::SamplerNode::pTune) + sm->p (sg::SamplerNode::pFine) / 100.0;
        const bool keep = sm->p (sg::SamplerNode::pFormants) > 0.5f;
        const double fShift = sm->p (sg::SamplerNode::pFormantShift), fAmt = sm->p (sg::SamplerNode::pFormantAmt);
        const bool warpOn = sm->p (sg::SamplerNode::pWarp) > 0.5f;
        // how far (in semitones) the envelope moves: without the engine it follows the pitch; with it, it moves by
        // the Formant Shift (Keep on) or pitch + shift (Keep off), blended by Formant Amt
        const double freeSt = warpOn ? pitchSt : 0.0;
        const bool engine = warpOn && fAmt > 1.0e-3 && ((keep && std::abs (pitchSt) > 1.0e-3) || std::abs (fShift) > 1.0e-3);
        const double targetSt = keep ? fShift : pitchSt + fShift;
        const double moveSt = engine ? freeSt + fAmt * (targetSt - freeSt) : freeSt;
        auto fb = badgeFormant;
        if (! fb.isEmpty()) {
        g.setColour (juce::Colour (0xff151a22).withAlpha (0.92f)); g.fillRoundedRectangle (fb, 7.0f);
        const auto fc = juce::Colour (0xffa29bfe);
        g.setColour (fc.withAlpha (engine ? 0.75f : 0.35f)); g.drawRoundedRectangle (fb.reduced (0.5f), 7.0f, 1.0f);
        auto plot = fb.reduced (5.0f, 3.0f);
        float mx = -1.0e9f; for (float v : formantSpectrum) mx = std::max (mx, v);
        auto yOfDb = [&] (double db) { return plot.getBottom() - (float) juce::jlimit (0.0, 1.0, (db - (mx - 60.0)) / 60.0) * plot.getHeight(); };
        auto envAt = [&] (double pos) {   // pos in band units, linear interpolation, clamped
            pos = juce::jlimit (0.0, (double) nB - 1.0, pos);
            const int i0 = (int) pos; const int i1 = std::min (nB - 1, i0 + 1); const double t = pos - i0;
            return (1.0 - t) * formantSpectrum[(size_t) i0] + t * formantSpectrum[(size_t) i1];
        };
        const double bandsPerSt = (double) nB / (12.0 * std::log2 (fHi / fLo));
        juce::Path orig, moved;
        for (int x = 0; x <= (int) plot.getWidth(); ++x)
        {
            const double pos = (double) x / plot.getWidth() * (nB - 1);
            const float px = plot.getX() + (float) x;
            const float y0 = yOfDb (envAt (pos)), y1 = yOfDb (envAt (pos - moveSt * bandsPerSt));
            if (x == 0) { orig.startNewSubPath (px, y0); moved.startNewSubPath (px, y1); }
            else { orig.lineTo (px, y0); moved.lineTo (px, y1); }
        }
        g.setColour (col::textDim.withAlpha (0.45f)); g.strokePath (orig, juce::PathStrokeType (1.0f));
        juce::Path fill (moved); fill.lineTo (plot.getRight(), plot.getBottom()); fill.lineTo (plot.getX(), plot.getBottom()); fill.closeSubPath();
        g.setColour (fc.withAlpha (0.16f)); g.fillPath (fill);
        g.setColour (fc); g.strokePath (moved, juce::PathStrokeType (1.5f));
        }
    }
    if (wi != nullptr && wi->sampleId != 0)
    {
        float lastLabelX = -1e9f;
        for (size_t oi = 0; oi < wi->onsets.size(); ++oi)
        {
            const double o = wi->onsets[oi];
            const float x = xOf ((float) (o / lenS));
            g.setColour (juce::Colour (0xffa29bfe).withAlpha (0.55f));
            g.drawLine (x, a.getBottom() - 9.0f, x, a.getBottom(), 1.2f);
            // the note of each hit (and its key, when there is room) just above the attack tick
            if (oi < wi->keys.segNote.size() && wi->keys.segNote[oi] >= 0 && x > a.getX() && x < a.getRight() - 20.0f && x - lastLabelX > 26.0f)
            {
                const bool room = x - lastLabelX > 62.0f;
                const juce::String lbl = room && wi->keys.segKey[oi] >= 0 ? juce::String (sg::keydetect::keyName (wi->keys.segKey[oi]))
                                                                          : juce::String (sg::keydetect::pitchName (wi->keys.segNote[oi]));
                g.setFont (uiFont (9.5f, true));
                g.setColour (juce::Colour (0xfffeca57).withAlpha (0.35f + 0.6f * juce::jlimit (0.0f, 1.0f, wi->keys.segConf[oi] + 0.3f)));
                g.drawText (lbl, juce::Rectangle<float> (x + 2.0f, a.getBottom() - 22.0f, room ? 58.0f : 24.0f, 12.0f), juce::Justification::centredLeft, false);
                lastLabelX = x;
            }
        }
        double period = wi->beat.period, first = wi->beat.firstBeat;
        if (userBpm > 0.5 && wi->beat.bpm > 0) { period = wi->beat.period * wi->beat.bpm / userBpm; }
        if (period > 1.0)
        {
            int bi = 0;
            for (double t = first; t <= lenS + 0.5; t += period, ++bi)
            {
                const float x = xOf ((float) (t / lenS));
                const bool bar = bi % 4 == 0;
                g.setColour (juce::Colours::white.withAlpha (bar ? 0.28f : 0.10f));
                g.drawVerticalLine ((int) x, a.getY() + (bar ? 0.0f : 14.0f), a.getBottom() - 10.0f);
                if (bar) { g.setFont (uiFont (9.5f, true)); g.drawText (juce::String (bi / 4 + 1), (int) x + 3, (int) a.getBottom() - 22, 24, 11, juce::Justification::left); }
            }
        }
    }
    // slices: numbered, with the key that plays each one
    if (const auto* tb = sm->uiSlices(); tb != nullptr && tb->count > 0 && tb->sampleId == sd->id)
    {
        const int key0 = sm->pi (sg::SamplerNode::pSliceKey);
        for (int k = 0; k < tb->count; ++k)
        {
            const float x0 = xOf ((float) (tb->starts[(size_t) k] / lenS));
            const float x1 = xOf ((float) ((k + 1 < tb->count ? tb->starts[(size_t) k + 1] : tb->end) / lenS));
            g.setColour ((k % 2 ? juce::Colour (0xffff9f43) : juce::Colour (0xfffeca57)).withAlpha (0.07f));
            g.fillRect (juce::Rectangle<float> (x0, a.getY() + 14.0f, juce::jmax (1.0f, x1 - x0), a.getHeight() - 14.0f));
            g.setColour (juce::Colour (0xffff9f43).withAlpha (0.9f));
            g.drawLine (x0, a.getY() + 14.0f, x0, a.getBottom(), 1.3f);
            if (x1 - x0 > 26.0f)
            {
                g.setFont (uiFont (9.5f, true));
                g.drawText (juce::String (k + 1) + (x1 - x0 > 60.0f ? "  " + juce::MidiMessage::getMidiNoteName (key0 + k, true, true, 4) : juce::String()),
                            juce::Rectangle<float> (x0 + 3.0f, a.getY() + 15.0f, x1 - x0 - 4.0f, 12.0f), juce::Justification::centredLeft, true);
            }
        }
    }
    // The focused voice gives a stable playhead while multiple notes are sounding.
    {
        const float hv = sm->uiPlayhead();
        if (hv >= 0.0f)
        {
            g.setColour (juce::Colour (0xff8fd9ff).withAlpha (0.9f));
            const float x = xOf (hv);
            g.drawLine (x, a.getY(), x, a.getBottom(), 1.4f);
            g.fillEllipse (x - 3.0f, a.getY() - 3.0f, 6.0f, 6.0f);
        }
        if (sm->pi (sg::SamplerNode::pEngine) == 1)
            for (int k = 0; k < sg::SamplerNode::kGrainView; ++k)
            {
                const float gv = sm->uiGrain (k);
                if (gv < 0.0f) continue;
                g.setColour (juce::Colour (0xff54a0ff).withAlpha (0.8f));
                g.fillEllipse (xOf (gv) - 2.5f, a.getCentreY() - 2.5f + (float) ((k * 37) % 21 - 10) * a.getHeight() * 0.03f, 5.0f, 5.0f);
            }
    }
    if (pencilDrag && pencilStroke.size() > 1)
    {
        juce::Path pp; pp.startNewSubPath (pencilStroke[0]);
        for (size_t k = 1; k < pencilStroke.size(); ++k) pp.lineTo (pencilStroke[k]);
        g.setColour (juce::Colour (0xfffeca57)); g.strokePath (pp, juce::PathStrokeType (2.0f));
    }
    if (dropHover)
    {
        g.setColour (col::accent.withAlpha (0.18f)); g.fillRoundedRectangle (a, 6.0f);
        g.setColour (col::accent); g.drawRoundedRectangle (a.reduced (1.0f), 6.0f, 2.0f);
        g.setFont (uiFont (16.0f, true)); g.drawText ("Drop to load into the sampler", a, juce::Justification::centred);
    }
    // status line
    juce::String warpTxt;
    const auto ws = sm->warpState();
    if (ws == sg::SamplerNode::WarpState::Analysing) warpTxt = "analysing (partials, attacks, tempo)...";
    else if (wi != nullptr)
    {
        const double bpm = userBpm > 0.5 ? userBpm : wi->beat.bpm;
        warpTxt = bpm > 0 ? juce::String (bpm, 3) + " BPM" + (userBpm > 0.5 ? " (set)" : wi->beat.loopSnapped ? " (detected, loop of " + juce::String (wi->beat.beatsInSample) + " beats)" : " (detected)")
                          : juce::String ("no steady tempo");
        warpTxt << "   |   " << (int) wi->onsets.size() << " attacks, " << wi->tracks << " partials (" << juce::String (juce::roundToInt (100.0 * wi->sineShare)) << " % tonal)";
    }
    else warpTxt = "tempo: -";
    warpTxt = juce::String (sm->pi (sg::SamplerNode::pWarp) == 3 ? "WARP: One Shot (Spectral)" : sm->pi (sg::SamplerNode::pWarp) == 2 ? "WARP: Granular" : sm->pi (sg::SamplerNode::pWarp) == 1 ? "WARP: Stretch" : "WARP: Off") + "   |   " + warpTxt;
    g.setColour (col::textDim); g.setFont (uiFont (12.0f));
    g.drawText (juce::String (sd->name) + "   |   " + juce::String ((double) sd->length() / sd->sampleRate, 2) + " s @ " + juce::String ((int) sd->sampleRate)
                + " Hz   |   root " + juce::MidiMessage::getMidiNoteName (sm->pi (sg::SamplerNode::pRoot), true, true, 4)
                + (sm->detectedRoot() >= 0.0f ? " (detected " + juce::MidiMessage::getMidiNoteName ((int) std::lround (sm->detectedRoot()), true, true, 4)
                      + juce::String::formatted (" %+d ct)", (int) std::lround ((sm->detectedRoot() - std::round (sm->detectedRoot())) * 100.0f)) : juce::String())
                + "   |   " + warpTxt + "   |   wheel: zoom  -  click: add beat warp marker  -  double-click: remove",
                getLocalBounds().reduced (16).removeFromBottom (18), juce::Justification::centredLeft);
}

void ModuleEditorOverlay::drawResynth (juce::Graphics& g)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* rs = n ? dynamic_cast<sg::ResynthNode*> (n->node.get()) : nullptr;
    if (! rs) return;
    const auto* d = rs->uiData();
    auto a = waveArea();
    g.setColour (col::panel); g.fillRoundedRectangle (a, 6.0f);
    if (d == nullptr || d->numFrames == 0) return;
    if (specFor != d)
    {
        specFor = d;
        specImage = juce::Image (juce::Image::RGB, d->numFrames, sg::ResynthData::S, true);
        for (int f = 0; f < d->numFrames; ++f)
            for (int s = 0; s < sg::ResynthData::S; ++s)
            {
                const float v = d->spec[(size_t) f * sg::ResynthData::S + (size_t) s];
                const auto c = juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, std::pow (v, 1.3f), 1.0f);
                specImage.setPixelAt (f, sg::ResynthData::S - 1 - s, c);
            }
    }
    g.drawImage (specImage, a, juce::RectanglePlacement::stretchToFit);
    // f0 track
    juce::Path f0;
    for (int f = 0; f < d->numFrames; ++f)
    {
        const float x = a.getX() + a.getWidth() * (float) f / (float) juce::jmax (1, d->numFrames - 1);
        const float y = a.getBottom() - a.getHeight() * std::log (d->f0[(size_t) f] / 30.0f) / std::log (600.0f);
        if (f == 0) f0.startNewSubPath (x, y); else f0.lineTo (x, y);
    }
    g.setColour (juce::Colours::white.withAlpha (0.6f)); g.strokePath (f0, juce::PathStrokeType (1.2f));
    const float ph = rs->uiPlayhead();
    if (ph >= 0.0f) { const float x = a.getX() + ph * a.getWidth(); g.setColour (col::select); g.drawLine (x, a.getY(), x, a.getBottom(), 2.0f); }
    const float pos = rs->p (sg::ResynthNode::pPosition);
    g.setColour (col::accent2); g.drawVerticalLine ((int) (a.getX() + pos * a.getWidth()), a.getY(), a.getBottom());
    g.setColour (col::textDim); g.setFont (uiFont (12.0f));
    g.drawText (juce::String (d->name) + "   |   " + juce::String (d->duration, 2) + " s, " + juce::String (d->numFrames) + " frames, 128 harmonics + 24 noise bands"
                + "   |   detected root " + juce::MidiMessage::getMidiNoteName ((int) std::lround (d->rootPitch), true, true, 4)
                + (rs->uiDataB() && rs->uiDataB()->numFrames > 0 ? "   |   B: " + juce::String (rs->uiDataB()->name) + " (morph " + juce::String ((int) std::lround (rs->p (sg::ResynthNode::pMorph) * 100)) + "%)" : juce::String())
                + "   |   mode: " + (rs->p (sg::ResynthNode::pMode) > 0.5f ? "partials" : "harmonic")
                + "   |   white = pitch track, orange = start", getLocalBounds().reduced (16).removeFromBottom (18), juce::Justification::centredLeft);
}

void ModuleEditorOverlay::drawGranular (juce::Graphics& g)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    auto* gr = n ? dynamic_cast<sg::GranularNode*> (n->node.get()) : nullptr;
    if (gr == nullptr) return;
    const auto a = waveArea();
    g.setColour (col::panel); g.fillRoundedRectangle (a, 7.0f);
    auto plot = a.reduced (12.0f, 18.0f);
    g.setColour (col::grid); g.drawHorizontalLine ((int) plot.getCentreY(), plot.getX(), plot.getRight());
    const auto* sd = gr->uiSample();
    if (gr->pi (0) != 1 || sd == nullptr || sd->length() <= 1)
    {
        if (dropHover)
        {
            g.setColour (col::accent.withAlpha (0.14f)); g.fillRoundedRectangle (plot, 8.0f);
            g.setColour (col::accent); g.setFont (uiFont (17.0f, true));
            g.drawText ("DROP AUDIO TO LOAD SAMPLE", plot, juce::Justification::centred);
            return;
        }
        g.setColour (col::accent); g.setFont (uiFont (15.0f, true));
        g.drawText ("LIVE INPUT  -  spectral grains are captured from the connected signal", plot.removeFromTop (plot.getHeight() * 0.58f), juce::Justification::centred);
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawText ("Connect audio, play a note, or load a sample to inspect its waveform.", plot, juce::Justification::centred);
        return;
    }
    const int len = sd->length(), width = juce::jmax (1, (int) plot.getWidth());
    const float viewSpan = 1.0f / juce::jmax (1.0f, sampleZoom);
    const float viewEnd = sampleViewStart + viewSpan;
    const float laneH = plot.getHeight() * 0.45f;
    drawSampleWave (g, sd, plot);      // v57: same look as the Sampler
    if (gr->pi (16) == 2)
    {
        const int stt = gr->stretchState();
        g.setColour (juce::Colour (0xff151a22).withAlpha (0.9f));
        auto tag = juce::Rectangle<float> (plot.getRight() - 210.0f, plot.getY() + 4.0f, 204.0f, 22.0f);
        g.fillRoundedRectangle (tag, 5.0f);
        g.setColour (stt == 2 ? col::accent : juce::Colour (0xfffeca57)); g.setFont (uiFont (11.0f, true));
        g.drawText (stt == 2 ? "STRETCH  -  spectral engine" : "STRETCH  -  analysing...", tag, juce::Justification::centred);
    }
    (void) len; (void) width; (void) laneH;
    const float head = gr->uiPlayhead();
    if (head >= sampleViewStart && head <= viewEnd)
    {
        const float x = plot.getX() + (head - sampleViewStart) / viewSpan * plot.getWidth();
        g.setColour (juce::Colour (0xffffcf5c)); g.drawLine (x, plot.getY(), x, plot.getBottom(), 1.7f);
    }
    for (const auto& marker : gr->uiWarpMarkers())
    {
        if (marker.source >= sampleViewStart && marker.source <= viewEnd)
        {
            const float sx = plot.getX() + (marker.source - sampleViewStart) / viewSpan * plot.getWidth();
            const float tx = plot.getX() + (marker.target - sampleViewStart) / viewSpan * plot.getWidth();
            g.setColour (juce::Colour (0xffff8a5b).withAlpha (0.65f));
            g.drawLine (tx, plot.getY(), sx, plot.getY() + 8.0f, 1.0f);
            g.setColour (juce::Colour (0xffff8a5b));
            g.drawLine (sx, plot.getY(), sx, plot.getBottom(), 1.6f);
            juce::Path headPath; headPath.addTriangle (sx - 4.0f, plot.getY(), sx + 4.0f, plot.getY(), sx, plot.getY() + 7.0f);
            g.fillPath (headPath);
            if (std::abs (tx - sx) > 1.5f)
            {
                g.setColour (col::textDim.withAlpha (0.55f));
                for (float y = plot.getY() + 9.0f; y < plot.getBottom(); y += 7.0f)
                    g.drawLine (tx, y, tx, std::min (plot.getBottom(), y + 4.0f), 1.0f);
            }
        }
    }
    if (dropHover)
    {
        g.setColour (col::accent.withAlpha (0.18f)); g.fillRoundedRectangle (plot, 8.0f);
        g.setColour (col::text); g.setFont (uiFont (16.0f, true));
        g.drawText ("DROP AUDIO TO REPLACE SAMPLE", plot, juce::Justification::centred);
    }
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawText (juce::String (sd->name) + "   |   " + juce::String ((double) len / sd->sampleRate, 2) + " s @ " + juce::String ((int) sd->sampleRate)
                + " Hz   |   Space: play/pause  -  wheel: zoom  -  Ctrl+drag: scrub playhead  -  click: add/drag warp anchor  -  double-click: remove",
                a.reduced (12.0f).removeFromBottom (16.0f), juce::Justification::centredLeft, true);
}

juce::Rectangle<float> ModuleEditorOverlay::heroArea() const
{
    auto area = getLocalBounds().reduced(18,0).withTrimmedTop(editorBodyTop).withTrimmedBottom(30);
    const auto* params = genericParams->isVisible() ? genericParams.get() : juceDspParams.get();
    if (params->isVisible() && params->getHeight()>0)
        area.setBottom(juce::jmax(area.getY(),params->getY()-10));
    return area.toFloat();
}

// Modules without a dedicated editor: left = the module's own graph (transfer curve, response, envelope, LFO shape...)
// or its scope, right = a live monitor of what comes out (level in dB for audio, the value for control signals)
void ModuleEditorOverlay::drawHero (juce::Graphics& g)
{
    std::shared_ptr<sg::Node> node;
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* e = proc.patch.find (nodeId)) node = e->node;
    }
    if (node == nullptr) return;
    const auto acc = categoryColour (node->spec.cat);
    auto area = heroArea();
    const auto& ed=node->spec.editor;
    if (ed=="scope" || ed=="scope4" || ed=="spectrum_view" || ed=="xy_view" || ed=="eq_spectrogram" || ed=="readout")
    {
        const juce::ScopedLock lock(proc.patchLock);
        if (auto* entry=proc.patch.find(nodeId);entry && entry->node==node) {
            bool animated=false;
            drawModuleDisplay(proc,g,*entry,area,animated);
        }
        return;
    }
    const auto& gd = graphs::graphFor (node->spec);
    const auto* ring = node->displayRing();
    const auto* readout = dynamic_cast<const sg::PitchReadout*> (node.get());
    const bool hasLeft = gd.kind != graphs::Kind::None || ring != nullptr || fnPlot.isVisible() || readout != nullptr;
    const bool monitorOnly=hasLeft && node->spec.outs.empty();
    auto left = hasLeft ? area.removeFromLeft (monitorOnly?area.getWidth():area.getWidth() * 0.58f) : juce::Rectangle<float>();
    if (hasLeft && !monitorOnly) area.removeFromLeft (10.0f);
    auto card = [&] (juce::Rectangle<float> r, const juce::String& caption)
    {
        g.setColour (col::panel); g.fillRoundedRectangle (r, 8.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (r, 8.0f, 1.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText (caption, r.reduced (12.0f, 6.0f).removeFromTop (14.0f), juce::Justification::centredLeft);
        return r.reduced (12.0f, 8.0f).withTrimmedTop (16.0f);
    };
    if (readout != nullptr)                       // v33: tuner / pitch follower read-out: note name + cents needle
    {
        auto plot = card (left, "PITCH");
        const float hz = readout->uiHz();
        const bool on = readout->uiVoiced();
        if (hz <= 0.0f) { g.setColour (col::textDim); g.setFont (uiFont (12.0f)); g.drawText ("Play a note into the input", plot, juce::Justification::centred); }
        else
        {
            const float st = 69.0f + 12.0f * std::log2 (hz / 440.0f);
            const int nn = (int) std::lround (st);
            const float cents = (st - (float) nn) * 100.0f;
            static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
            const juce::String note = juce::String (names[((nn % 12) + 12) % 12]) + juce::String (nn / 12 - 1);
            const bool inTune = std::abs (cents) < 3.0f;
            const auto noteCol = ! on ? col::textDim : inTune ? col::accent : (std::abs (cents) < 15.0f ? col::warn : col::error);
            auto top = plot.removeFromTop (plot.getHeight() * 0.55f);
            g.setColour (noteCol); g.setFont (uiFont (juce::jmin (64.0f, top.getHeight() * 0.8f), true));
            g.drawText (note, top, juce::Justification::centred);
            // cents scale -50..+50 with a needle
            auto sc = plot.reduced (plot.getWidth() * 0.08f, 6.0f).withHeight (juce::jmin (36.0f, plot.getHeight() * 0.5f));
            g.setColour (col::grid);
            for (int c2 = -50; c2 <= 50; c2 += 10)
            {
                const float x = sc.getX() + sc.getWidth() * (float) (c2 + 50) / 100.0f;
                g.drawVerticalLine ((int) x, sc.getY() + (c2 % 50 == 0 ? 0.0f : sc.getHeight() * 0.35f), sc.getBottom());
            }
            g.setColour (col::accent.withAlpha (0.25f)); g.fillRect (sc.getCentreX() - sc.getWidth() * 0.03f, sc.getY(), sc.getWidth() * 0.06f, sc.getHeight());
            const float nx = sc.getX() + sc.getWidth() * (juce::jlimit (-50.0f, 50.0f, cents) + 50.0f) / 100.0f;
            g.setColour (noteCol); g.fillRoundedRectangle (nx - 2.0f, sc.getY() - 4.0f, 4.0f, sc.getHeight() + 8.0f, 2.0f);
            g.setColour (col::text); g.setFont (uiFont (12.0f, true));
            g.drawText ((cents >= 0 ? "+" : "") + juce::String (cents, 1) + " ct   " + juce::String (hz, 2) + " Hz",
                        plot.withTop (sc.getBottom() + 4.0f), juce::Justification::centredTop);
        }
    }
    else if (hasLeft && ! fnPlot.isVisible())     // v33: the function graph component draws itself
    {
        if (gd.kind != graphs::Kind::None)
        {
            auto plot = card (left, node->spec.name.empty() ? juce::String ("RESPONSE") : juce::String (node->spec.name).toUpperCase());
            graphs::draw (g, plot, *node, gd, acc, -1);
        }
        else
        {
            auto plot = card (left, "SCOPE");
            constexpr int N = 1024;
            float buf[N] {};
            ring->readLatest (buf, N);
            float mx = 1.0e-4f; for (float v : buf) mx = std::max (mx, std::abs (v));
            g.setColour (col::grid); g.drawHorizontalLine ((int) plot.getCentreY(), plot.getX(), plot.getRight());
            juce::Path p;
            for (int i = 0; i < N; ++i)
            {
                const float x = plot.getX() + plot.getWidth() * (float) i / (float) (N - 1), y = plot.getCentreY() - buf[i] / mx * plot.getHeight() * 0.46f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (acc); g.strokePath (p, juce::PathStrokeType (1.6f));
        }
    }
    if (monitorOnly || specPreview.isVisible()) return;          // v33: the spectrum preview component replaces the output monitor
    auto plot = card (area, heroAudio ? "OUTPUT LEVEL" : "OUTPUT");
    if (heroHistN < 2)
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        g.drawText (heroAudio ? "Play some sound through the module" : "Waiting for the module's output", plot, juce::Justification::centred);
        return;
    }
    const int n = heroHistN, cap = (int) heroHist.size();
    auto at = [&] (int i) { return heroHist[(size_t) ((heroHistPos - n + i + cap) % cap)]; };
    float lo = heroAudio ? -72.0f : 0.0f, hi = heroAudio ? 6.0f : 0.0f;
    if (! heroAudio)
    {
        lo = hi = at (n - 1);
        for (int i = 0; i < n; ++i) { lo = std::min (lo, at (i)); hi = std::max (hi, at (i)); }
        lo = std::min (lo, 0.0f); hi = std::max (hi, 0.0f);
        if (hi - lo < 1.0e-3f) { hi += 0.5f; lo -= 0.5f; }
        const float pad = (hi - lo) * 0.08f; lo -= pad; hi += pad;
    }
    auto yOf = [&] (float v) { return plot.getBottom() - (v - lo) / (hi - lo) * plot.getHeight(); };
    g.setColour (col::grid);
    if (heroAudio) for (float d : { -60.0f, -48.0f, -36.0f, -24.0f, -12.0f, 0.0f }) g.drawHorizontalLine ((int) yOf (d), plot.getX(), plot.getRight());
    else g.drawHorizontalLine ((int) yOf (0.0f), plot.getX(), plot.getRight());
    juce::Path line, fill;
    for (int i = 0; i < n; ++i)
    {
        const float x = plot.getRight() - plot.getWidth() * (float) (n - 1 - i) / (float) (cap - 1), y = yOf (at (i));
        if (i == 0) { line.startNewSubPath (x, y); fill.startNewSubPath (x, plot.getBottom()); fill.lineTo (x, y); }
        else { line.lineTo (x, y); fill.lineTo (x, y); }
    }
    fill.lineTo (plot.getRight(), plot.getBottom()); fill.closeSubPath();
    g.setColour (acc.withAlpha (0.16f)); g.fillPath (fill);
    g.setColour (acc); g.strokePath (line, juce::PathStrokeType (1.8f));
    const float cur = at (n - 1);
    g.setColour (col::text); g.setFont (uiFont (13.0f, true));
    g.drawText (heroAudio ? (cur <= -71.9f ? juce::String ("-inf dB") : juce::String (cur, 1) + " dB") : juce::String (cur, 3),
                plot.withHeight (18.0f), juce::Justification::topRight);
}

juce::Rectangle<int> ModuleEditorOverlay::filterPreviewArea() const
{
    auto area = getLocalBounds().reduced(18,0).withTrimmedTop(editorBodyTop).withTrimmedBottom(30);
    const auto* params = genericParams->isVisible() ? genericParams.get() : juceDspParams.get();
    if (params->isVisible() && params->getHeight()>0)
        area.setBottom(juce::jmax(area.getY(),params->getY()-10));
    return area;
}

void ModuleEditorOverlay::drawFilterPreview (juce::Graphics& g)
{
    std::shared_ptr<sg::Node> source;
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId)) source = entry->node;
    }
    if (source == nullptr) return;

    constexpr int fftOrder = 14, fftSize = 1 << fftOrder, blockSize = 64;
    constexpr float impulseLevel = 0.01f;
    const auto hostRate = proc.getSampleRate();
    const float rate = hostRate > 0.0 ? (float) hostRate : 48000.0f;
    std::vector<float> params ((size_t) source->numParams());
    for (int i = 0; i < source->numParams(); ++i) params[(size_t) i] = source->p (i);
    if (rate != filterPreviewRate || params != filterPreviewParams)
    {
        filterPreviewRate = rate;
        filterPreviewParams = params;
        filterPreviewCurves.clear();
        if (auto preview = sg::Registry::get().create (source->spec.id))
        {
            for (int i = 0; i < preview->numParams(); ++i) preview->setParam (i, params[(size_t) i]);
            preview->prepare (rate);
            preview->snapSmoothing();
            preview->collectGarbage();
            const auto& spec = preview->spec;
            std::vector<std::array<float, blockSize>> inputs (2 * spec.ins.size());
            std::vector<const float*> in (inputs.size());
            std::vector<std::vector<float>> output (2 * spec.outs.size(), std::vector<float> (2 * fftSize));
            std::vector<float*> out (output.size());
            bool hasImpulse = false;
            size_t impulsePort = 0;
            for (size_t i = 0; i < spec.ins.size(); ++i)
            {
                const auto& port = spec.ins[i];
                float value = port.defValue;
                if (port.def == sg::DefSrc::NotePitch) value = 60.0f;
                else if (port.def == sg::DefSrc::Velocity) value = 0.8f;
                else if (port.def == sg::DefSrc::Constant && port.param >= 0) value = preview->p (port.param);
                const bool inject = ! hasImpulse && port.type == sg::SigType::Audio && port.param < 0;
                for (size_t ch = 0; ch < 2; ++ch)
                {
                    auto& buffer = inputs[2 * i + ch];
                    buffer.fill (value);
                    if (inject) buffer[0] += impulseLevel;
                    in[2 * i + ch] = buffer.data();
                }
                if (inject) { hasImpulse = true; impulsePort = i; }
            }
            sg::VoiceInfo voice;
            sg::GlobalInfo global;
            sg::Ctx context { blockSize, rate, 0, &voice, &global, ! spec.defaultGlobal };
            for (int offset = 0; offset < fftSize; offset += blockSize)
            {
                for (size_t i = 0; i < out.size(); ++i) out[i] = output[i].data() + offset;
                preview->process (context, in.data(), out.data());
                if (offset == 0 && hasImpulse)
                    for (size_t ch = 0; ch < 2; ++ch) inputs[2 * impulsePort + ch][0] -= impulseLevel;
            }
            const juce::dsp::FFT fft (fftOrder);
            for (size_t i = 0; i < spec.outs.size(); ++i)
            {
                if (spec.outs[i].type != sg::SigType::Audio) continue;
                auto& curve = output[2 * i];
                fft.performFrequencyOnlyForwardTransform (curve.data(), true);
                curve.resize (fftSize / 2 + 1);
                filterPreviewCurves.push_back (std::move (curve));
            }
        }
    }

    const auto area = filterPreviewArea().toFloat();
    g.setColour (col::panel);
    g.fillRoundedRectangle (area, 6.0f);
    g.setColour (col::text);
    g.setFont (uiFont (12.0f, true));
    g.drawText ("FILTER RESPONSE  |  C4, low input level", area.reduced (12.0f, 3.0f).removeFromTop (18.0f), juce::Justification::centredLeft);
    const auto plot = area.reduced (40.0f, 24.0f);
    if (plot.isEmpty()) return;
    const float maxHz = std::min (20000.0f, rate * 0.49f);
    const float logSpan = std::log (maxHz / 20.0f);
    const auto yFor = [&] (float db) { return plot.getY() + (24.0f - db) * plot.getHeight() / 84.0f; };
    g.setFont (uiFont (10.0f));
    for (int db : { -60, -48, -36, -24, -12, 0, 12, 24 })
    {
        const float y = yFor ((float) db);
        g.setColour (db == 0 ? col::outline : col::grid);
        g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
        g.setColour (col::textDim);
        g.drawText (juce::String (db), juce::Rectangle<float> (area.getX(), y - 7.0f, 35.0f, 14.0f), juce::Justification::centredRight);
    }
    for (int hz : { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 })
    {
        if ((float) hz > maxHz) continue;
        const float x = plot.getX() + plot.getWidth() * std::log ((float) hz / 20.0f) / logSpan;
        g.setColour (col::grid);
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (col::textDim);
        g.drawText (juce::String (hz), juce::Rectangle<float> (x - 20.0f, plot.getBottom(), 40.0f, 16.0f), juce::Justification::centred);
    }
    for (size_t band = 0; band < filterPreviewCurves.size(); ++band)
    {
        const auto& curve = filterPreviewCurves[band];
        juce::Path line;
        for (int x = 0; x <= (int) plot.getWidth(); ++x)
        {
            const float hz = 20.0f * std::exp (logSpan * (float) x / plot.getWidth());
            const float bin = hz * (float) fftSize / rate;
            const auto i = (size_t) bin;
            const float mag = curve[i] + (curve[i + 1] - curve[i]) * (bin - (float) i);
            const float db = std::isfinite (mag) ? juce::jlimit (-60.0f, 24.0f, sg::gainToDb (mag / impulseLevel)) : -60.0f;
            if (x == 0) line.startNewSubPath (plot.getX(), yFor (db));
            else line.lineTo (plot.getX() + (float) x, yFor (db));
        }
        g.setColour (filterPreviewCurves.size() == 1 ? categoryColour (source->spec.cat)
                     : juce::Colour::fromHSV (0.08f + 0.15f * (float) band, 0.65f, 0.95f, 1.0f));
        g.strokePath (line, juce::PathStrokeType (1.7f));
        if (filterPreviewCurves.size() > 1)
        {
            const float x = area.getRight() - 58.0f * (float) (filterPreviewCurves.size() - band);
            g.drawText ("Band " + juce::String ((int) band + 1),
                        juce::Rectangle<float> (x, area.getY() + 4.0f, 52.0f, 16.0f), juce::Justification::centred);
        }
    }
}

juce::Rectangle<float> ModuleEditorOverlay::compressorGraphArea() const
{
    return getLocalBounds().reduced (22, 0).withTrimmedTop(editorBodyTop)
        .withBottom (kind == "proeq" ? getHeight()-22 : juceDspParams->getY() - 10).toFloat();
}

juce::Rectangle<float> ModuleEditorOverlay::compressorHistoryPlot() const
{
    return compressorGraphArea().reduced (14.0f, 7.0f).withTrimmedLeft (compressorTransferArea().getWidth() + 16.0f)
        .withTrimmedTop (24.0f).withTrimmedBottom (36.0f).withTrimmedRight (54.0f);
}

// v51: square transfer-curve panel on the left of the compressor graph
juce::Rectangle<float> ModuleEditorOverlay::compressorTransferArea() const
{
    const auto a = compressorGraphArea().reduced (14.0f, 10.0f);
    const float side = std::max (0.0f, std::min (a.getHeight(), a.getWidth() * 0.32f));
    return a.withWidth (side).withSizeKeepingCentre (side, side);
}

void ModuleEditorOverlay::drawCompressorTransfer (juce::Graphics& g, juce::Rectangle<float> area)
{
    if (area.getWidth() < 40.0f) return;
    std::shared_ptr<sg::Node> comp;
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId)) comp = entry->node;
    }
    if (comp == nullptr) return;
    g.setColour (col::bg.darker (0.25f)); g.fillRoundedRectangle (area, 6.0f);
    auto plot = area.reduced (22.0f, 18.0f).withTrimmedTop (4.0f);
    const float thr = comp->p (0), ratio = comp->p (1), knee = comp->p (4), makeup = comp->p (5), range = comp->p (sg::dynamics::rangeParam);
    const int style = comp->pi (9), mode = comp->pi (sg::dynamics::modeParam);
    auto xOf = [&plot] (float db) { return plot.getX() + plot.getWidth() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); };
    auto yOf = [&plot] (float db) { return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); };
    g.setFont (uiFont (9.0f));
    for (float db : { -48.0f, -36.0f, -24.0f, -12.0f, 0.0f })
    {
        g.setColour (col::grid); g.drawHorizontalLine ((int) yOf (db), plot.getX(), plot.getRight()); g.drawVerticalLine ((int) xOf (db), plot.getY(), plot.getBottom());
        g.setColour (col::textDim);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 22.0f, yOf (db) - 6.0f, 20.0f, 12.0f), juce::Justification::centredRight);
    }
    g.setColour (col::outline); g.drawLine (xOf (-60.0f), yOf (-60.0f), xOf (6.0f), yOf (6.0f), 0.8f);
    // knee zone
    g.setColour (col::select.withAlpha (0.08f));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xOf (thr - knee * 0.5f), plot.getY(), xOf (thr + knee * 0.5f), plot.getBottom()));
    juce::Path curve;
    for (int i = 0; i <= 132; ++i)
    {
        const float in = -60.0f + 66.0f * (float) i / 132.0f;
        const float o = in + sg::dynamics::gainDb (in, thr, ratio, knee, style, mode, range) + makeup;
        if (i == 0) curve.startNewSubPath (xOf (in), yOf (o)); else curve.lineTo (xOf (in), yOf (o));
    }
    g.setColour (juce::Colour (0xff69e2cf)); g.strokePath (curve, juce::PathStrokeType (2.0f));
    const auto meter = compressorHistoryCount > 0
        ? compressorHistory[(compressorHistoryNext + compressorHistorySize - 1) % compressorHistorySize] : sg::Node::DynamicsMeter {};
    const float inDb = sg::gainToDb (std::max (1.0e-6f, meter.input));
    if (inDb > -60.0f)
    {
        const float o = inDb + meter.gain + makeup;
        g.setColour (juce::Colour (0xffffbd6d).withAlpha (0.35f)); g.drawVerticalLine ((int) xOf (inDb), yOf (o), plot.getBottom());
        g.setColour (juce::Colours::white); g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ xOf (inDb), yOf (o) }));
    }
    g.setColour (col::textDim); g.setFont (uiFont (10.0f, true));
    g.drawText ("TRANSFER  " + juce::String (ratio, 1) + ":1", area.reduced (8.0f, 4.0f), juce::Justification::topLeft);
}

juce::Rectangle<float> ModuleEditorOverlay::compressorRatioLane() const
{
    const auto plot = compressorHistoryPlot();
    return juce::Rectangle<float> (plot.getRight() + 28.0f, plot.getY(), 20.0f, plot.getHeight());
}

void ModuleEditorOverlay::drawCompressorHistory (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto inputColour = juce::Colour (0xff74a8ce);
    const auto outputColour = juce::Colour (0xff69e2cf);
    const auto gainColour = juce::Colour (0xffffbd6d);
    auto header = area.removeFromTop (24.0f);
    const auto meter = compressorHistoryCount > 0
        ? compressorHistory[(compressorHistoryNext + compressorHistorySize - 1) % compressorHistorySize] : sg::Node::DynamicsMeter {};
    g.setFont (uiFont (12.0f, true));
    auto legend = [&] (const juce::String& label, juce::Colour colour, float width)
    {
        g.setColour (colour);
        g.drawText (label, header.removeFromLeft (width), juce::Justification::centredLeft);
    };
    legend ("IN " + juce::String (std::max (-72.0f, sg::gainToDb (meter.input)), 1), inputColour, 88);
    legend ("OUT " + juce::String (std::max (-72.0f, sg::gainToDb (meter.output)), 1), outputColour, 94);
    legend ((meter.gain <= 0 ? "GR " : "GAIN +") + juce::String (meter.gain, 1) + " dB", gainColour, 112);
    const auto plot = compressorHistoryPlot();
    if (plot.isEmpty()) return;
    for (int row = 0; row <= 4; ++row)
    {
        const float y = plot.getY() + plot.getHeight() * (float) row / 4.0f;
        g.setColour (col::grid);
        g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
    }
    juce::Path input, output, gain;
    const auto levelY = [&] (float peak)
    {
        return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, (sg::gainToDb (peak) + 72.0f) / 78.0f);
    };
    const size_t first = (compressorHistoryNext + compressorHistorySize - compressorHistoryCount) % compressorHistorySize;
    for (size_t i = 0; i < compressorHistoryCount; ++i)
    {
        const auto& sample = compressorHistory[(first + i) % compressorHistorySize];
        const float x = plot.getRight() - plot.getWidth() * (float) (compressorHistoryCount - 1 - i) / (float) (compressorHistorySize - 1);
        const float y = plot.getY() + plot.getHeight() * juce::jlimit (0.0f, 1.0f, (12.0f - sample.gain) / 48.0f);
        if (i == 0)
        {
            input.startNewSubPath (x, levelY (sample.input));
            output.startNewSubPath (x, levelY (sample.output));
            gain.startNewSubPath (x, y);
        }
        else
        {
            input.lineTo (x, levelY (sample.input));
            output.lineTo (x, levelY (sample.output));
            gain.lineTo (x, y);
        }
    }
    g.setColour (inputColour.withAlpha (0.75f)); g.strokePath (input, juce::PathStrokeType (1.0f));
    g.setColour (outputColour); g.strokePath (output, juce::PathStrokeType (1.4f));
    g.setColour (gainColour); g.strokePath (gain, juce::PathStrokeType (1.8f));
    g.setColour (col::textDim);
    g.setFont (uiFont (10.0f));
    g.drawText ("LEVEL & GAIN HISTORY", area.removeFromBottom (15.0f), juce::Justification::centredLeft);
    auto gr = juce::Rectangle<float> (plot.getX(), plot.getBottom()+3.0f, plot.getWidth(), 9.0f);
    g.setColour (col::grid); g.fillRoundedRectangle (gr, 2.0f);
    g.setColour (gainColour); g.fillRoundedRectangle (gr.withTrimmedLeft (gr.getWidth() * (1.0f - juce::jlimit (0.0f, 1.0f, -meter.gain / 30.0f))), 2.0f);
}

void ModuleEditorOverlay::updateDelayControls (const sg::Node& node)
{
    const bool independent = node.pi (14) == 1;
    const bool leftTempo = node.pi (1) == 1, rightTempo = node.pi (16) == 1;
    const auto enable = [this] (int index, bool on)
    {
        if (auto* slider = juceDspParams->sliderFor (index)) slider->setEnabled (on);
        if (auto* menu = juceDspParams->comboFor (index)) menu->setEnabled (on);
    };
    enable (0, ! leftTempo);
    enable (2, leftTempo);
    enable (11, ! independent);
    enable (15, independent && ! rightTempo);
    enable (16, independent);
    enable (17, independent && rightTempo);
    enable (18, independent);
}

//------------------------------------------------------------------------------
// v51 Spectral Suppressor: analyser (input spectrum), cut per band (red, hanging from the top), focus range with handles
juce::Rectangle<float> ModuleEditorOverlay::suppressorPlot() const
{
    return compressorGraphArea().reduced (18.0f, 12.0f).withTrimmedTop (30.0f).withTrimmedBottom (18.0f);
}

void ModuleEditorOverlay::drawSuppressor (juce::Graphics& g)
{
    const auto area = compressorGraphArea();
    g.setColour (col::panel); g.fillRoundedRectangle (area, 8.0f);
    std::shared_ptr<sg::Node> node;
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId)) node = entry->node;
    }
    auto* su = dynamic_cast<sg::SpectralSuppressorNode*> (node.get());
    if (su == nullptr) return;
    using SS = sg::SpectralSuppressorNode;
    const auto plot = suppressorPlot();
    auto xOf = [&plot] (float hz) { return plot.getX() + plot.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); };
    // header
    auto head = area.reduced (18.0f, 8.0f).removeFromTop (22.0f);
    g.setFont (uiFont (12.0f, true));
    g.setColour (juce::Colour (0xffff6b6b));
    g.drawText ("CUT " + juce::String (su->dispMaxCut.load(), 1) + " dB", head.removeFromLeft (120.0f), juce::Justification::centredLeft);
    g.setColour (col::textDim);
    const int bands = su->fftSize() / 2;
    g.drawText (juce::String (bands) + " dynamic bands   |   latency " + juce::String (su->fftSize()) + " smp   |   "
                + (su->pi (SS::pDelta) == 1 ? juce::String ("DELTA: hearing what is removed") : juce::String ("drag the focus edges")),
                head, juce::Justification::centredRight);
    // grid
    g.setFont (uiFont (9.5f));
    for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
    {
        g.setColour (col::grid); g.drawVerticalLine ((int) xOf (f), plot.getY(), plot.getBottom());
        g.setColour (col::textDim);
        g.drawText (f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k" : juce::String ((int) f), juce::Rectangle<float> (xOf (f) - 20.0f, plot.getBottom() + 2.0f, 40.0f, 12.0f), juce::Justification::centred);
    }
    for (int k = 1; k < 4; ++k) { g.setColour (col::grid.withAlpha (0.6f)); g.drawHorizontalLine ((int) (plot.getY() + plot.getHeight() * k / 4.0f), plot.getX(), plot.getRight()); }
    // focus range
    const float fLo = std::min (su->p (SS::pFocusLo), su->p (SS::pFocusHi)), fHi = std::max (su->p (SS::pFocusLo), su->p (SS::pFocusHi));
    g.setColour (juce::Colours::black.withAlpha (0.28f));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (plot.getX(), plot.getY(), xOf (fLo), plot.getBottom()));
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xOf (fHi), plot.getY(), plot.getRight(), plot.getBottom()));
    // spectrum + cut
    const int D = SS::kDisp;
    juce::Path lvl, after, cut;
    lvl.startNewSubPath (plot.getX(), plot.getBottom()); after.startNewSubPath (plot.getX(), plot.getBottom()); cut.startNewSubPath (plot.getX(), plot.getY());
    juce::Path cutLine;
    for (int x = 0; x <= (int) plot.getWidth(); ++x)
    {
        const float pos = (float) x / plot.getWidth() * (float) (D - 1);
        const int d0 = (int) pos, d1 = std::min (D - 1, d0 + 1); const float t = pos - (float) d0;
        const float lv = su->dispLevel[(size_t) d0].load() * (1.0f - t) + su->dispLevel[(size_t) d1].load() * t;
        const float cd = su->dispCut[(size_t) d0].load() * (1.0f - t) + su->dispCut[(size_t) d1].load() * t;
        const float px = plot.getX() + (float) x;
        auto yLv = [&plot] (float db) { return plot.getBottom() - plot.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 96.0f) / 96.0f); };
        lvl.lineTo (px, yLv (lv)); after.lineTo (px, yLv (lv - cd));
        const float yc = plot.getY() + plot.getHeight() * 0.5f * juce::jlimit (0.0f, 1.0f, cd / 24.0f);
        cut.lineTo (px, yc);
        if (x == 0) cutLine.startNewSubPath (px, yc); else cutLine.lineTo (px, yc);
    }
    lvl.lineTo (plot.getRight(), plot.getBottom()); lvl.closeSubPath();
    after.lineTo (plot.getRight(), plot.getBottom()); after.closeSubPath();
    cut.lineTo (plot.getRight(), plot.getY()); cut.closeSubPath();
    g.setColour (col::textDim.withAlpha (0.22f)); g.fillPath (lvl);                     // input
    g.setColour (col::accent.withAlpha (0.30f)); g.fillPath (after);                    // output
    juce::ColourGradient grad (juce::Colour (0xffff6b6b).withAlpha (0.85f), plot.getX(), plot.getY(), juce::Colour (0xffff6b6b).withAlpha (0.15f), plot.getX(), plot.getCentreY(), false);
    g.setGradientFill (grad); g.fillPath (cut);
    g.setColour (juce::Colour (0xffff8787)); g.strokePath (cutLine, juce::PathStrokeType (1.4f));
    const float ty = plot.getY() - plot.getHeight() * su->p(SS::pThreshold) / 96.0f;
    g.setColour(col::accent); g.drawLine(plot.getX(), ty, plot.getRight(), ty, 1.5f);
    g.drawText("Threshold " + juce::String(su->p(SS::pThreshold), 1) + " dB", plot.withY(ty-14).withHeight(14), juce::Justification::centredRight);
    // focus handles
    for (int h = 0; h < 2; ++h)
    {
        const float x = xOf (h == 0 ? fLo : fHi);
        g.setColour (juce::Colour (0xff54a0ff).withAlpha (suppressorDrag == h ? 1.0f : 0.75f));
        g.drawLine (x, plot.getY(), x, plot.getBottom(), suppressorDrag == h ? 2.2f : 1.4f);
        g.fillRoundedRectangle (juce::Rectangle<float> (12.0f, 26.0f).withCentre ({ x, plot.getCentreY() }), 4.0f);
        g.setColour (col::text); g.setFont (uiFont (9.5f, true));
        const float hz = h == 0 ? fLo : fHi;
        g.drawText (hz >= 1000.0f ? juce::String (hz / 1000.0f, 1) + " kHz" : juce::String ((int) hz) + " Hz",
                    juce::Rectangle<float> (x - 34.0f, plot.getBottom() - 16.0f, 68.0f, 14.0f), juce::Justification::centred);
    }
    g.setColour (col::textDim); g.setFont (uiFont (9.5f));
    g.drawText ("input", plot.reduced (6.0f), juce::Justification::bottomLeft);
}

juce::Rectangle<float> ModuleEditorOverlay::vocoderBandPlot() const
{
    return compressorGraphArea().reduced (16.0f, 10.0f).withTrimmedTop (44.0f).withTrimmedBottom (20.0f);
}

void ModuleEditorOverlay::editVocoderBands (juce::Point<float> point, bool reset)
{
    const auto plot = vocoderBandPlot();
    if (plot.isEmpty()) return;
    const juce::ScopedLock lock (proc.patchLock);
    auto* entry = proc.patch.find (nodeId);
    auto* vocoder = entry != nullptr ? dynamic_cast<sg::fxpro::VocoderNode*> (entry->node.get()) : nullptr;
    if (vocoder == nullptr) return;
    const int count = vocoder->bandCount();
    const int band = juce::jlimit (0, count - 1, (int) ((point.x - plot.getX()) * (float) count / plot.getWidth()));
    const float norm = juce::jlimit (0.0f, 1.0f, (plot.getBottom() - point.y) / plot.getHeight());
    const bool depth = vocoderDepth.getToggleState();
    const float value = reset ? 0.0f : depth ? 2.0f * norm - 1.0f
        : juce::jmap (norm, sg::fxpro::VocoderNode::muteDb, sg::fxpro::VocoderNode::maxBandDb);
    auto& settings = depth ? vocoder->bandModDepth : vocoder->bandGainDb;
    if (lastVocoderBand < 0 || lastVocoderBand == band)
        settings[(size_t) band].store (value, std::memory_order_relaxed);
    else
    {
        const int direction = band > lastVocoderBand ? 1 : -1;
        const int span = std::abs (band - lastVocoderBand);
        for (int i = 1; i <= span; ++i)
        {
            const float t = (float) i / (float) span;
            settings[(size_t) (lastVocoderBand + i * direction)].store (
                reset ? 0.0f : lastVocoderValue + (value - lastVocoderValue) * t, std::memory_order_relaxed);
        }
    }
    lastVocoderBand = band;
    lastVocoderValue = value;
    repaint (compressorGraphArea().getSmallestIntegerContainer());
}

void ModuleEditorOverlay::drawVocoder (juce::Graphics& g)
{
    auto area = compressorGraphArea();
    if (! g.getClipBounds().intersects (area.getSmallestIntegerContainer())) return;
    std::shared_ptr<sg::Node> keep;
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId)) keep = entry->node;
    }
    auto* vocoder = dynamic_cast<sg::fxpro::VocoderNode*> (keep.get());
    if (vocoder == nullptr) return;
    g.setColour (col::panel);
    g.fillRoundedRectangle (area, 8.0f);
    auto content = area.reduced (16.0f, 10.0f);
    auto header = content.removeFromTop (24.0f);
    g.setColour (col::text);
    g.setFont (uiFont (13.0f, true));
    const int count = vocoder->bandCount();
    const bool depth = vocoderDepth.getToggleState();
    g.drawText (juce::String (depth ? "BAND MOD DEPTH" : "BAND GAIN") + "  |  " + juce::String (count) + " bands",
                header, juce::Justification::centredLeft);
    g.drawText (vocoder->pi (12) == 1 ? "FROZEN" : "LIVE", header, juce::Justification::centredRight);
    g.setColour (col::textDim);
    g.setFont (uiFont (12.0f));
    g.drawText (depth ? "Band Mod: bipolar CV  |  positive depth follows, negative depth inverts  |  Ctrl-drag resets"
                      : "Drag to paint gain  |  bottom mutes  |  Ctrl-drag resets to 0 dB",
                content.removeFromTop (20.0f), juce::Justification::centredLeft);
    auto axis = content.removeFromBottom (20.0f);
    g.drawText (juce::String (vocoder->p (7), 0) + " Hz", axis, juce::Justification::centredLeft);
    g.drawText (juce::String (vocoder->p (8), 0) + " Hz", axis, juce::Justification::centredRight);
    if (content.isEmpty()) return;
    const auto plot = vocoderBandPlot();
    const float step = plot.getWidth() / (float) count;
    {   // v66: live spectrum behind the bands (modulator dim, output bright) on the bands' own log axis Low .. High
        constexpr int order = 12, N = 1 << order;
        static juce::dsp::FFT fft (order);
        static std::vector<float> win;
        if ((int) win.size() != N) { win.resize (N); for (int k = 0; k < N; ++k) win[(size_t) k] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) k / (float) N); }
        const float lo = std::max (10.0f, vocoder->p (7)), hi = std::max (lo * 1.01f, vocoder->p (8));
        const double sr = std::max (8000.0, proc.getSampleRate());
        for (int which = 0; which < 2; ++which)
        {
            const auto* ring = vocoder->displayRingN (which);
            if (ring == nullptr) continue;
            auto& spec = which == 0 ? vocoderSpecIn : vocoderSpecOut;
            std::vector<float> buf ((size_t) N * 2, 0.0f);
            ring->readLatest (buf.data(), N);
            for (int k = 0; k < N; ++k) buf[(size_t) k] *= win[(size_t) k];
            fft.performFrequencyOnlyForwardTransform (buf.data());
            if ((int) spec.size() != N / 2) spec.assign ((size_t) N / 2, -120.0f);
            for (int k = 1; k < N / 2; ++k)
            {
                const float db = juce::Decibels::gainToDecibels (buf[(size_t) k] * 4.0f / (float) N, -120.0f)
                               + 3.0f * std::log2 (std::max (20.0f, (float) k * (float) sr / (float) N) / 1000.0f);
                auto& v = spec[(size_t) k];
                v = db > v ? v + (db - v) * 0.6f : v + (db - v) * 0.12f;
            }
            juce::Path pth; bool started = false; float lastX = -1.0f;
            for (int k = 1; k < N / 2; ++k)
            {
                const float hz = (float) k * (float) sr / (float) N;
                if (hz < lo) continue;
                if (hz > hi) break;
                const float x = plot.getX() + plot.getWidth() * std::log (hz / lo) / std::log (hi / lo);
                if (x - lastX < 1.5f) continue;
                lastX = x;
                const float y = juce::jlimit (plot.getY(), plot.getBottom(), plot.getY() + plot.getHeight() * (-spec[(size_t) k] - 6.0f) / 84.0f);
                if (! started) { pth.startNewSubPath (x, plot.getBottom()); pth.lineTo (x, y); started = true; } else pth.lineTo (x, y);
            }
            if (! started) continue;
            juce::Path f = pth; f.lineTo (lastX, plot.getBottom()); f.closeSubPath();
            const auto c = which == 0 ? juce::Colour (0xff8a99b0) : juce::Colour (0xff5ee8d2);
            g.setColour (c.withAlpha (which == 0 ? 0.10f : 0.16f)); g.fillPath (f);
            g.setColour (c.withAlpha (which == 0 ? 0.45f : 0.7f)); g.strokePath (pth, juce::PathStrokeType (1.0f));
        }
        g.setFont (uiFont (10.0f, true));
        g.setColour (juce::Colour (0xff8a99b0)); g.drawText ("MODULATOR", juce::Rectangle<float> (plot.getRight() - 160.0f, plot.getY() + 2.0f, 80.0f, 12.0f), juce::Justification::centredRight);
        g.setColour (juce::Colour (0xff5ee8d2)); g.drawText ("OUTPUT", juce::Rectangle<float> (plot.getRight() - 76.0f, plot.getY() + 2.0f, 72.0f, 12.0f), juce::Justification::centredRight);
    }
    const int active = vocoder->activeBands.load (std::memory_order_acquire);
    const auto& settings = depth ? vocoder->bandModDepth : vocoder->bandGainDb;
    const auto toY = [&] (float value)
    {
        const float norm = depth ? (value + 1.0f) * 0.5f
            : (value - sg::fxpro::VocoderNode::muteDb) / (sg::fxpro::VocoderNode::maxBandDb - sg::fxpro::VocoderNode::muteDb);
        return plot.getBottom() - plot.getHeight() * norm;
    };
    juce::Path edits;
    for (int i = 0; i < count; ++i)
    {
        auto band = plot.withX (plot.getX() + step * (float) i).withWidth (step).reduced (std::min (1.0f, step * 0.15f), 0.0f);
        g.setColour (col::bg.withAlpha (0.35f));                                     // v66: the spectrum shows through
        g.fillRoundedRectangle (band, 2.0f);
        const float level = i < active ? vocoder->bandLevels[(size_t) i].load (std::memory_order_relaxed) : 0.0f;
        const float db = sg::gainToDb (level);
        const float height = band.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 72.0f) / 72.0f);
        g.setColour (col::accent.withAlpha (0.42f));
        g.fillRoundedRectangle (band.removeFromBottom (height), 2.0f);
        const float editY = toY (settings[(size_t) i].load (std::memory_order_relaxed));
        const float x = plot.getX() + step * (float) i;
        if (i == 0) edits.startNewSubPath (x, editY); else edits.lineTo (x, editY);
        edits.lineTo (x + step, editY);
    }
    g.setColour (col::outline);
    g.drawHorizontalLine ((int) toY (0.0f), plot.getX(), plot.getRight());
    g.setColour (depth ? col::warn : col::select);
    g.strokePath (edits, juce::PathStrokeType (1.6f));
    const auto mouse = getMouseXYRelative().toFloat();
    if (plot.contains (mouse))
    {
        const int i = juce::jlimit (0, count - 1, (int) ((mouse.x - plot.getX()) / step));
        const float value = settings[(size_t) i].load (std::memory_order_relaxed);
        const auto readout = "Band " + juce::String (i + 1) + "   "
            + (depth ? juce::String (value * 100.0f, 0) + "%"
                     : value <= sg::fxpro::VocoderNode::muteDb ? juce::String ("Mute") : juce::String (value, 1) + " dB");
        g.drawText (readout, axis, juce::Justification::centred);
    }
}

void ModuleEditorOverlay::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto top = getLocalBounds().reduced(14,0).withY(10).withHeight(editorHeaderHeight);
    top.setRight(juce::jmax(top.getX(),modulePresetsButton.getX()-4));
    g.setColour (col::text); g.setFont (uiFont (17.0f, true));
    g.drawText (title + (kind == "specfilter" ? "  -  filter & rez" : (kind == "curve" ? "  -  shape editor" : (kind == "compressor" ? "  -  dynamics" : kind == "proeq" ? "  -  dynamic M/S equalizer" : kind == "limiter" ? "  -  true-peak brickwall" : kind == "transient" ? "  -  attack / body / sustain" : kind == "suppressor" ? "  -  adaptive resonance suppression" : (kind == "adsr" || kind == "ad" ? "  -  envelope editor" : "")))), top, juce::Justification::centredLeft, true);
    if (kind == "sampler" && !melodya) drawSampler (g);
    else if (kind == "resynth") drawResynth (g);
    else if (kind == "sample") drawGranular (g);
    else if (kind == "specfilter") drawResponse (g, responsePanel());
    else if (showFilterPreview) drawFilterPreview (g);
    else if (showHero) drawHero (g);
    else if (kind == "vocoder") drawVocoder (g);
    else if (kind == "suppressor") drawSuppressor (g);
    else if (kind == "proeq") drawProEQ (g);
    else if (kind == "transient") drawTransient (g);
    else if (kind == "limiter") drawLimiter (g);
    else if (kind == "compressor")
    {
        const auto area = compressorGraphArea();
        g.setColour (col::panel);
        g.fillRoundedRectangle (area, 8.0f);
        const auto plot = compressorHistoryPlot();
        if (plot.isEmpty()) return;
        drawCompressorTransfer (g, compressorTransferArea());
        drawCompressorHistory (g, area.reduced (14.0f, 7.0f).withTrimmedLeft (compressorTransferArea().getWidth() + 16.0f).withTrimmedRight (54.0f));
        std::shared_ptr<sg::Node> compressor;
        {
            const juce::ScopedLock lock (proc.patchLock);
            if (auto* entry = proc.patch.find (nodeId)) compressor = entry->node;
        }
        if (compressor == nullptr) return;
        const float threshold = compressor->p (0);
        const float y = plot.getBottom() - (threshold + 72.0f) * plot.getHeight() / 78.0f;
        g.setColour (col::select.withAlpha (0.75f));
        const float dashes[] { 5.0f, 4.0f };
        g.drawDashedLine ({ plot.getX(), y, plot.getRight(), y }, dashes, 2, 1.2f);
        g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre ({ plot.getRight(), y }));
        g.setFont (uiFont (10.0f, true));
        g.drawText (juce::String (threshold, 1) + " dB",
                    juce::Rectangle<float> (plot.getRight() - 80.0f, y - 17.0f, 74.0f, 15.0f), juce::Justification::right);
        const int mode = compressor->pi (sg::dynamics::modeParam);
        if (mode != sg::dynamics::Limit && mode != sg::dynamics::Gate)
        {
            const auto lane = compressorRatioLane();
            const float ratio = compressor->p (1);
            const float ratioY = lane.getY() + 4.0f + compressor->spec.params[1].toNorm (ratio) * std::max (0.0f, lane.getHeight() - 8.0f);
            g.setColour (col::outline);
            g.drawLine (lane.getCentreX(), lane.getY(), lane.getCentreX(), lane.getBottom());
            g.setColour (col::accent);
            g.drawLine (lane.getX(), ratioY, lane.getRight(), ratioY, 2.5f);
            g.drawText (juce::String (ratio, 1) + ":1", lane.withY (lane.getY() - 22.0f).withHeight (18.0f).expanded (14.0f, 0.0f),
                        juce::Justification::centred);
        }
    }
    else if (kind == "steps")
        drawSteps (g);
    else if (kind == "adsr" || kind == "ad")
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
        {
            const auto& def = graphs::graphFor (n->node->spec);
            graphs::draw (g, envelopeGraphArea(), *n->node, def, categoryColour (n->node->spec.cat), envelopeHandle, 1.0f);
        }
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        g.drawText (kind == "adsr" ? "Attack - Decay - Hold - Sustain - Release    |    Drag the envelope points to edit" : "Attack - Decay    |    Drag the envelope points to edit",
                    getLocalBounds().reduced (20).removeFromBottom (14), juce::Justification::centredLeft, true);
    }
    if (kind == "curve" || kind == "specfilter")
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        g.drawText ("Drag points  |  drag diamonds to bend  |  double-click: add / delete  |  right-click: point menu  |  shift: no snap  |  Pencil: draw steps",
                    getLocalBounds().reduced (16).removeFromBottom (14), juce::Justification::centredLeft);
    }
}

void ModuleEditorOverlay::commitPencil()
{
    pencilDrag = false;
    if (pencilStroke.empty()) return;
    const auto a = waveArea();
    proc.pushUndo ("pencil");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
        const auto* sd = sm ? sm->uiSample() : nullptr;
        if (sd != nullptr && sd->length() > 1)
        {
            std::vector<float> l = sd->ch[0], r = sd->ch[1].empty() ? sd->ch[0] : sd->ch[1];
            const int len = sd->length();
            auto idx = [&] (float x) { return juce::jlimit (0, len - 1, (int) std::lround (samplePositionAtX (x) * (float) (len - 1))); };
            auto val = [&] (float y, int lane) { const float cy = a.getY() + a.getHeight() * (lane == 0 ? 0.27f : 0.73f); return juce::jlimit (-1.0f, 1.0f, (cy - y) / (a.getHeight() * 0.22f)); };
            auto write = [&] (std::vector<float>& d, int lane)
            {
                for (size_t k = 0; k < pencilStroke.size(); ++k)
                {
                    const auto p0 = pencilStroke[k == 0 ? 0 : k - 1], p1 = pencilStroke[k];
                    int i0 = idx (p0.x), i1 = idx (p1.x);
                    float v0 = val (p0.y, lane), v1 = val (p1.y, lane);
                    if (i0 > i1) { std::swap (i0, i1); std::swap (v0, v1); }
                    for (int i = i0; i <= i1; ++i) d[(size_t) i] = i1 > i0 ? v0 + (v1 - v0) * (float) (i - i0) / (float) (i1 - i0) : v1;
                }
            };
            if (pencilLane == 0 || pencilLane == 2) write (l, 0);
            if (pencilLane == 1 || pencilLane == 2) write (r, pencilLane == 2 ? 0 : 1);
            sm->setSample (std::move (l), std::move (r), sd->sampleRate, sd->name);
            waveFor = nullptr;
        }
    }
    pencilStroke.clear();
    repaint();
}

bool ModuleEditorOverlay::keyPressed (const juce::KeyPress& key)
{
    if(kind=="proeq") { using namespace sg::proeq; auto n=currentNode(); if(n) {
        if(key.isKeyCode(juce::KeyPress::escapeKey)) { proEqSelected.fill(false); proEqSelect(-1); return true; }
        if(key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey)) { proc.pushUndo("pro eq remove bands"); for(int b=0;b<kBands;++b) if(proEqSelected[b]) proEqSetParam(bandBase(b)+pOn,0); proEqSetParam(pListen,0); proEqSelected.fill(false); proEqSelect(-1); ++proc.patchVersion; return true; }
        if(key.getModifiers().isCommandDown() && (key.getKeyCode()=='a' || key.getKeyCode()=='A')) { int first=-1; for(int b=0;b<kBands;++b) {proEqSelected[b]=n->p(bandBase(b)+pOn)>.5f; if(proEqSelected[b] && first<0) first=b;} proEqSelect(first); return true; }
    } }

    if (key.isKeyCode (juce::KeyPress::spaceKey) && ! key.getModifiers().isAnyModifierKeyDown()
        && (kind == "sampler" || kind == "sample") && samplePlayBtn.isVisible())
    {
        samplePlayBtn.triggerClick();
        return true;
    }
    return false;
}

void ModuleEditorOverlay::mouseDown (const juce::MouseEvent& e)
{
    if (kind == "proeq" && proEqMouseDown (e)) return;
    if (kind == "transient" && transientMouseDown (e)) return;
    if (kind == "suppressor" && e.mods.isLeftButtonDown() && suppressorPlot().expanded (6.0f).contains (e.position))
    {
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId))
        {
            const auto plot = suppressorPlot();
            auto xOf = [&plot] (float hz) { return plot.getX() + plot.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); };
            const float dLo = std::abs (e.position.x - xOf (entry->node->p (sg::SpectralSuppressorNode::pFocusLo)));
            const float dHi = std::abs (e.position.x - xOf (entry->node->p (sg::SpectralSuppressorNode::pFocusHi)));
            const float ty = plot.getY() - plot.getHeight() * entry->node->p(sg::SpectralSuppressorNode::pThreshold) / 96.0f;
            if (std::abs(e.position.y-ty) < 8.0f) { suppressorDrag = 2; proc.pushUndo("suppressor threshold"); return; }
            suppressorDrag = std::min (dLo, dHi) < 14.0f ? (dLo <= dHi ? 0 : 1) : -1;
            if (suppressorDrag >= 0) { proc.pushUndo ("suppressor focus"); return; }
        }
    }
    if (kind == "vocoder" && e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu() && vocoderBandPlot().contains (e.position))
    {
        proc.pushUndo ("vocoder bands");
        editingVocoderBands = true;
        lastVocoderBand = -1;
        editVocoderBands (e.position, e.mods.isCommandDown());
        return;
    }
    if ((kind == "sampler" || kind == "sample") && waveArea().contains (e.position))
        grabKeyboardFocus();
    dragMarker = -1;
    envelopeHandle = -1;
    compressorThresholdDragging = false;
    compressorRatioDragging = false;
    drawingResponse = false;
    if (kind == "compressor")
    {
        const auto plot = compressorHistoryPlot();
        if (e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu() && compressorRatioLane().expanded (3.0f, 5.0f).contains (e.position))
        {
            const juce::ScopedLock lock (proc.patchLock);
            if (auto* entry = proc.patch.find (nodeId))
            {
                const int mode = entry->node->pi (sg::dynamics::modeParam);
                if (mode == sg::dynamics::Limit || mode == sg::dynamics::Gate) return;
                compressorRatioDragging = true;
                compressorThresholdDragStart = e.position;
                compressorRatioStart = entry->node->spec.params[1].toNorm (entry->node->p (1));
                proc.pushUndo ("compressor ratio");
            }
            return;
        }
        if (e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu() && plot.expanded (10.0f, 8.0f).contains (e.position))
        {
            float threshold = -18.0f;
            {
                const juce::ScopedLock sl (proc.patchLock);
                if (auto* n = proc.patch.find (nodeId)) threshold = n->node->p (0);
            }
            const float y = plot.getBottom() - (threshold + 72.0f) * plot.getHeight() / 78.0f;
            if (std::abs (e.position.y - y) <= 8.0f)
            {
                compressorThresholdDragging = true;
                compressorThresholdDragStart = e.position;
                compressorThresholdStart = threshold;
                proc.pushUndo ("compressor threshold");
                return;
            }
        }
    }
    if (kind == "sampler" && samplePencilBtn.getToggleState() && waveArea().contains (e.position))
    {
        pencilDrag = true;
        pencilLane = e.mods.isAltDown() ? 2 : (e.position.y < waveArea().getCentreY() ? 0 : 1);
        pencilStroke = { e.position };
        repaint();
        return;
    }
    if (kind == "specfilter" && responsePlot().contains (e.position))
    {
        proc.pushUndo ("draw filter");
        drawingResponse = true;
        auto p = e.position;
        if (e.mods.isPopupMenu()) p.y = drawRez ? responsePlot().getBottom() : responsePlot().getY();   // right button erases (rez 0 / filter open)
        drawOnResponse (p, true);
        return;
    }
    if (kind == "steps") { editSteps (e.position, true, e.mods.isPopupMenu()); return; }
    if (kind == "adsr" || kind == "ad")
    {
        const auto area = envelopeGraphArea();
        if (! area.contains (e.position)) return;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
            {
                const auto& def = graphs::graphFor (n->node->spec);
                envelopeHandle = graphs::hitHandle (area, *n->node, def, e.position);
            }
        }
        if (envelopeHandle >= 0) proc.pushUndo ("envelope edit");
        repaint();
        return;
    }
    if (kind == "sampler")
    {
        auto a = waveArea();
        if (! a.contains (e.position)) return;
        int markerHit = -1;
        std::vector<sg::SamplerNode::WarpMarker> updatedMarkers;
        float markerDistance = 9.0f;
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (nodeId);
            auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
            if (! sm) return;
            const int params[] = { sg::SamplerNode::pStart, sg::SamplerNode::pEnd, sg::SamplerNode::pLoopStart, sg::SamplerNode::pLoopEnd };
            float best = 10.0f;
            for (int i = 0; i < 4; ++i)
            {
                if (i >= 2 && n->node->pi (sg::SamplerNode::pLoop) == 0) continue;
                const float d = std::abs (e.position.x - sampleXAtPosition (n->node->p (params[i]), a));
                if (d < best) { best = d; dragMarker = i; }
            }
            if (best >= 10.0f) dragMarker = -1;
            for (int i = 0; i < (int) sm->uiWarpMarkers().size(); ++i)
            {
                const float d = std::abs (e.position.x - sampleXAtPosition (sm->uiWarpMarkers()[(size_t) i].target, a));
                if (d < markerDistance) { markerDistance = d; markerHit = i; }
            }
            updatedMarkers = sm->uiWarpMarkers();
            if (dragMarker < 0 && markerHit < 0)
            {
                const float source = samplePositionAtX (e.position.x);
                float target = source;
                float loS = 0, loT = 0, hiS = 1, hiT = 1;
                for (const auto& m : updatedMarkers) { if (m.source < source && m.source > loS) { loS = m.source; loT = m.target; } if (m.source > source && m.source < hiS) { hiS = m.source; hiT = m.target; } }
                target = loT + (hiT - loT) * (source - loS) / std::max (1e-8f, hiS - loS);
                updatedMarkers.push_back ({ source, target });
                learnFromMarker (*sm, source, true);
            }
        }
        if (dragMarker >= 0) proc.pushUndo ("sample marker");
        else if (markerHit >= 0) { dragMarker = 1000 + markerHit; proc.pushUndo ("move warp target"); }
        else if (markerHit < 0)
        {
            proc.pushUndo ("warp marker");
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) { sm->setWarpMarkers (std::move (updatedMarkers)); rememberMarkers (*sm); }
            repaint();
        }
    }
    else if (kind == "sample" && waveArea().contains (e.position))
    {
        const auto plot = waveArea().reduced (12.0f, 18.0f);
        if (! plot.contains (e.position)) return;
        const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
        const float target = juce::jlimit (0.0f, 1.0f, sampleViewStart + (e.position.x - plot.getX()) / juce::jmax (1.0f, plot.getWidth()) * span);
        if (e.mods.isCtrlDown())
        {
            proc.pushUndo ("granular playhead");
            granularScrub = true;
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId))
                if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get()))
                {
                    gr->setParam (sg::GranularNode::pPosition, target);
                    gr->seekSample (target);
                }
            repaint();
            return;
        }
        std::vector<sg::SampleData::WarpMarker> markers;
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (nodeId);
            auto* gr = n ? dynamic_cast<sg::GranularNode*> (n->node.get()) : nullptr;
            if (! gr || ! gr->uiSample()) return;
            markers = gr->uiWarpMarkers();
        }
        float best = 10.0f;
        for (int i = 0; i < (int) markers.size(); ++i)
        {
            const float x = sampleXAtPosition (markers[(size_t) i].source, plot);
            const float d = std::abs (e.position.x - x);
            if (d < best) { best = d; dragMarker = 1000 + i; }
        }
        if (dragMarker >= 1000) proc.pushUndo ("granular warp marker");
        else
        {
            markers.push_back ({ target, target });
            proc.pushUndo ("granular warp marker");
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (nodeId)) if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get())) gr->setWarpMarkers (std::move (markers));
        }
        repaint();
    }
    else if (kind == "resynth" && waveArea().contains (e.position)) { proc.pushUndo ("position"); mouseDrag (e); dragMarker = 9; }
}

void ModuleEditorOverlay::mouseDrag (const juce::MouseEvent& e)
{
    if (kind == "proeq" && proEqMouseDrag (e)) return;
    if (kind == "transient" && transientMouseDrag (e)) return;
    if (kind == "suppressor" && suppressorDrag >= 0)
    {
        const auto plot = suppressorPlot();
        const float hz = 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, (e.position.x - plot.getX()) / plot.getWidth()));
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId))
        {
            if (suppressorDrag == 2) entry->node->setParam(sg::SpectralSuppressorNode::pThreshold, -96.0f * juce::jlimit(0.0f,1.0f,(e.position.y-plot.getY())/std::max(1.0f,plot.getHeight())));
            else entry->node->setParam (suppressorDrag == 0 ? sg::SpectralSuppressorNode::pFocusLo : sg::SpectralSuppressorNode::pFocusHi, hz);
        }
        repaint();
        return;
    }
    if (kind == "steps") { if (stepLane > 0) editSteps (e.position, false, false); return; }
    if (editingVocoderBands)
    {
        editVocoderBands (e.position, e.mods.isCommandDown());
        return;
    }
    if (compressorRatioDragging)
    {
        const float dy = e.position.y - compressorThresholdDragStart.y;
        const float scale = e.mods.isShiftDown() ? 0.25f : 1.0f;
        const float norm = juce::jlimit (0.0f, 1.0f, compressorRatioStart + dy * scale / std::max (1.0f, compressorRatioLane().getHeight() - 8.0f));
        const juce::ScopedLock lock (proc.patchLock);
        if (auto* entry = proc.patch.find (nodeId))
            entry->node->setParam (1, entry->node->spec.params[1].fromNorm (norm));
        repaint (compressorGraphArea().getSmallestIntegerContainer());
        return;
    }
    if (compressorThresholdDragging)
    {
        const auto plot = compressorHistoryPlot();
        const float dy = e.position.y - compressorThresholdDragStart.y;
        const float fine = e.mods.isShiftDown() ? 0.25f : 1.0f;
        const float threshold = juce::jlimit (-60.0f, 0.0f, compressorThresholdStart - dy * fine * 78.0f / std::max (1.0f, plot.getHeight()));
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
        {
            n->node->setParam (0, threshold);
            ++proc.patchVersion;
        }
        repaint();
        return;
    }
    if ((kind == "adsr" || kind == "ad") && envelopeHandle >= 0)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            graphs::dragHandle (envelopeGraphArea(), *n->node, graphs::graphFor (n->node->spec), envelopeHandle, e.position, e.mods.isShiftDown());
        repaint();
        return;
    }
    if (granularScrub)
    {
        const auto plot = waveArea().reduced (12.0f, 18.0f);
        const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
        const float pos = juce::jlimit (0.0f, 1.0f, sampleViewStart + (e.position.x - plot.getX()) / juce::jmax (1.0f, plot.getWidth()) * span);
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId))
            if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get()))
            {
                gr->setParam (sg::GranularNode::pPosition, pos);
                gr->seekSample (pos);
            }
        repaint();
        return;
    }
    if (pencilDrag) { pencilStroke.push_back (e.position); repaint(); return; }
    if (drawingResponse)
    {
        auto p = e.position;
        if (e.mods.isPopupMenu()) p.y = drawRez ? responsePlot().getBottom() : responsePlot().getY();
        drawOnResponse (p, false);
        return;
    }
    auto a = waveArea();
    const float v = samplePositionAtX (e.position.x);
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (! n) return;
    if (kind == "sampler" && dragMarker >= 1000)
    {
        if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get()))
        {
            auto m = sm->uiWarpMarkers(); const int k = dragMarker - 1000;
            if (k >= 0 && k < (int) m.size())
            {
                const float eps = 2.0f / std::max (4, sm->uiSample()->length());
                const float lo = k ? m[k-1].target + eps : eps;
                const float hi = k+1 < (int)m.size() ? m[k+1].target - eps : 1-eps;
                if (lo <= hi) { m[k].target = std::clamp (v, lo, hi); sm->setWarpMarkers (std::move(m)); rememberMarkers (*sm); repaint(); }
            }
        }
    }
    else if (kind == "sampler" && dragMarker >= 0)
    {
        const int params[] = { sg::SamplerNode::pStart, sg::SamplerNode::pEnd, sg::SamplerNode::pLoopStart, sg::SamplerNode::pLoopEnd };
        float val = v;
        // snap to the detected attacks and beats (within 8 pixels), Shift = free
        if (onsetSnapBtn.getToggleState() && ! e.mods.isShiftDown())
            if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get()))
                if (const auto* wi = sm->uiWarp(); wi != nullptr && sm->uiSample() != nullptr && wi->sampleId == sm->uiSample()->id)
                {
                    const double lenS = (double) juce::jmax (1, sm->uiSample()->length() - 1);
                    float bestPx = 8.0f;
                    auto consider = [&] (double pos)
                    {
                        const float vv = (float) (pos / lenS);
                        const float px = std::abs (vv - v) * a.getWidth();
                        if (px < bestPx) { bestPx = px; val = vv; }
                    };
                    for (double o : wi->onsets) consider (o);
                    if (wi->beat.period > 1.0) for (double t = wi->beat.firstBeat; t <= lenS; t += wi->beat.period) consider (t);
                }
        n->node->setParam (params[dragMarker], juce::jlimit (0.0f, 1.0f, val));
        repaint();
    }
    else if (kind == "sample" && dragMarker >= 1000)
    {
        const auto plot = waveArea().reduced (12.0f, 18.0f);
        const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
        const float source = juce::jlimit (0.0f, 1.0f, sampleViewStart + (e.position.x - plot.getX()) / juce::jmax (1.0f, plot.getWidth()) * span);
        if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get()))
        {
            auto markers = gr->uiWarpMarkers();
            const int index = dragMarker - 1000;
            if (index >= 0 && index < (int) markers.size())
            {
                markers[(size_t) index].source = source;
                gr->setWarpMarkers (std::move (markers));
                repaint();
            }
        }
    }
    else if (kind == "resynth") { n->node->setParam (sg::ResynthNode::pPosition, v); repaint(); }
}

void ModuleEditorOverlay::mouseUp (const juce::MouseEvent&)
{
    if (kind == "proeq") proEqMouseUp();
    if (transientDrag >= 0) { transientDrag = -1; ++proc.patchVersion; }
    if (suppressorDrag >= 0) { suppressorDrag = -1; ++proc.patchVersion; }
    if (editingVocoderBands) { editingVocoderBands = false; lastVocoderBand = -1; ++proc.patchVersion; }
    if (pencilDrag) commitPencil();
    granularScrub = false;
    dragMarker = envelopeHandle = -1;
    stepLane = 0;
    compressorThresholdDragging = compressorRatioDragging = drawingResponse = false;
}

void ModuleEditorOverlay::mouseMove (const juce::MouseEvent& e)
{
    if (kind == "proeq") proEqMouseMove (e);
    if (kind == "transient") transientMouseMove (e);
}

void ModuleEditorOverlay::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (kind == "suppressor" && suppressorPlot().contains(e.position)) {
        if(auto node=currentNode()) { const auto plot=suppressorPlot(); const float y=plot.getY()-plot.getHeight()*node->p(sg::SpectralSuppressorNode::pThreshold)/96.0f;
            if(std::abs(e.position.y-y)<8.0f) { proc.pushUndo("threshold reset"); node->setParam(sg::SpectralSuppressorNode::pThreshold,-96.0f); ++proc.patchVersion; repaint(); } }
        return;
    }
    if (kind == "proeq") { proEqDoubleClick (e); return; }
    if (kind == "transient") { transientDoubleClick (e); return; }
    if (! waveArea().contains (e.position)) return;
    if (kind == "sample")
    {
        const auto plot = waveArea().reduced (12.0f, 18.0f);
        if (! plot.contains (e.position)) return;
        const float span = 1.0f / juce::jmax (1.0f, sampleZoom);
        const float x = e.position.x;
        std::vector<sg::SampleData::WarpMarker> markers;
        int hit = -1; float best = 10.0f;
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* n = proc.patch.find (nodeId);
            auto* gr = n ? dynamic_cast<sg::GranularNode*> (n->node.get()) : nullptr;
            if (! gr) return;
            markers = gr->uiWarpMarkers();
            for (int i = 0; i < (int) markers.size(); ++i)
            {
                const float markerX = plot.getX() + (markers[(size_t) i].source - sampleViewStart) / span * plot.getWidth();
                const float d = std::abs (x - markerX);
                if (d < best) { best = d; hit = i; }
            }
        }
        if (hit < 0 || best > 10.0f) return;
        proc.pushUndo ("remove granular warp marker");
        markers.erase (markers.begin() + hit);
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) if (auto* gr = dynamic_cast<sg::GranularNode*> (n->node.get())) gr->setWarpMarkers (std::move (markers));
        repaint();
        return;
    }
    if (kind != "sampler") return;
    const auto a = waveArea();
    std::vector<sg::SamplerNode::WarpMarker> markers;
    int hit = -1; float best = 10.0f;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        auto* sm = n ? dynamic_cast<sg::SamplerNode*> (n->node.get()) : nullptr;
        if (! sm) return;
        markers = sm->uiWarpMarkers();
        for (int i = 0; i < (int) markers.size(); ++i)
        {
            const float d = std::abs (e.position.x - sampleXAtPosition (markers[(size_t) i].target, a));
            if (d < best) { best = d; hit = i; }
        }
    }
    if (hit < 0 || best > 10.0f) return;
    proc.pushUndo ("remove warp marker");
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) learnFromMarker (*sm, markers[(size_t) hit].source, false);
    }
    markers.erase (markers.begin() + hit);
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) if (auto* sm = dynamic_cast<sg::SamplerNode*> (n->node.get())) { sm->setWarpMarkers (std::move (markers)); rememberMarkers (*sm); }
    repaint();
}

void ModuleEditorOverlay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (kind == "proeq" && proEqWheel (e, wheel)) return;
    if ((kind != "sampler" && kind != "sample") || ! waveArea().contains (e.position) || std::abs (wheel.deltaY) < 0.001f) return;
    if (kind == "sample")
    {
        const auto plot = waveArea().reduced (12.0f, 18.0f);
        if (! plot.contains (e.position)) return;
        const float anchor = sampleViewStart + (e.position.x - plot.getX()) / juce::jmax (1.0f, plot.getWidth()) / sampleZoom;
        const float oldZoom = sampleZoom;
        sampleZoom = juce::jlimit (1.0f, 64.0f, sampleZoom * std::exp (wheel.deltaY * 1.2f));
        const float newSpan = 1.0f / sampleZoom;
        sampleViewStart = juce::jlimit (0.0f, 1.0f - newSpan, anchor - (anchor - sampleViewStart) * oldZoom / sampleZoom);
        repaint();
        return;
    }
    const float anchor = samplePositionAtX (e.position.x);
    const float oldZoom = sampleZoom;
    sampleZoom = juce::jlimit (1.0f, 64.0f, sampleZoom * std::exp (wheel.deltaY * 1.2f));
    const float newSpan = 1.0f / sampleZoom;
    sampleViewStart = juce::jlimit (0.0f, 1.0f - newSpan, anchor - (anchor - sampleViewStart) * oldZoom / sampleZoom);
    cachedWaveStart = -1.0f;
    repaint();
}

bool ModuleEditorOverlay::isInterestedInFileDrag (const juce::StringArray& files)
{
    if (kind != "sampler" && kind != "resynth" && kind != "sample") return false;
    for (auto& f : files) if (isAudioFile (f) || isNeuralModelFile (f)) return true;
    return false;
}

void ModuleEditorOverlay::filesDropped (const juce::StringArray& files, int, int)
{
    dropHover = false;
    for (auto& f : files)
        if (isAudioFile (f) || isNeuralModelFile (f)) { loadFileIntoNode (proc, nodeId, juce::File (f)); break; }
    repaint();
}

} // namespace sgui


//==============================================================================
// v46: Mod Matrix destination picker
namespace sgui
{
void pickModMatrixDestination (SpectraGridProcessor& proc, sg::Node& matrix, int slot)
{
    using MM = sg::ModMatrixNode;
    struct Target { int node, port, param; juce::String label; };
    auto targets = std::make_shared<std::vector<Target>>();
    juce::PopupMenu menu;
    int matrixId = -1;
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (auto& n : proc.patch.nodes) if (n.node.get() == &matrix) matrixId = n.id;
        if (matrixId < 0) return;
        for (auto& n : proc.patch.nodes)
        {
            if (n.id == matrixId || n.node == nullptr || proc.patch.isGroupType (n) || proc.patch.isPortType (n)) continue;
            const auto& sp = n.node->spec;
            const juce::String mname = n.label.empty() ? juce::String (sp.name) : juce::String (n.label);
            juce::PopupMenu sub;
            for (int pI = 0; pI < (int) sp.params.size(); ++pI)
            {
                const auto& ps = sp.params[(size_t) pI];
                if (ps.isChoice() || ps.isInt) continue;
                int port = -1;
                for (int k = 0; k < (int) sp.ins.size(); ++k) if (sp.ins[(size_t) k].param == pI) { port = k; break; }
                if (port < 0) continue;
                targets->push_back ({ n.id, port, pI, mname + ": " + juce::String (ps.name) });
                sub.addItem ((int) targets->size(), juce::String (ps.name));
            }
            if (sub.getNumItems() > 0) menu.addSubMenu (mname, sub);
        }
    }
    if (targets->empty()) { menu.addItem (-1, "No modules with knobs in the patch yet", false); }
    menu.showMenuAsync (juce::PopupMenu::Options(), [&proc, matrixId, slot, targets] (int r)
    {
        if (r <= 0 || r > (int) targets->size()) return;
        const auto t = (*targets)[(size_t) r - 1];
        proc.pushUndo ("mod matrix destination");
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto* mn = proc.patch.find (matrixId);
            auto* mm = mn ? dynamic_cast<MM*> (mn->node.get()) : nullptr;
            if (mm == nullptr || proc.patch.find (t.node) == nullptr) return;
            // 1. a Dest output already cabled to this knob is shared (several sources on one knob, like Avenger)
            int out = -1;
            for (auto& c : proc.patch.cables) if (c.srcNode == matrixId && c.dstNode == t.node && c.dstPort == t.port && c.srcPort < MM::kDest) { out = c.srcPort; break; }
            // 2. the slot's own output if no other slot uses it, 3. a free output
            auto usedByOthers = [&] (int o) { for (int k = 0; k < MM::kSlots; ++k) if (k != slot && mm->pi (MM::prm (k, MM::fSrc)) > 0 && mm->pi (MM::prm (k, MM::fDest)) == o + 1) return true; return false; };
            auto cabled = [&] (int o) { for (auto& c : proc.patch.cables) if (c.srcNode == matrixId && c.srcPort == o) return true; return false; };
            const int cur = mm->pi (MM::prm (slot, MM::fDest)) - 1;
            if (out < 0 && cur >= 0 && cur < MM::kDest && ! usedByOthers (cur)) out = cur;
            for (int o = 0; o < MM::kDest && out < 0; ++o) if (! usedByOthers (o) && ! cabled (o)) out = o;
            for (int o = 0; o < MM::kDest && out < 0; ++o) if (! usedByOthers (o)) out = o;
            if (out < 0) { audioLoadInfo() = "Mod Matrix: all 8 destinations are in use - share one (pick the same knob) or free a slot"; return; }
            // re-point that output: its old cables go, the new one comes
            std::vector<sg::Cable> old;
            for (auto& c : proc.patch.cables) if (c.srcNode == matrixId && c.srcPort == out && ! (c.dstNode == t.node && c.dstPort == t.port)) old.push_back (c);
            for (auto& c : old) proc.patch.disconnect (c);
            bool have = false; for (auto& c : proc.patch.cables) have |= c.srcNode == matrixId && c.srcPort == out && c.dstNode == t.node && c.dstPort == t.port;
            if (! have) proc.patch.connect (matrixId, out, t.node, t.port);
            if (auto* tn = proc.patch.find (t.node))
            {
                const auto& in = tn->node->spec.ins[(size_t) t.port];
                if (in.autoMod && std::find (tn->shownIns.begin(), tn->shownIns.end(), t.port) == tn->shownIns.end()) tn->shownIns.push_back (t.port);
            }
            mm->destLabel[(size_t) out] = t.label.toStdString();
            mm->setParam (MM::prm (slot, MM::fDest), (float) (out + 1));
        }
        proc.requestCompile(); ++proc.patchVersion;
    });
}
} // namespace sgui

#define SG_MODULE_EDITORS_IMPL 1
namespace sgui
{
#include "ProEqLimiterEditor.inc"
#include "TransientEditor.inc"
} // namespace sgui
