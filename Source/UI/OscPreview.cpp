// =============================================================================
//  Spectra Grid - oscillator visualiser (see OscPreview.h)
// =============================================================================
#include "OscPreview.h"

namespace sgui
{
static constexpr double kPreviewRate = 48000.0;

OscRenderer::OscRenderer() = default;
OscRenderer::~OscRenderer() = default;

bool OscRenderer::render (const std::string& type, const std::vector<float>& params, const sg::ExtraData& extra,
                          int note, int skip, int n, std::vector<float>& out)
{
    // a fresh engine and patch per render: no voice or filter state leaks from the previous picture
    engine = std::make_unique<sg::Engine> (1);          // single-threaded: no worker pool to start and stop per picture
    engine->prepare (kPreviewRate, 256);
    sg::Patch patch;
    patch.settings.threads = 1;                          // (rebuild would otherwise switch to the automatic thread count)
    patch.settings.voices = 1;                           // v76: one note is rendered - per-voice buffers for 1 voice, not 8
    auto* m = patch.add (type, 0, 0);
    auto* o = patch.add ("audio_out", 300, 0);
    if (m == nullptr || o == nullptr || m->node->spec.outs.empty()) return false;
    for (int i = 0; i < (int) params.size() && i < m->node->numParams(); ++i) m->node->setParam (i, params[(size_t) i]);
    m->node->snapSmoothing();
    if (! extra.empty()) m->node->loadExtra (extra);
    patch.connect (m->id, 0, o->id, 0);
    patch.connect (m->id, 0, o->id, 1);
    engine->rebuild (patch);
    std::vector<float> L (256), R (256), Z (256, 0.0f);
    float* outs[2] = { L.data(), R.data() };
    const float* ins[2] = { Z.data(), Z.data() };
    out.clear(); out.reserve ((size_t) n);
    sg::MidiEv on { 0, 0x90, (uint8_t) juce::jlimit (0, 127, note), 100 };
    int done = 0, block = 0;
    while ((int) out.size() < n && block < 4000)
    {
        engine->process (outs, 2, ins, 2, ins, 2, 256, block == 0 ? &on : nullptr, block == 0 ? 1 : 0);
        for (int i = 0; i < 256; ++i, ++done)
            if (done >= skip && (int) out.size() < n) out.push_back (L[(size_t) i]);
        ++block;
    }
    engine.reset();
    return (int) out.size() == n;
}

bool renderCycles (OscRenderer& r, const std::string& type, const std::vector<float>& params, const sg::ExtraData& extra,
                   int note, float tuneSemis, std::vector<float>& wave, float& peak)
{
    std::vector<float> x;
    const double f0 = 440.0 * std::pow (2.0, ((double) note + tuneSemis - 69.0) / 12.0);
    const double period = kPreviewRate / std::max (1.0, f0);
    const int N = type == "additive" ? std::max (4096, (int) std::ceil (period * 4.0) + 4) : 4096;
    if (! r.render (type, params, extra, note, 4096, N, x)) return false;
    peak = 0.0f; for (float v : x) peak = std::max (peak, std::abs (v));
    wave.assign (512, 0.0f);
    if (peak <= 1.0e-6f || period * 4.0 >= (double) N) return true;
    int z = 0;
    for (int i = 1; i < (int) (period * 2.0); ++i) if (x[(size_t) i - 1] < 0.0f && x[(size_t) i] >= 0.0f) { z = i; break; }
    for (int k = 0; k < 512; ++k)
    {
        const double t = (double) z + period * 2.0 * (double) k / 512.0;
        const int i0 = (int) t; const float fr = (float) (t - (double) i0);
        wave[(size_t) k] = (x[(size_t) i0] + (x[(size_t) std::min (N - 1, i0 + 1)] - x[(size_t) i0]) * fr) / peak;
    }
    return true;
}

//------------------------------------------------------------------------------
OscScope::OscScope (SpectraGridProcessor& p) : proc (p)
{
    setInterceptsMouseClicks (true, false);
    startTimerHz (30);
}

void OscScope::showFrame (const std::vector<float>& w, const std::vector<float>& h, const juce::String& cap)
{
    framesMode = true; caption = cap;
    wave = w; harm = h;
    if (peakLevel <= 0.0f) peakLevel = 1.0f;
    status = {};
}
OscScope::~OscScope()
{
    {
        const std::lock_guard<std::mutex> lk (jobMx);
        quit = true;
    }
    jobCv.notify_all();
    if (worker.joinable()) worker.join();
}

void OscScope::setNode (int id)
{
    nodeId = id; forceRender = true; lastSig = 0;
    acceptedRender = ++renderSequence;
    wave.clear(); harm.clear(); dispWave.clear(); dispHarm.clear(); status = {};
    peakLevel = f0 = 0.0f;
    if (id >= 0 && isShowing()) renderNow();
    repaint();
}

void OscScope::timerCallback()
{
    if (nodeId < 0 || ! isShowing()) return;
    // v26: pick up a finished background render (only if it is still for this module and note)
    {
        Result r; bool got = false;
        {
            const std::lock_guard<std::mutex> lk (jobMx);
            if (hasResult) { r = std::move (doneResult); hasResult = false; got = true; }
        }
        if (got && ! framesMode && r.nodeId == nodeId && r.note == note
            && r.patchVersion == proc.patchVersion.load() && r.sequence > acceptedRender) apply (r);
    }
    // ease the drawn picture towards the latest render: knob moves morph smoothly instead of jumping
    {
        bool moving = false;
        auto ease = [&moving] (std::vector<float>& d, const std::vector<float>& t, float k)
        {
            if (d.size() != t.size()) { d = t; moving = true; return; }
            for (size_t i = 0; i < d.size(); ++i) { const float e = t[i] - d[i]; if (std::abs (e) > 1.0e-4f) { d[i] += e * k; moving = true; } }
        };
        ease (dispWave, wave, 0.35f);
        ease (dispHarm, harm, 0.3f);
        if (moving || liveHarmonic) repaint();
    }
    if (framesMode) return;
    if ((++ticks % 3) != 0) return;                     // renders at most 10 x / s
    // re-render when a parameter changed (at most 10 x / s), or once a second for drawn data / modulation
    uint64_t sig = 1469598103934665603ull;
    {
        const juce::ScopedTryLock sl (proc.patchLock);
        if (! sl.isLocked()) return;
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) { nodeId = -1; repaint(); return; }
        for (int i = 0; i < n->node->numParams(); ++i) { float v = n->node->p (i); uint32_t u; std::memcpy (&u, &v, 4); sig = (sig ^ u) * 1099511628211ull; }
        sig ^= (uint64_t) proc.patchVersion * 0x9e3779b97f4a7c15ull;
    }
    if (ticks >= 30) { ticks = 0; forceRender = true; }
    if (sig != lastSig || forceRender) { lastSig = sig; requestRender(); }        // v26: in the background
}

// v26: rendering split in three steps so it can run on a background thread: gather (message thread, under the
// patch lock), compute (any thread, own renderer), apply (message thread). Knob moves no longer block the UI.
bool OscScope::gatherJob (Job& j)
{
    j.tune = 0.0f;
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    if (n == nullptr) return false;
    j.type = n->type;
    j.params.clear();
    for (int i = 0; i < n->node->numParams(); ++i)
    {
        j.params.push_back (n->node->p (i));
        const auto& nm = n->node->spec.params[(size_t) i].name;
        if (nm == "Tune") j.tune += n->node->p (i);
        if (nm == "Fine") j.tune += n->node->p (i) * 0.01f;
    }
    j.extra = sg::ExtraData();
    n->node->saveExtra (j.extra);
    j.note = note; j.nodeId = nodeId;
    j.patchVersion = proc.patchVersion.load();
    j.sequence = ++renderSequence;
    return true;
}

void OscScope::compute (OscRenderer& rr, const Job& j, Result& res)
{
    res = Result();
    res.nodeId = j.nodeId; res.note = j.note;
    res.patchVersion = j.patchVersion;
    res.sequence = j.sequence;
    // nominal fundamental of the note (for the cycle display and the harmonic analysis)
    res.f0 = 440.0f * std::pow (2.0f, ((float) j.note + j.tune - 69.0f) / 12.0f);
    const float fund = res.f0;
    const double period = kPreviewRate / std::max (1.0f, fund);
    const int N = j.type == "additive" ? std::max (8192, (int) std::ceil (period * 3.0) + 4) : 8192;
    std::vector<float> x;
    if (! rr.render (j.type, j.params, j.extra, j.note, 4096, N, x)) { res.status = "no preview for this module"; return; }
    res.ok = true;
    float pk = 0.0f; for (float v : x) pk = std::max (pk, std::abs (v));
    res.peak = pk;
    // two cycles starting at a rising zero crossing
    auto& wv = res.wave;
    wv.assign (512, 0.0f);
    if (pk > 1.0e-6f && period * 2.0 < (double) N - 4.0)
    {
        int z = 0;
        for (int i = 1; i < (int) std::min ((double) N - period * 2.0 - 2.0, period * 2.0 + 2.0); ++i)
            if (x[(size_t) i - 1] < 0.0f && x[(size_t) i] >= 0.0f) { z = i; break; }
        for (int k = 0; k < 512; ++k)
        {
            const double t = (double) z + period * 2.0 * (double) k / 512.0;
            const int i0 = (int) t; const float fr = (float) (t - (double) i0);
            wv[(size_t) k] = (x[(size_t) i0] + (x[(size_t) std::min (N - 1, i0 + 1)] - x[(size_t) i0]) * fr) / pk;
        }
    }
    // harmonics 1..64 over a whole number of periods
    auto& hm = res.harm;
    hm.assign (64, -120.0f);
    const int periods = (int) std::floor ((double) N / period);
    const int len = periods > 0 ? (int) std::floor ((double) periods * period) : N;
    float hmax = 1.0e-9f;
    std::vector<float> amp (64, 0.0f);
    for (int k = 1; k <= 64; ++k)
    {
        if ((double) k * fund >= kPreviewRate * 0.5) break;
        const double w = 2.0 * juce::MathConstants<double>::pi * (double) k * fund / kPreviewRate;
        double re = 0, im = 0, cr = 1, ci = 0;
        const double sw = std::sin (w), cw = std::cos (w);
        for (int i = 0; i < len; ++i)
        {
            re += x[(size_t) i] * cr; im += x[(size_t) i] * ci;
            const double ncr = cr * cw - ci * sw; ci = cr * sw + ci * cw; cr = ncr;
        }
        amp[(size_t) k - 1] = (float) (2.0 * std::sqrt (re * re + im * im) / (double) len);
        hmax = std::max (hmax, amp[(size_t) k - 1]);
    }
    for (int k = 0; k < 64; ++k) hm[(size_t) k] = amp[(size_t) k] > 0 ? 20.0f * std::log10 (std::max (1.0e-9f, amp[(size_t) k] / hmax)) : -120.0f;
}

bool OscScope::apply (Result& res)
{
    acceptedRender = res.sequence;
    f0 = res.f0;
    if (! res.ok) { status = res.status; repaint(); return false; }
    ++renderCount;
    peakLevel = res.peak;
    status = {};
    wave = std::move (res.wave);
    harm = std::move (res.harm);
    repaint();
    return true;
}

bool OscScope::renderNow()
{
    forceRender = false;
    Job j;
    if (! gatherJob (j)) return false;
    Result r;
    compute (renderer, j, r);
    return apply (r);
}

void OscScope::requestRender()
{
    forceRender = false;
    Job j;
    if (! gatherJob (j)) return;
    {
        const std::lock_guard<std::mutex> lk (jobMx);
        pendingJob = std::move (j); hasJob = true;
    }
    jobCv.notify_one();
    if (! worker.joinable()) worker = std::thread ([this] { workerLoop(); });
}

void OscScope::workerLoop()
{
    for (;;)
    {
        Job j;
        {
            std::unique_lock<std::mutex> lk (jobMx);
            jobCv.wait (lk, [this] { return quit || hasJob; });
            if (quit) return;
            j = std::move (pendingJob); hasJob = false;          // only the newest request: knob drags never queue up
        }
        Result r;
        compute (workerRenderer, j, r);
        const std::lock_guard<std::mutex> lk (jobMx);
        doneResult = std::move (r); hasResult = true;
    }
}

void OscScope::layoutAreas (juce::Rectangle<float>& wr, juce::Rectangle<float>& sr) const
{
    auto inner = getLocalBounds().toFloat().reduced (8.0f);
    inner.removeFromTop (16.0f);
    wr = {}; sr = {};
    if (layout == Layout::WaveOnly) wr = inner;
    else if (layout == Layout::SideBySide) { wr = inner.removeFromLeft (inner.getWidth() * 0.55f).withTrimmedRight (8.0f); sr = inner; }
    else { wr = inner.removeFromTop (inner.getHeight() * 0.58f).withTrimmedBottom (6.0f); sr = inner; }
}
juce::Rectangle<float> OscScope::waveArea() const { juce::Rectangle<float> w, s; layoutAreas (w, s); return w; }
juce::Rectangle<float> OscScope::harmArea() const { juce::Rectangle<float> w, s; layoutAreas (w, s); return s; }

void OscScope::drawAt (juce::Point<float> p, bool first)
{
    juce::Rectangle<float> wr, sr; layoutAreas (wr, sr);
    if (drawing == 1)
    {
        if (wr.getWidth() <= 0.0f || wr.getHeight() <= 0.0f) return;
        // Map the full display width to one editable cycle (the display repeats that cycle twice).
        const float xn = juce::jlimit (0.0f, 0.9999f, (p.x - wr.getX()) / wr.getWidth());
        const float yv = juce::jlimit (-1.0f, 1.0f, (wr.getCentreY() - p.y) / (wr.getHeight() * 0.46f));
        const int N = (int) drawCyc.size();
        auto put = [&] (float x, float v) { drawCyc[(size_t) juce::jlimit (0, N - 1, (int) (x * (float) N))] = v; };
        if (first || lastDX < 0.0f) put (xn, yv);
        else
        {
            const int steps = std::max (1, (int) (std::abs (xn - lastDX) * (float) N) + 1);
            for (int i = 0; i <= steps; ++i) { const float t = (float) i / (float) steps; put (lastDX + (xn - lastDX) * t, lastDY + (yv - lastDY) * t); }
        }
        lastDX = xn; lastDY = yv;
    }
    else if (drawing == 2)
    {
        if (sr.getWidth() <= 0.0f || sr.getHeight() <= 0.0f) return;
        const int K = 64;
        const float bw = sr.getWidth() / (float) K;
        const int k = juce::jlimit (0, K - 1, (int) ((p.x - sr.getX()) / bw));
        const float db = juce::jlimit (-72.0f, 0.0f, -72.0f * (p.y - sr.getY()) / sr.getHeight());
        const float dbv = db <= -70.0f ? -120.0f : db;
        if (first || lastDX < 0.0f) drawHarm[(size_t) k] = dbv;
        else
        {
            const int k0 = (int) lastDX;
            const int a = std::min (k0, k), b = std::max (k0, k);
            for (int q = a; q <= b; ++q) { const float t = b == a ? 1.0f : (float) (q - k0) / (float) (k - k0); const float v = lastDY + (db - lastDY) * t; drawHarm[(size_t) q] = v <= -70.0f ? -120.0f : v; }
        }
        lastDX = (float) k; lastDY = db;
    }
    repaint();
}

void OscScope::mouseDrag (const juce::MouseEvent& e)
{
    if (drawing != 0) drawAt (e.position, false);
}

void OscScope::mouseUp (const juce::MouseEvent&)
{
    if (drawing == 1 && onDrawWave) onDrawWave (drawCyc);
    if (drawing == 2 && onDrawHarmonics) onDrawHarmonics (drawHarm);
    drawing = 0; lastDX = -1.0f;
    repaint();
}

void OscScope::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || ! e.mods.isLeftButtonDown()) return;
    if (drawEnabled && ! e.mods.isShiftDown())
    {
        juce::Rectangle<float> wr, sr; layoutAreas (wr, sr);
        if (onDrawWave && wr.contains (e.position))
        {
            // Seed from one full displayed cycle. Preserve the existing waveform outside the brush stroke.
            const int R = juce::jlimit (64, 16384, drawResolution);
            drawCyc.assign ((size_t) R, 0.0f);
            std::vector<float> src = seedCycle ? seedCycle() : std::vector<float>();
            if (src.size() >= 4)                                       // one cycle given: resample it (linear, periodic)
                for (int i = 0; i < R; ++i)
                {
                    const double x = (double) i * (double) src.size() / (double) R;
                    const int i0 = (int) x; const float f = (float) (x - i0);
                    drawCyc[(size_t) i] = src[(size_t) i0 % src.size()] + (src[(size_t) (i0 + 1) % src.size()] - src[(size_t) i0 % src.size()]) * f;
                }
            else if (wave.size() >= 4)                                 // the display shows two cycles
                for (int i = 0; i < R; ++i)
                {
                    const double x = (double) i / (double) R * (double) wave.size() * 0.5;
                    const int i0 = (int) x; const float f = (float) (x - i0);
                    const int i1 = std::min ((int) wave.size() - 1, i0 + 1);
                    drawCyc[(size_t) i] = wave[(size_t) std::min ((int) wave.size() - 1, i0)] + (wave[(size_t) i1] - wave[(size_t) std::min ((int) wave.size() - 1, i0)]) * f;
                }
            seedCyc = drawCyc;
            drawing = 1; lastDX = -1.0f; drawAt (e.position, true); return;
        }
        if (onDrawHarmonics && ! sr.isEmpty() && sr.contains (e.position))
        {
            drawHarm = harm; drawHarm.resize (64, -120.0f);
            seedHarm = drawHarm;
            drawing = 2; lastDX = -1.0f; drawAt (e.position, true); return;
        }
        return; // drawing mode must not change the preview note when clicking outside a graph
    }
    // Shift-click changes the preview octave on an editable display.
    note = note >= 84 ? 24 : note + 12;
    renderNow();
}

void OscScope::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (r, 6.0f);
    g.setColour (col::outline); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
    auto inner = r.reduced (8.0f);
    auto head = inner.removeFromTop (16.0f);
    g.setFont (uiFont (11.0f, true)); g.setColour (colour);
    g.drawText ("OSCILLOSCOPE  " + juce::MidiMessage::getMidiNoteName (note, true, true, 4) + "  (" + juce::String (f0, f0 < 100 ? 1 : 0) + " Hz)",
                head, juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText ((peakLevel > 0 ? "peak " + juce::String (juce::Decibels::gainToDecibels (peakLevel, -120.0f), 1) + " dBFS   " : juce::String())
                + (drawEnabled ? "Drag to draw | Shift-click: note +1 oct" : "click: note +1 oct"), head, juce::Justification::centredRight);
    const auto& displayedWave = dispWave.empty() ? this->wave : dispWave;
    const auto& displayedHarmonics = dispHarm.empty() ? this->harm : dispHarm;
    if (caption.isNotEmpty())
    {
        g.setColour (colour); g.setFont (uiFont (11.0f, true));
        g.drawText ("ANIMATE  " + caption, head.withTrimmedLeft (220.0f), juce::Justification::centredLeft, true);
    }
    if (status.isNotEmpty() || displayedWave.empty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawText (status.isNotEmpty() ? status : juce::String ("rendering..."), inner, juce::Justification::centred);
        return;
    }
    juce::Rectangle<float> wr, sr;
    if (layout == Layout::WaveOnly) wr = inner;
    else if (layout == Layout::SideBySide) { wr = inner.removeFromLeft (inner.getWidth() * 0.55f).withTrimmedRight (8.0f); sr = inner; }
    else { wr = inner.removeFromTop (inner.getHeight() * 0.58f).withTrimmedBottom (6.0f); sr = inner; }
    // waveform: two cycles, grid at each half cycle
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    for (int q = 1; q < 4; ++q) g.drawVerticalLine ((int) (wr.getX() + wr.getWidth() * (float) q / 4.0f), wr.getY(), wr.getBottom());
    g.drawHorizontalLine ((int) wr.getCentreY(), wr.getX(), wr.getRight());
    if (peakLevel <= 1.0e-6f)
    {
        g.setColour (col::textDim); g.setFont (uiFont (12.0f)); g.drawText ("silent (Level 0, or the module needs an input / gate)", wr, juce::Justification::centred);
    }
    else
    {
        juce::Path p, fill;
        for (int k = 0; k < (int) displayedWave.size(); ++k)
        {
            const float x = wr.getX() + wr.getWidth() * (float) k / (float) (displayedWave.size() - 1);
            const float y = wr.getCentreY() - displayedWave[(size_t) k] * wr.getHeight() * 0.46f;
            if (k == 0) { p.startNewSubPath (x, y); fill.startNewSubPath (x, wr.getCentreY()); fill.lineTo (x, y); }
            else { p.lineTo (x, y); fill.lineTo (x, y); }
        }
        fill.lineTo (wr.getRight(), wr.getCentreY()); fill.closeSubPath();
        g.setColour (colour.withAlpha (0.13f)); g.fillPath (fill);
        g.setColour (colour.withAlpha (0.35f)); g.strokePath (p, juce::PathStrokeType (5.0f));      // glow
        g.setColour (colour.brighter (0.4f)); g.strokePath (p, juce::PathStrokeType (1.8f));
    }
    if (drawing == 1 && drawCyc.size() > 1)
    {
        // the stroke being drawn (yellow), shown over both cycles
        juce::Path d;
        const int N = (int) drawCyc.size();
        for (int k = 0; k <= 2 * N; ++k)
        {
            const float x = wr.getX() + wr.getWidth() * (float) k / (float) (2 * N);
            const float y = wr.getCentreY() - drawCyc[(size_t) (k % N)] * wr.getHeight() * 0.46f;
            if (k == 0) d.startNewSubPath (x, y); else d.lineTo (x, y);
        }
        g.setColour (juce::Colour (0xffffd166)); g.strokePath (d, juce::PathStrokeType (2.0f));
    }
    if (drawEnabled && drawing == 0)
    {
        g.setColour (juce::Colour (0xffffd166).withAlpha (0.5f));
        g.drawRect (wr, 1.0f); if (! sr.isEmpty()) g.drawRect (sr, 1.0f);
    }
    if (sr.isEmpty() || displayedHarmonics.empty()) return;
    // harmonic spectrum: bars, 0 .. -72 dB
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    for (float db : { -24.0f, -48.0f }) g.drawHorizontalLine ((int) (sr.getY() + sr.getHeight() * (-db / 72.0f)), sr.getX(), sr.getRight());
    const int K = 64;
    const float bw = sr.getWidth() / (float) K;
    for (int k = 0; k < K; ++k)
    {
        const float db = juce::jlimit (-72.0f, 0.0f, displayedHarmonics[(size_t) k]);
        const float h = sr.getHeight() * (1.0f + db / 72.0f);
        if (h <= 0.5f) continue;
        auto bar = juce::Rectangle<float> (sr.getX() + (float) k * bw + 0.5f, sr.getBottom() - h, std::max (1.0f, bw - 1.5f), h);
        g.setColour (colour.withAlpha (0.35f + 0.65f * (1.0f + db / 72.0f)));
        g.fillRect (bar);
    }
    if (drawing == 2 && drawHarm.size() == 64)
    {
        g.setColour (juce::Colour (0xffffd166).withAlpha (0.8f));
        for (int k = 0; k < K; ++k)
        {
            const float db = juce::jlimit (-72.0f, 0.0f, drawHarm[(size_t) k]);
            const float h = sr.getHeight() * (1.0f + db / 72.0f);
            if (h > 0.5f) g.fillRect (juce::Rectangle<float> (sr.getX() + (float) k * bw + 0.5f, sr.getBottom() - h, std::max (1.0f, bw - 1.5f), h));
        }
    }
    // live harmonics of the playing voice (white ticks), when the module reports them
    if (liveHarmonic && proc.engine.stats.activeVoices.load() > 0)
    {
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        for (int k = 0; k < K; ++k)
        {
            const float lv = liveHarmonic (k);
            if (lv <= 1.0e-4f) continue;
            const float db = juce::jlimit (-72.0f, 0.0f, 20.0f * std::log10 (lv));
            const float y = sr.getBottom() - sr.getHeight() * (1.0f + db / 72.0f);
            g.fillRect (juce::Rectangle<float> (sr.getX() + (float) k * bw, y - 1.0f, std::max (1.0f, bw - 1.5f), 2.0f));
        }
    }
    g.setColour (col::textDim); g.setFont (uiFont (9.5f));
    for (int k : { 1, 8, 16, 32, 64 })
        g.drawText (juce::String (k), juce::Rectangle<float> (sr.getX() + ((float) k - 1.0f) * bw, sr.getBottom() - 11.0f, 24.0f, 11.0f), juce::Justification::left);
    g.drawText ("harmonics (dB)", sr.withHeight (11.0f), juce::Justification::topRight);
}
} // namespace sgui
