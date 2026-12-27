// =============================================================================
//  Open Grid - Matrix 10 editor (see Matrix10Editor.h). Included by PluginEditor.cpp.
// =============================================================================
#include <cstring>

namespace sgui
{
using namespace sg::m10;

namespace
{
const char* kModeShort[kNumModes] = { "PM", "FM", "AM", "RM", "PD" };
const juce::Colour kNegCol { 0xffff8a5c }, kBCol { 0xffb48ead };
}

Matrix10Editor::Matrix10Editor (SpectraGridProcessor& p) : proc (p)
{
    for (auto* b : { &closeBtn, &algoBtn, &editABtn, &editBBtn, &copyBtn, &swapBtn, &clearBtn, &plantBtn, &newSeedBtn, &growBtn, &backBtn, &snapBtn })
        addAndMakeVisible (*b);
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    algoBtn.setTooltip ("Algorithm templates: a ready network for matrix A (or B). Amounts can be changed afterwards.");
    algoBtn.onClick = [this] { showAlgorithmMenu(); };
    editABtn.setTooltip ("Edit matrix A (the knobs)"); editBBtn.setTooltip ("Edit matrix B - Morph glides from A to B");
    editABtn.onClick = [this] { editB = false; repaint(); };
    editBBtn.onClick = [this] { editB = true; repaint(); };
    copyBtn.setTooltip ("Copy matrix A into B (a start for a morph)");
    copyBtn.onClick = [this]
    {
        auto n = node(); auto* m = m10(); if (! n || ! m) return;
        proc.pushUndo ("matrix 10 A > B");
        for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d) m->setCellB (s, d, n->p (cellParam (s, d)));
        prevDirty = true; repaint();
    };
    swapBtn.setTooltip ("Exchange matrix A and B");
    swapBtn.onClick = [this]
    {
        auto n = node(); auto* m = m10(); if (! n || ! m) return;
        proc.pushUndo ("matrix 10 swap A/B");
        for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d)
        { const float a = n->p (cellParam (s, d)), b = m->cellB (s, d); n->setParam (cellParam (s, d), b); m->setCellB (s, d, a); }
        prevDirty = true; repaint();
    };
    clearBtn.setTooltip ("Clear the matrix you are editing (A or B)");
    clearBtn.onClick = [this]
    {
        proc.pushUndo ("matrix 10 clear");
        for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d) setCell (s, d, 0.0f, false);
        repaint();
    };
    plantBtn.setTooltip ("Grow a whole sound from the Seed number in the chosen Seed Style (ratios, network, envelopes, waves). The same seed always gives the same sound.");
    plantBtn.onClick = [this] { plant(); };
    newSeedBtn.setTooltip ("A new random seed, planted at once");
    newSeedBtn.onClick = [this]
    {
        auto n = node(); if (! n) return;
        n->setParam (gSeed, (float) juce::Random::getSystemRandom().nextInt (10000));
        plant();
    };
    growBtn.setTooltip ("Six offspring of the current sound (Mutation sets how far they wander). Click one to hear it, Back returns.");
    growBtn.onClick = [this] { grow(); };
    backBtn.setTooltip ("Back to the sound before you picked an offspring");
    backBtn.onClick = [this] { if (! parent.empty()) { writeCore (parent, kOpBase, "matrix 10 back"); kidShown = -1; repaint(); } };
    snapBtn.setClickingTogglesState (true); snapBtn.setToggleState (true, juce::dontSendNotification);
    snapBtn.setTooltip ("Ratio knob snaps to musical ratios (0.5, 1, 1.5, 2, 3 ...). Off: free ratios.");
    snapBtn.onClick = [this] { snapRatios = snapBtn.getToggleState(); };

    for (auto [i, nm] : std::vector<std::pair<int, const char*>> { { gTune, "Tune" }, { gFine, "Fine" }, { gLevel, "Level" }, { gDepth, "Depth" },
                                                                    { gTame, "FB Tame" }, { gMorph, "Morph A>B" }, { gSpread, "Spread" }, { gDrift, "Drift" },
                                                                    { gKeyScale, "Key Scale" }, { gOS, "Oversampling" }, { gGuard, "Alias Guard" }, { gReset, "Phase" } })
        add (globals, i, -1, nm);
    for (auto [k, nm] : std::vector<std::pair<int, const char*>> { { oRatio, "Ratio" }, { oFine, "Fine" }, { oLevel, "Level" }, { oOut, "Out" }, { oPan, "Pan" },
                                                                    { oVel, "Velocity" }, { oWave, "Wave" }, { oMode, "Modulated by" }, { oFreqMode, "Frequency" },
                                                                    { oFixed, "Fixed Hz" }, { oA, "Attack" }, { oD, "Decay" }, { oS, "Sustain" }, { oR, "Release" } })
        add (opCtl, -1, k, nm);
    for (auto [i, nm] : std::vector<std::pair<int, const char*>> { { gSeed, "Seed" }, { gStyle, "Style" }, { gLife, "Seed Life" }, { gMutation, "Mutation" } })
        add (seedCtl, i, -1, nm);
    startTimerHz (30);
}

Matrix10Editor::~Matrix10Editor() = default;

std::shared_ptr<sg::Node> Matrix10Editor::node() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}
sg::Matrix10Node* Matrix10Editor::m10() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return dynamic_cast<sg::Matrix10Node*> (n->node.get());
    return nullptr;
}

Matrix10Editor::Control& Matrix10Editor::add (std::vector<std::unique_ptr<Control>>& list, int param, int opK, const juce::String& name)
{
    auto c = std::make_unique<Control>();
    c->param = param; c->opK = opK; c->name = name;
    list.push_back (std::move (c));
    return *list.back();
}

void Matrix10Editor::build (Control& c, const sg::ParamSpec& ps)
{
    c.slider.reset(); c.combo.reset();
    auto* cc = &c;
    if (ps.isChoice())
    {
        c.combo = std::make_unique<juce::ComboBox>();
        for (int k = 0; k < (int) ps.choices.size(); ++k) c.combo->addItem (ps.choices[(size_t) k], k + 1);
        c.combo->onChange = [this, cc]
        {
            auto n = node(); if (! n) return;
            const int idx = indexOf (*cc);
            const float v = (float) (cc->combo->getSelectedId() - 1);
            if (std::abs (n->p (idx) - v) < 0.5f) return;
            proc.pushUndo ("matrix 10");
            n->setParam (idx, v);
            prevDirty = true; repaint();
        };
        addAndMakeVisible (*c.combo);
        return;
    }
    c.slider = std::make_unique<juce::Slider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
    auto& s = *c.slider;
    s.setRange (0.0, 1.0, 0.0);
    s.setDoubleClickReturnValue (true, (double) ps.toNorm (ps.defV));
    s.setTextBoxStyle (juce::Slider::TextBoxBelow, true, 70, 14);
    s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    s.setColour (juce::Slider::rotarySliderFillColourId, col::accent);
    auto psCopy = ps;
    s.textFromValueFunction = [this, psCopy, cc] (double v)
    {
        float x = psCopy.fromNorm ((float) v);
        if (cc->opK == oRatio && snapRatios) x = snapRatioValue (x);
        return formatParam (psCopy, x);
    };
    s.onDragStart = [this, cc] { cc->dragging = true; proc.pushUndo ("matrix 10"); };
    s.onDragEnd = [cc] { cc->dragging = false; };
    s.onValueChange = [this, cc]
    {
        auto n = node(); if (! n) return;
        const int idx = indexOf (*cc);
        if (idx < 0 || idx >= n->numParams()) return;
        float v = n->spec.params[(size_t) idx].fromNorm ((float) cc->slider->getValue());
        if (cc->opK == oRatio && snapRatios) v = snapRatioValue (v);
        n->setParam (idx, v);
        prevDirty = true;
        if (cc->opK >= oA) repaint (envArea);
    };
    addAndMakeVisible (s);
}

bool Matrix10Editor::open (int id)
{
    nodeId = id;
    auto n = node();
    if (dynamic_cast<sg::Matrix10Node*> (n.get()) == nullptr) return false;
    for (auto* list : { &globals, &opCtl, &seedCtl })
        for (auto& c : *list) build (*c, n->spec.params[(size_t) (c->opK >= 0 ? opParam (0, c->opK) : c->param)]);
    selOp = juce::jlimit (0, kOps - 1, selOp);
    kids.clear(); parent.clear(); kidShown = -1;
    prevDirty = true;
    syncControls (true);
    resized();
    repaint();
    return true;
}

void Matrix10Editor::selectOperator (int o)
{
    selOp = juce::jlimit (0, kOps - 1, o);
    syncControls (true);
    repaint();
}

void Matrix10Editor::syncControls (bool force)
{
    auto n = node(); if (! n) return;
    for (auto* list : { &globals, &opCtl, &seedCtl })
        for (auto& c : *list)
        {
            const int idx = indexOf (*c);
            if (idx < 0 || idx >= n->numParams()) continue;
            const auto& ps = n->spec.params[(size_t) idx];
            if (c->slider && (force || ! c->dragging))
            {
                const double v = (double) ps.toNorm (n->p (idx));
                if (force || std::abs (v - c->slider->getValue()) > 1.0e-6) { c->slider->setValue (v, juce::dontSendNotification); c->slider->updateText(); }
            }
            if (c->combo)
            {
                const int cid = (int) std::lround (n->p (idx)) + 1;
                if (cid != c->combo->getSelectedId()) c->combo->setSelectedId (cid, juce::dontSendNotification);
            }
        }
    // fixed frequency knob only matters in Fixed mode
    for (auto& c : opCtl)
        if (c->opK == oFixed && c->slider) c->slider->setEnabled (n->pi (opParam (selOp, oFreqMode)) == 1);
}

void Matrix10Editor::layoutRow (std::vector<std::unique_ptr<Control>>& list, std::vector<int> which, juce::Rectangle<int> area, int cellW)
{
    for (int w : which)
        for (auto& c : list)
            if ((c->opK >= 0 ? c->opK : c->param) == w)
            {
                auto cell = area.removeFromLeft (cellW).reduced (2, 0);
                c->labelArea = cell.removeFromTop (14);
                if (c->combo) c->combo->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 24));
                if (c->slider) c->slider->setBounds (cell);
            }
}

void Matrix10Editor::resized()
{
    auto r = getLocalBounds().reduced (10);
    topArea = r.removeFromTop (40);
    {
        auto t = topArea;
        closeBtn.setBounds (t.removeFromRight (76).reduced (0, 6));
        t.removeFromRight (8);
        modulePresetsButton.setBounds (t.removeFromRight (124).reduced (0, 6));
        t.removeFromRight (64);                                        // the Random button sits next to Module Presets
        auditionButton.setBounds (t.removeFromRight (82).reduced (0, 6));
        if (t.getWidth() < 622) t = r.removeFromTop (38);
        else t.removeFromLeft (180);
        algoBtn.setBounds (t.removeFromLeft (104).reduced (2, 6));
        t.removeFromLeft (10);
        editABtn.setBounds (t.removeFromLeft (64).reduced (2, 6));
        editBBtn.setBounds (t.removeFromLeft (64).reduced (2, 6));
        copyBtn.setBounds (t.removeFromLeft (60).reduced (2, 6));
        swapBtn.setBounds (t.removeFromLeft (80).reduced (2, 6));
        clearBtn.setBounds (t.removeFromLeft (60).reduced (2, 6));
    }
    r.removeFromTop (6);
    globalArea = r.removeFromBottom (92);
    r.removeFromBottom (8);
    const int leftW = juce::jmin ((int) (r.getWidth() * 0.46f), r.getHeight() + 70);
    matrixArea = r.removeFromLeft (leftW);
    r.removeFromLeft (8);
    auto upper = r.removeFromTop ((int) (r.getHeight() * 0.56f));
    r.removeFromTop (8);
    netArea = upper.removeFromLeft ((int) (upper.getWidth() * 0.42f));
    upper.removeFromLeft (8);
    opArea = upper;
    seedArea = r.removeFromLeft ((int) (r.getWidth() * 0.46f));
    r.removeFromLeft (8);
    previewArea = r;

    // matrix geometry: label column + 10 cells + gap + OUT column, header row on top, legend below
    {
        auto m = matrixArea.toFloat().reduced (10.0f);
        m.removeFromTop (20.0f);                 // panel title
        const float labelW = 58.0f, headerH = 38.0f, legendH = 34.0f;
        cs = std::max (12.0f, std::min ((m.getWidth() - labelW - 14.0f) / 11.0f, (m.getHeight() - headerH - legendH) / 10.0f));
        gx = m.getX() + labelW;
        gy = m.getY() + headerH;
    }
    // operator panel
    {
        auto o = opArea.reduced (10);
        o.removeFromTop (22 + 30 + 6);           // title + operator tabs
        const int rowH = juce::jmax (1, (o.getHeight() - 4) / 3);
        auto row1 = o.removeFromTop (rowH);
        layoutRow (opCtl, { oRatio, oFine, oLevel, oOut, oPan, oVel }, row1, row1.getWidth() / 6);
        auto row2 = o.removeFromTop (juce::jmin (rowH, 56));
        const int cw = row2.getWidth() / 5;
        layoutRow (opCtl, { oWave, oMode, oFreqMode }, row2.removeFromLeft (cw * 3), cw);
        layoutRow (opCtl, { oFixed }, row2.removeFromLeft (cw), cw);
        snapBtn.setBounds (row2.removeFromLeft (cw).withSizeKeepingCentre (juce::jmax(1,cw - 4), 26));
        o.removeFromTop (4);
        auto row3 = o;
        envArea = row3.removeFromLeft (row3.getWidth() / 3).reduced (2, 6);
        layoutRow (opCtl, { oA, oD, oS, oR }, row3, row3.getWidth() / 4);
    }
    // seed panel: knobs on top, buttons, then the offspring tiles
    {
        auto s = seedArea.reduced (10);
        s.removeFromTop (22);
        auto row = s.removeFromTop (76);
        layoutRow (seedCtl, { gSeed, gStyle, gLife, gMutation }, row, row.getWidth() / 4);
        auto br = s.removeFromTop (34);
        const int bw = br.getWidth() / 4;
        plantBtn.setBounds (br.removeFromLeft (bw).reduced (3, 4));
        newSeedBtn.setBounds (br.removeFromLeft (bw).reduced (3, 4));
        growBtn.setBounds (br.removeFromLeft (bw).reduced (3, 4));
        backBtn.setBounds (br.reduced (3, 4));
    }
    // global strip
    {
        auto g = globalArea.reduced (10, 4);
        g.removeFromTop (16);
        const int n = 12;
        const int cw = g.getWidth() / n;
        layoutRow (globals, { gTune, gFine, gLevel, gDepth, gTame, gMorph, gSpread, gDrift, gKeyScale }, g.removeFromLeft (cw * 9), cw);
        layoutRow (globals, { gOS, gGuard, gReset }, g, cw);
    }
}

//------------------------------------------------------------------------------ helpers
float Matrix10Editor::cellValue (int src, int dst) const
{
    auto n = node(); if (! n) return 0.0f;
    if (editB) { if (auto* m = m10()) return m->cellB (src, dst); return 0.0f; }
    return n->p (cellParam (src, dst));
}

void Matrix10Editor::setCell (int src, int dst, float v, bool undo)
{
    auto n = node(); if (! n) return;
    v = juce::jlimit (-1.0f, 1.0f, v);
    if (std::abs (v) < 0.004f) v = 0.0f;
    if (undo) proc.pushUndo ("matrix 10 cell");
    if (dst == kOps) n->setParam (opParam (src, oOut), juce::jlimit (0.0f, 1.0f, v));
    else if (editB) { if (auto* m = m10()) m->setCellB (src, dst, v); }
    else n->setParam (cellParam (src, dst), v);
    prevDirty = true;
}

void Matrix10Editor::setParamUndo (int index, float v, const juce::String& what)
{
    auto n = node(); if (! n) return;
    proc.pushUndo (what);
    n->setParam (index, v);
    prevDirty = true;
}

std::vector<float> Matrix10Editor::readCore() const
{
    std::vector<float> v;
    auto n = node(); if (! n) return v;
    v.resize ((size_t) n->numParams());
    for (int i = 0; i < n->numParams(); ++i) v[(size_t) i] = n->p (i);
    return v;
}

void Matrix10Editor::writeCore (const std::vector<float>& v, int from, const juce::String& what)
{
    auto n = node(); if (! n) return;
    proc.pushUndo (what);
    for (int i = from; i < kCoreParams && i < (int) v.size() && i < n->numParams(); ++i) n->setParam (i, v[(size_t) i]);
    prevDirty = true;
    syncControls (true);
}

float Matrix10Editor::snapRatioValue (float v) const
{
    static const float r[] = { 0.125f, 0.25f, 0.5f, 0.75f, 1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 24, 28, 32 };
    float best = r[0];
    for (float x : r) if (std::abs (std::log (x / std::max (v, 0.01f))) < std::abs (std::log (best / std::max (v, 0.01f)))) best = x;
    return best;
}

uint64_t Matrix10Editor::paramSignature() const
{
    auto n = node(); if (! n) return 0;
    uint64_t sig = 1469598103934665603ull;
    auto mix = [&sig] (float f) { uint32_t u; std::memcpy (&u, &f, 4); sig = (sig ^ u) * 1099511628211ull; };
    for (int i = 0; i < n->numParams(); ++i) mix (n->p (i));
    if (auto* m = m10()) for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d) mix (m->cellB (s, d));
    mix ((float) prevKey);
    return sig;
}

//------------------------------------------------------------------------------ algorithms, seed
void Matrix10Editor::applyAlgorithm (int index, bool toB)
{
    const auto& algs = algorithms();
    if (index < 0 || index >= (int) algs.size()) return;
    auto n = node(); auto* m = m10(); if (! n || ! m) return;
    proc.pushUndo ("matrix 10 algorithm");
    const auto& a = algs[(size_t) index];
    auto put = [&] (int s, int d, float v) { if (toB) m->setCellB (s, d, v); else n->setParam (cellParam (s, d), v); };
    for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d) put (s, d, 0.0f);
    std::array<bool, kOps> used {};
    for (auto [s, d] : a.links) { put (s - 1, d - 1, s > d ? 0.4f : 0.25f); used[(size_t) (s - 1)] = used[(size_t) (d - 1)] = true; }
    for (int f : a.fb) { put (f - 1, f - 1, 0.25f); used[(size_t) (f - 1)] = true; }
    if (! toB)
    {
        for (int o = 0; o < kOps; ++o) n->setParam (opParam (o, oOut), 0.0f);
        for (int o : a.outs) { n->setParam (opParam (o - 1, oOut), a.outs.size() > 3 ? 0.7f : 1.0f); used[(size_t) (o - 1)] = true; }
        for (int o = 0; o < kOps; ++o) if (used[(size_t) o] && n->p (opParam (o, oLevel)) < 0.05f) n->setParam (opParam (o, oLevel), 1.0f);
    }
    prevDirty = true;
    syncControls (true);
    repaint();
}

void Matrix10Editor::plant()
{
    auto n = node(); if (! n) return;
    auto v = readCore();
    sg::m10::plantSeed (v, (uint32_t) n->pi (gSeed), n->pi (gStyle));
    writeCore (v, kOpBase, "matrix 10 plant seed");
    kids.clear(); parent.clear(); kidShown = -1;
    repaint();
}

void Matrix10Editor::grow()
{
    auto n = node(); if (! n) return;
    parent = readCore();
    kids.clear(); kidShown = -1;
    const float amt = n->p (gMutation);
    for (int k = 0; k < 6; ++k)
    {
        auto v = parent;
        sg::m10::mutate (v, (uint32_t) n->pi (gSeed) * 977u + growCounter * 131u + (uint32_t) k * 7919u, amt);
        kids.push_back (std::move (v));
    }
    ++growCounter;
    repaint();
}

bool Matrix10Editor::applyOffspring (int k)
{
    if (k < 0 || k >= (int) kids.size()) return false;
    writeCore (kids[(size_t) k], kOpBase, "matrix 10 offspring");
    kidShown = k;
    repaint();
    return true;
}

//------------------------------------------------------------------------------ output preview (the real module, rendered offline)
void Matrix10Editor::renderPreviewNow()
{
    auto live = node(); auto* lm = m10();
    if (! live || ! lm) return;
    auto nn = sg::Registry::get().create ("matrix10");
    auto* m = dynamic_cast<sg::Matrix10Node*> (nn.get());
    if (! m) return;
    for (int i = 0; i < live->numParams() && i < nn->numParams(); ++i) nn->setParam (i, live->p (i));
    for (int s = 0; s < kOps; ++s) for (int d = 0; d < kOps; ++d) m->setCellB (s, d, lm->cellB (s, d));
    nn->snapSmoothing();
    constexpr float sr = 48000.0f;
    nn->prepare (sr);
    sg::VoiceInfo vi; vi.note = prevKey; vi.velocity = 0.8f; vi.active = vi.gate = true;
    nn->noteOn (0, vi);
    const int nIn = (int) nn->spec.ins.size(), nOut = (int) nn->spec.outs.size();
    constexpr int B = 64;
    std::vector<std::vector<float>> ib ((size_t) nIn * 2, std::vector<float> (B, 0.0f)), ob ((size_t) nOut * 2, std::vector<float> (B, 0.0f));
    for (int ch = 0; ch < 2; ++ch)
    {
        std::fill (ib[(size_t) ch].begin(), ib[(size_t) ch].end(), (float) prevKey);
        std::fill (ib[(size_t) (2 + ch)].begin(), ib[(size_t) (2 + ch)].end(), 1.0f);
        std::fill (ib[(size_t) (4 + ch)].begin(), ib[(size_t) (4 + ch)].end(), nn->p (gMorph));
        std::fill (ib[(size_t) (6 + ch)].begin(), ib[(size_t) (6 + ch)].end(), nn->p (gDepth));
    }
    std::vector<const float*> ip; for (auto& b : ib) ip.push_back (b.data());
    std::vector<float*> op; for (auto& b : ob) op.push_back (b.data());
    sg::Ctx c; c.n = B; c.sr = sr; c.voice = 0; c.vi = &vi;
    constexpr int total = 8192, keep = 4096;
    std::vector<float> rec; rec.reserve (keep);
    for (int done = 0; done < total; done += B)
    {
        nn->process (c, ip.data(), op.data());
        if (done >= total - keep) for (int i = 0; i < B; ++i) rec.push_back (0.5f * (op[0][i] + op[1][i]));
    }
    // waveform: two cycles of the note
    prevF0 = sg::pitchToFreq ((float) prevKey + nn->p (gTune) + nn->p (gFine) * 0.01f);
    const int per = juce::jlimit (16, keep / 2, (int) std::lround (2.0f * sr / prevF0));
    prevWave.assign (rec.end() - per, rec.end());
    // spectrum: Blackman-Harris window, dB re the strongest bin
    std::vector<std::complex<float>> buf ((size_t) keep);
    for (int i = 0; i < keep; ++i)
    {
        const double a = 2.0 * sg::kPiD * (double) i / (double) (keep - 1);
        const double w = 0.35875 - 0.48829 * std::cos (a) + 0.14128 * std::cos (2 * a) - 0.01168 * std::cos (3 * a);
        buf[(size_t) i] = { (float) (rec[(size_t) i] * w), 0.0f };
    }
    sg::FFT::get (keep).perform (buf.data(), false);
    prevSpec.assign ((size_t) keep / 2, -160.0f);
    float mx = 1.0e-12f;
    for (int k = 1; k < keep / 2; ++k) mx = std::max (mx, std::abs (buf[(size_t) k]));
    for (int k = 1; k < keep / 2; ++k) prevSpec[(size_t) k] = 20.0f * std::log10 (std::abs (buf[(size_t) k]) / mx + 1.0e-9f);
    prevSig = paramSignature();
    prevDirty = false;
}

//------------------------------------------------------------------------------ timer
void Matrix10Editor::timerCallback()
{
    if (! isShowing()) return;
    auto n = node(); if (! n) return;
    syncControls (false);
    const uint64_t sig = paramSignature();
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (sig != prevSig && ! prevDirty) { prevDirty = true; prevChangedMs = now; }
    if (prevDirty && now - prevChangedMs > 120.0)
    {
        bool dragging = dragSrc >= 0;
        for (auto& c : opCtl) dragging |= c->dragging;
        for (auto& c : globals) dragging |= c->dragging;
        if (! dragging || now - prevChangedMs > 400.0) { renderPreviewNow(); prevChangedMs = now; repaint (previewArea); }
    }
    if (sig != liveSig) { liveSig = sig; repaint(); }
    else if (proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0) { repaint (matrixArea); repaint (netArea); repaint (opArea.withHeight (60)); }
}

//------------------------------------------------------------------------------ geometry
juce::Rectangle<float> Matrix10Editor::cellRect (int src, int dst) const
{
    const float x = gx + (float) dst * cs + (dst == kOps ? 12.0f : 0.0f);
    return { x, gy + (float) src * cs, cs, cs };
}
bool Matrix10Editor::cellAt (juce::Point<float> p, int& src, int& dst) const
{
    for (int s = 0; s < kOps; ++s)
        for (int d = 0; d <= kOps; ++d)
            if (cellRect (s, d).contains (p)) { src = s; dst = d; return true; }
    return false;
}
juce::Rectangle<float> Matrix10Editor::headerRect (int dst) const { return { gx + (float) dst * cs, gy - 36.0f, cs, 34.0f }; }
juce::Rectangle<float> Matrix10Editor::rowLabelRect (int src) const { return { gx - 56.0f, gy + (float) src * cs, 52.0f, cs }; }

float Matrix10Editor::netRadius() const { auto a = netArea.toFloat().reduced (14.0f).withTrimmedTop (18.0f); return std::max (20.0f, std::min (a.getWidth(), a.getHeight()) * 0.5f - 26.0f); }
juce::Point<float> Matrix10Editor::netPos (int o) const
{
    auto a = netArea.toFloat().reduced (14.0f).withTrimmedTop (18.0f);
    const float ang = -sg::kPi * 0.5f + sg::kTwoPi * (float) o / (float) kOps;
    return a.getCentre() + juce::Point<float> (std::cos (ang), std::sin (ang)) * netRadius();
}
int Matrix10Editor::netHit (juce::Point<float> p) const
{
    for (int o = 0; o < kOps; ++o) if (p.getDistanceFrom (netPos (o)) < 18.0f) return o;
    auto a = netArea.toFloat().reduced (14.0f).withTrimmedTop (18.0f);
    if (p.getDistanceFrom (a.getCentre()) < 24.0f) return kOps;
    return -1;
}
juce::Rectangle<float> Matrix10Editor::opTabRect (int o) const
{
    auto t = opArea.toFloat().reduced (10.0f).withTrimmedTop (24.0f).withHeight (28.0f);
    const float w = t.getWidth() / (float) kOps;
    return { t.getX() + w * (float) o, t.getY(), w - 3.0f, t.getHeight() };
}
juce::Rectangle<float> Matrix10Editor::offspringRect (int k) const
{
    auto s = seedArea.toFloat().reduced (10.0f);
    s.removeFromTop (22.0f + 76.0f + 34.0f + 8.0f);
    s.removeFromBottom (16.0f);
    const float w = s.getWidth() / 6.0f;
    const float side = std::min (w - 6.0f, s.getHeight());
    return juce::Rectangle<float> (w - 6.0f, side).withPosition (s.getX() + w * (float) k + 3.0f, s.getY());
}
juce::Rectangle<float> Matrix10Editor::keyRect (int k) const
{
    auto t = previewArea.toFloat().reduced (10.0f).withHeight (20.0f);
    return { t.getRight() - 3.0f * 44.0f + 44.0f * (float) k, t.getY(), 40.0f, 18.0f };
}

//------------------------------------------------------------------------------ painting
void Matrix10Editor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    g.setColour (col::text); g.setFont (uiFont (19.0f, true));
    g.drawText ("MATRIX 10", topArea.withWidth (170).reduced (4, 0), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText ("10-operator modulation matrix", topArea.withWidth (180).reduced (4, 0).translated (0, 14), juce::Justification::centredLeft);
    editABtn.setColour (juce::TextButton::buttonColourId, ! editB ? col::accent.withAlpha (0.35f) : col::panel2);
    editBBtn.setColour (juce::TextButton::buttonColourId, editB ? kBCol.withAlpha (0.45f) : col::panel2);
    auto panel = [&] (juce::Rectangle<int> a, const juce::String& t, juce::Colour c)
    {
        g.setColour (col::panel); g.fillRoundedRectangle (a.toFloat(), 6.0f);
        g.setColour (c.withAlpha (0.5f)); g.drawRoundedRectangle (a.toFloat().reduced (0.5f), 6.0f, 1.0f);
        g.setColour (c); g.setFont (uiFont (11.5f, true));
        g.drawText (t, a.reduced (10, 4).removeFromTop (16), juce::Justification::centredLeft);
    };
    panel (matrixArea, editB ? "MATRIX  B  (morph target)" : "MATRIX  A", editB ? kBCol : col::accent);
    panel (netArea, "NETWORK", col::select);
    panel (opArea, "OPERATOR " + juce::String (selOp + 1), m10OpColour (selOp));
    panel (seedArea, "SEED", col::warn);
    panel (previewArea, "OUTPUT", col::accent);
    panel (globalArea, "GLOBAL", col::textDim);
    drawMatrix (g);
    drawNetwork (g);
    drawOperator (g);
    drawSeed (g);
    drawPreview (g);
    g.setFont (uiFont (10.0f)); g.setColour (col::textDim);
    for (auto* list : { &globals, &opCtl, &seedCtl })
        for (auto& c : *list)
            if (! c->labelArea.isEmpty() && ((c->slider && c->slider->isVisible()) || (c->combo && c->combo->isVisible())))
                g.drawText (c->name, c->labelArea, juce::Justification::centred);
}

void Matrix10Editor::drawMatrix (juce::Graphics& g)
{
    auto n = node(); auto* m = m10(); if (! n || ! m) return;
    const float morph = n->p (gMorph);
    // column headers: destination + how it is modulated
    for (int d = 0; d < kOps; ++d)
    {
        auto h = headerRect (d);
        const bool sel = d == selOp;
        g.setColour (m10OpColour (d).withAlpha (sel ? 1.0f : 0.8f)); g.setFont (uiFont (std::min (13.0f, cs * 0.5f), true));
        g.drawText (juce::String (d + 1), h.removeFromTop (17.0f), juce::Justification::centred);
        const int md = juce::jlimit (0, kNumModes - 1, n->pi (opParam (d, oMode)));
        g.setColour (md == mPM ? col::textDim : col::warn); g.setFont (uiFont (std::min (10.5f, cs * 0.4f), md != mPM));
        g.drawText (kModeShort[md], h, juce::Justification::centred);
    }
    {
        auto h = cellRect (0, kOps).withY (gy - 36.0f).withHeight (34.0f);
        g.setColour (col::text); g.setFont (uiFont (std::min (11.0f, cs * 0.42f), true));
        g.drawText ("OUT", h, juce::Justification::centred);
    }
    // row labels with live level
    for (int s = 0; s < kOps; ++s)
    {
        auto l = rowLabelRect (s).reduced (0.0f, 2.0f);
        const float lv = juce::jlimit (0.0f, 1.0f, m->uiLevel[(size_t) s].load (std::memory_order_relaxed));
        g.setColour (col::panel2); g.fillRoundedRectangle (l, 3.0f);
        g.setColour (m10OpColour (s).withAlpha (0.35f)); g.fillRoundedRectangle (l.withWidth (l.getWidth() * lv), 3.0f);
        if (s == selOp) { g.setColour (m10OpColour (s)); g.drawRoundedRectangle (l, 3.0f, 1.2f); }
        g.setColour (m10OpColour (s)); g.setFont (uiFont (std::min (12.5f, cs * 0.48f), true));
        g.drawText (juce::String (s + 1), l.reduced (5.0f, 0.0f), juce::Justification::centredLeft);
        const float ratio = n->p (opParam (s, oRatio));
        g.setColour (col::textDim); g.setFont (uiFont (std::min (10.0f, cs * 0.38f)));
        g.drawText (n->pi (opParam (s, oFreqMode)) == 1 ? juce::String ((int) n->p (opParam (s, oFixed))) + "Hz" : juce::String (ratio, ratio < 10 ? 2 : 1),
                    l.reduced (4.0f, 0.0f), juce::Justification::centredRight);
    }
    // cells
    for (int s = 0; s < kOps; ++s)
        for (int d = 0; d <= kOps; ++d)
        {
            auto r = cellRect (s, d).reduced (1.5f);
            const bool outCol = d == kOps;
            juce::Colour bgc = outCol ? juce::Colour (0xff1d2230) : (s == d ? juce::Colour (0xff272c3a) : (s < d ? juce::Colour (0xff171a24) : juce::Colour (0xff1b1f2a)));
            if (s == hoverSrc && d == hoverDst) bgc = bgc.brighter (0.25f);
            g.setColour (bgc); g.fillRoundedRectangle (r, 3.0f);
            if (s == d && ! outCol) { g.setColour (juce::Colours::white.withAlpha (0.08f)); g.drawRoundedRectangle (r.reduced (1.0f), 3.0f, 1.0f); }
            const float v = outCol ? n->p (opParam (s, oOut)) : (editB ? m->cellB (s, d) : n->p (cellParam (s, d)));
            // ghost of the other matrix while morphing
            if (! outCol)
            {
                const float other = editB ? n->p (cellParam (s, d)) : m->cellB (s, d);
                if (other != 0.0f && (morph > 0.0f || editB))
                {
                    const float k = 0.3f + 0.7f * std::sqrt (std::min (1.0f, std::abs (other)));
                    g.setColour ((editB ? col::accent : kBCol).withAlpha (0.45f));
                    g.drawEllipse (r.withSizeKeepingCentre (r.getWidth() * k * 0.9f, r.getHeight() * k * 0.9f), 1.0f);
                }
            }
            if (v != 0.0f)
            {
                const float k = 0.25f + 0.75f * std::sqrt (std::min (1.0f, std::abs (v)));
                const auto c = outCol ? col::text : (v > 0.0f ? (editB ? kBCol : m10OpColour (s)) : kNegCol);
                g.setColour (c.withAlpha (0.4f + 0.6f * std::min (1.0f, std::abs (v))));
                g.fillEllipse (r.withSizeKeepingCentre (r.getWidth() * k * 0.9f, r.getHeight() * k * 0.9f));
                if (cs >= 34.0f || (s == hoverSrc && d == hoverDst))
                {
                    g.setColour (juce::Colours::black.withAlpha (0.75f)); g.setFont (uiFont (std::min (10.0f, cs * 0.3f), true));
                    g.drawText (juce::String (v, 2), r, juce::Justification::centred);
                }
            }
        }
    // guard: a small amber bar under a column whose depth the Alias Guard is easing
    for (int d = 0; d < kOps; ++d)
    {
        const float gd = m->uiGuard[(size_t) d].load (std::memory_order_relaxed);
        if (gd < 0.98f)
        {
            auto r = cellRect (kOps - 1, d); r = r.withY (r.getBottom() + 2.0f).withHeight (3.0f);
            g.setColour (col::warn.withAlpha (0.4f + 0.6f * (1.0f - gd))); g.fillRect (r);
        }
    }
    // legend / hover help
    auto lg = juce::Rectangle<float> (gx - 56.0f, gy + 10.0f * cs + 8.0f, 11.0f * cs + 68.0f, 28.0f);
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    juce::String t;
    if (hoverSrc >= 0 && hoverDst >= 0)
    {
        if (hoverDst == kOps) t << "Operator " << (hoverSrc + 1) << " in the output: " << juce::String (n->p (opParam (hoverSrc, oOut)), 2);
        else if (hoverSrc == hoverDst) t << "Operator " << (hoverSrc + 1) << " modulates itself (feedback)";
        else t << "Operator " << (hoverSrc + 1) << " modulates " << (hoverDst + 1) << (hoverSrc > hoverDst ? "  (same sample)" : "  (one sample later: a feedback path)");
        t << "   -   drag up / down, Shift = fine, double-click = on / off, right-click = values";
    }
    else
        t = "Row modulates column.  Below the diagonal = same sample, above = one sample later, diagonal = self feedback.  Headers: how the operator is modulated (click).";
    g.drawFittedText (t, lg.toNearestInt(), juce::Justification::topLeft, 2);
}

void Matrix10Editor::drawNetwork (juce::Graphics& g)
{
    auto n = node(); auto* m = m10(); if (! n || ! m) return;
    auto area = netArea.toFloat().reduced (14.0f).withTrimmedTop (18.0f);
    const auto centre = area.getCentre();
    juce::Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (netArea.reduced (2));
    // output hub
    g.setColour (col::panel2); g.fillEllipse (juce::Rectangle<float> (44.0f, 44.0f).withCentre (centre));
    g.setColour (col::text.withAlpha (0.8f)); g.setFont (uiFont (11.0f, true));
    g.drawText ("OUT", juce::Rectangle<float> (44.0f, 44.0f).withCentre (centre), juce::Justification::centred);
    // links
    for (int s = 0; s < kOps; ++s)
    {
        const auto ps = netPos (s);
        const float out = n->p (opParam (s, oOut));
        if (out > 0.0f)
        {
            const auto dir = (centre - ps); const float len = dir.getDistanceFromOrigin();
            const auto a = ps + dir * (18.0f / len), b = centre - dir * (24.0f / len);
            g.setColour (col::text.withAlpha (0.25f + 0.5f * out));
            g.drawArrow (juce::Line<float> (a, b), 1.0f + 2.5f * out, 8.0f, 7.0f);
        }
        for (int d = 0; d < kOps; ++d)
        {
            const float v = editB ? m->cellB (s, d) : n->p (cellParam (s, d));
            if (v == 0.0f) continue;
            const auto c = (v > 0.0f ? m10OpColour (s) : kNegCol).withAlpha (0.3f + 0.6f * std::min (1.0f, std::abs (v)));
            g.setColour (c);
            const float th = 1.0f + 3.0f * std::abs (v);
            if (s == d)
            {
                // self feedback: a loop outside the circle
                const auto outDir = (ps - centre) / std::max (1.0f, ps.getDistanceFrom (centre));
                const auto lc = ps + outDir * 24.0f;
                g.drawEllipse (juce::Rectangle<float> (18.0f, 18.0f).withCentre (lc), th);
                continue;
            }
            const auto pd = netPos (d);
            const auto dir = pd - ps; const float len = std::max (1.0f, dir.getDistanceFromOrigin());
            const auto nrm = juce::Point<float> (-dir.y, dir.x) / len;
            const auto ctrl = (ps + pd) * 0.5f + nrm * (len * 0.18f);
            const auto a = ps + dir * (17.0f / len), b = pd - dir * (20.0f / len);
            juce::Path p; p.startNewSubPath (a); p.quadraticTo (ctrl, b);
            g.strokePath (p, juce::PathStrokeType (th));
            // arrow head
            const auto tdir = (b - ctrl) / std::max (1.0f, b.getDistanceFrom (ctrl));
            juce::Path head; const auto tn = juce::Point<float> (-tdir.y, tdir.x);
            head.addTriangle (b, b - tdir * 9.0f + tn * 4.5f, b - tdir * 9.0f - tn * 4.5f);
            g.fillPath (head);
        }
    }
    if (linkFrom >= 0)
    {
        g.setColour (col::select.withAlpha (0.8f));
        g.drawArrow (juce::Line<float> (netPos (linkFrom), linkPos), 2.0f, 9.0f, 8.0f);
    }
    // operators
    for (int o = 0; o < kOps; ++o)
    {
        const auto p = netPos (o);
        const auto c = m10OpColour (o);
        const float lv = juce::jlimit (0.0f, 1.0f, m->uiLevel[(size_t) o].load (std::memory_order_relaxed));
        auto r = juce::Rectangle<float> (32.0f, 32.0f).withCentre (p);
        g.setColour (col::panel2); g.fillEllipse (r);
        g.setColour (c.withAlpha (0.18f + 0.6f * lv)); g.fillEllipse (r.reduced (2.0f));
        const float gd = m->uiGuard[(size_t) o].load (std::memory_order_relaxed);
        g.setColour (gd < 0.98f ? col::warn : c); g.drawEllipse (r, o == selOp ? 2.6f : 1.2f);
        g.setColour (col::text); g.setFont (uiFont (12.0f, true));
        g.drawText (juce::String (o + 1), r, juce::Justification::centred);
        g.setColour (col::textDim); g.setFont (uiFont (9.5f));
        const float ratio = n->p (opParam (o, oRatio));
        const juce::String tag = n->pi (opParam (o, oFreqMode)) == 1 ? juce::String ((int) n->p (opParam (o, oFixed))) + " Hz" : "x" + juce::String (ratio, ratio < 10 ? 2 : 1);
        const auto outDir = (p - centre) / std::max (1.0f, p.getDistanceFrom (centre));
        g.drawText (tag, juce::Rectangle<float> (56.0f, 12.0f).withCentre (p + outDir * 30.0f + juce::Point<float> (0.0f, outDir.y > 0.3f ? 6.0f : 0.0f)), juce::Justification::centred);
    }
    g.setColour (col::textDim.withAlpha (0.8f)); g.setFont (uiFont (9.5f));
    g.drawText ("click = edit  -  drag to another operator = connect  -  drag to OUT = output", netArea.reduced (10, 6), juce::Justification::bottomLeft);
}

void Matrix10Editor::drawOperator (juce::Graphics& g)
{
    auto n = node(); auto* m = m10(); if (! n || ! m) return;
    for (int o = 0; o < kOps; ++o)
    {
        auto r = opTabRect (o);
        const auto c = m10OpColour (o);
        g.setColour (o == selOp ? c.withAlpha (0.35f) : col::panel2); g.fillRoundedRectangle (r, 4.0f);
        const float lv = juce::jlimit (0.0f, 1.0f, m->uiLevel[(size_t) o].load (std::memory_order_relaxed));
        g.setColour (c.withAlpha (0.8f)); g.fillRect (r.withTrimmedTop (r.getHeight() - 3.0f).withWidth (r.getWidth() * lv));
        g.setColour (o == selOp ? col::text : c); g.setFont (uiFont (12.0f, true));
        g.drawText (juce::String (o + 1), r, juce::Justification::centred);
    }
    // envelope picture
    auto e = envArea.toFloat();
    g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (e, 4.0f);
    const float A = n->p (opParam (selOp, oA)), D = n->p (opParam (selOp, oD)), S = n->p (opParam (selOp, oS)), R = n->p (opParam (selOp, oR));
    const float tot = std::max (1.0f, A + D + R) * 1.25f;
    auto pr = e.reduced (6.0f, 8.0f);
    auto X = [&] (float ms) { return pr.getX() + pr.getWidth() * std::sqrt (ms / tot); };
    auto Y = [&] (float v) { return pr.getBottom() - pr.getHeight() * v; };
    juce::Path p; p.startNewSubPath (X (0), Y (0));
    p.lineTo (X (A), Y (1));
    for (int k = 1; k <= 24; ++k) { const float t = (float) k / 24.0f; p.lineTo (X (A + D * t), Y (S + (1.0f - S) * std::exp (-6.9f * t))); }
    const float hold = tot * 0.15f;
    p.lineTo (X (A + D + hold), Y (S));
    for (int k = 1; k <= 24; ++k) { const float t = (float) k / 24.0f; p.lineTo (X (A + D + hold + R * t), Y (S * std::exp (-6.9f * t))); }
    g.setColour (m10OpColour (selOp)); g.strokePath (p, juce::PathStrokeType (1.6f));
    g.setColour (col::textDim); g.setFont (uiFont (9.5f));
    g.drawText ("envelope", e.reduced (6.0f, 3.0f), juce::Justification::topLeft);
}

void Matrix10Editor::drawSeed (juce::Graphics& g)
{
    auto n = node(); if (! n) return;
    if (kids.empty())
    {
        auto s = offspringRect (0).withWidth ((float) seedArea.getWidth() - 24.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f));
        g.drawFittedText ("Plant grows a sound from the seed number in the chosen style.\nGrow makes six offspring of what you hear now: click one to hear it, Grow again from it to go further, Back to return.\nSeed Life: every note gets its own small variation.",
                          s.toNearestInt(), juce::Justification::topLeft, 5);
        return;
    }
    for (int k = 0; k < (int) kids.size(); ++k)
    {
        auto r = offspringRect (k);
        g.setColour (k == kidShown ? col::warn.withAlpha (0.25f) : col::panel2); g.fillRoundedRectangle (r, 4.0f);
        drawMatrix10Mini (g, r.reduced (5.0f), nullptr, &kids[(size_t) k]);
        if (k == kidShown) { g.setColour (col::warn); g.drawRoundedRectangle (r, 4.0f, 1.5f); }
    }
    g.setColour (col::textDim); g.setFont (uiFont (9.5f));
    auto lr = offspringRect (0);
    g.drawText ("offspring - click to hear", juce::Rectangle<float> (lr.getX(), lr.getBottom() + 2.0f, 300.0f, 12.0f), juce::Justification::left);
}

void Matrix10Editor::drawPreview (juce::Graphics& g)
{
    auto a = previewArea.toFloat().reduced (10.0f);
    a.removeFromTop (24.0f);
    static const char* keys[3] = { "C2", "C4", "C6" };
    static const int keyNotes[3] = { 36, 60, 84 };
    for (int k = 0; k < 3; ++k)
    {
        auto r = keyRect (k);
        g.setColour (prevKey == keyNotes[k] ? col::accent.withAlpha (0.35f) : col::panel2); g.fillRoundedRectangle (r, 3.0f);
        g.setColour (col::text); g.setFont (uiFont (10.0f, true)); g.drawText (keys[k], r, juce::Justification::centred);
    }
    auto wave = a.removeFromLeft (a.getWidth() * 0.34f).reduced (0.0f, 2.0f);
    a.removeFromLeft (8.0f);
    auto spec = a.reduced (0.0f, 2.0f);
    for (auto r : { wave, spec }) { g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (r, 4.0f); }
    // waveform
    if (prevWave.size() > 2)
    {
        float pk = 1.0e-6f; for (float v : prevWave) pk = std::max (pk, std::abs (v));
        juce::Path p;
        for (size_t i = 0; i < prevWave.size(); ++i)
        {
            const float x = wave.getX() + wave.getWidth() * (float) i / (float) (prevWave.size() - 1);
            const float y = wave.getCentreY() - wave.getHeight() * 0.44f * prevWave[i] / pk;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.4f));
    }
    g.setColour (col::textDim); g.setFont (uiFont (9.5f));
    g.drawText ("2 cycles", wave.reduced (5.0f, 3.0f), juce::Justification::topLeft);
    // spectrum: log frequency, 0 .. -120 dB
    if (prevSpec.size() > 8)
    {
        const float sr = 48000.0f, binHz = sr / (float) (prevSpec.size() * 2);
        auto X = [&] (float hz) { return spec.getX() + spec.getWidth() * std::log (juce::jlimit (20.0f, 24000.0f, hz) / 20.0f) / std::log (1200.0f); };
        auto Y = [&] (float db) { return spec.getBottom() - spec.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 120.0f) / 120.0f); };
        g.setColour (juce::Colours::white.withAlpha (0.06f));
        for (float db : { -20.0f, -40.0f, -60.0f, -80.0f, -100.0f }) g.drawHorizontalLine ((int) Y (db), spec.getX(), spec.getRight());
        for (float hz : { 100.0f, 1000.0f, 10000.0f }) g.drawVerticalLine ((int) X (hz), spec.getY(), spec.getBottom());
        juce::Path p; p.startNewSubPath (spec.getX(), spec.getBottom());
        const int cols = (int) spec.getWidth();
        for (int px = 0; px < cols; ++px)
        {
            const float hz0 = 20.0f * std::pow (1200.0f, (float) px / (float) cols), hz1 = 20.0f * std::pow (1200.0f, (float) (px + 1) / (float) cols);
            const int k0 = juce::jlimit (1, (int) prevSpec.size() - 1, (int) (hz0 / binHz)), k1 = juce::jlimit (k0, (int) prevSpec.size() - 1, (int) (hz1 / binHz));
            float db = -160.0f; for (int k = k0; k <= k1; ++k) db = std::max (db, prevSpec[(size_t) k]);
            p.lineTo (spec.getX() + (float) px, Y (db));
        }
        p.lineTo (spec.getRight(), spec.getBottom()); p.closeSubPath();
        g.setColour (col::accent.withAlpha (0.45f)); g.fillPath (p);
        g.setColour (col::warn.withAlpha (0.7f)); g.drawVerticalLine ((int) X (prevF0), spec.getY(), spec.getBottom());
        g.setColour (col::textDim); g.setFont (uiFont (9.5f));
        g.drawText ("100", juce::Rectangle<float> (X (100.0f) + 2.0f, spec.getBottom() - 12.0f, 30.0f, 11.0f), juce::Justification::left);
        g.drawText ("1k", juce::Rectangle<float> (X (1000.0f) + 2.0f, spec.getBottom() - 12.0f, 30.0f, 11.0f), juce::Justification::left);
        g.drawText ("10k", juce::Rectangle<float> (X (10000.0f) + 2.0f, spec.getBottom() - 12.0f, 30.0f, 11.0f), juce::Justification::left);
        g.drawText ("spectrum 0.1 s after the note, 0 to -120 dB (aliasing shows as lines off the pattern)", spec.reduced (5.0f, 3.0f), juce::Justification::topLeft);
    }
}

//------------------------------------------------------------------------------ menus
void Matrix10Editor::showCellMenu (int src, int dst)
{
    juce::PopupMenu menu;
    const bool outCol = dst == kOps;
    const float vals[] = { 0.0f, 0.1f, 0.25f, 0.4f, 0.6f, 0.8f, 1.0f, -0.25f, -0.5f };
    for (int i = 0; i < (outCol ? 7 : 9); ++i) menu.addItem (1 + i, juce::String (vals[i], 2));
    if (! outCol)
    {
        menu.addSeparator();
        menu.addItem (20, "Clear row " + juce::String (src + 1) + " (what it modulates)");
        menu.addItem (21, "Clear column " + juce::String (dst + 1) + " (what modulates it)");
    }
    juce::Component::SafePointer<Matrix10Editor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options(), [safe, src, dst, outCol, vals] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r >= 1 && r <= 9) safe->setCell (src, dst, vals[r - 1]);
        else if (r == 20) { safe->proc.pushUndo ("matrix 10 clear row"); for (int d = 0; d < kOps; ++d) safe->setCell (src, d, 0.0f, false); }
        else if (r == 21) { safe->proc.pushUndo ("matrix 10 clear column"); for (int s = 0; s < kOps; ++s) safe->setCell (s, dst, 0.0f, false); }
        (void) outCol;
        safe->repaint();
    });
}

void Matrix10Editor::showModeMenu (int dst)
{
    auto n = node(); if (! n) return;
    juce::PopupMenu menu;
    const int cur = n->pi (opParam (dst, oMode));
    static const char* help[kNumModes] = { "PM - phase modulation (classic FM sound)", "FM (TZ) - linear through-zero frequency modulation",
                                           "AM - amplitude modulation", "Ring - ring modulation", "Phase Dist - modulators bend the phase (Casio-style)" };
    for (int k = 0; k < kNumModes; ++k) menu.addItem (1 + k, help[k], true, k == cur);
    juce::Component::SafePointer<Matrix10Editor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options(), [safe, dst] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        safe->setParamUndo (opParam (dst, oMode), (float) (r - 1), "matrix 10 mode");
        safe->syncControls (true); safe->repaint();
    });
}

void Matrix10Editor::showAlgorithmMenu()
{
    juce::PopupMenu menu, toB;
    const auto& algs = algorithms();
    for (int i = 0; i < (int) algs.size(); ++i) { menu.addItem (1 + i, algs[(size_t) i].name); toB.addItem (101 + i, algs[(size_t) i].name); }
    menu.addSeparator();
    menu.addSubMenu ("Load into matrix B (morph target)", toB);
    juce::Component::SafePointer<Matrix10Editor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&algoBtn), [safe] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r > 100) safe->applyAlgorithm (r - 101, true); else safe->applyAlgorithm (r - 1, false);
    });
}

//------------------------------------------------------------------------------ mouse
void Matrix10Editor::mouseDown (const juce::MouseEvent& e)
{
    const auto p = e.position;
    int s, d;
    if (cellAt (p, s, d))
    {
        if (e.mods.isPopupMenu()) { showCellMenu (s, d); return; }
        dragSrc = s; dragDst = d; dragStartY = p.y;
        auto n = node();
        dragStartV = d == kOps ? (n ? n->p (opParam (s, oOut)) : 0.0f) : cellValue (s, d);
        undoPushed = false;
        if (d < kOps) selectOperator (d);
        return;
    }
    for (int dd = 0; dd < kOps; ++dd) if (headerRect (dd).contains (p)) { selectOperator (dd); showModeMenu (dd); return; }
    for (int ss = 0; ss < kOps; ++ss) if (rowLabelRect (ss).contains (p)) { selectOperator (ss); return; }
    for (int o = 0; o < kOps; ++o) if (opTabRect (o).contains (p)) { selectOperator (o); return; }
    for (int k = 0; k < (int) kids.size(); ++k) if (offspringRect (k).contains (p)) { applyOffspring (k); return; }
    static const int keyNotes[3] = { 36, 60, 84 };
    for (int k = 0; k < 3; ++k) if (keyRect (k).contains (p)) { prevKey = keyNotes[k]; prevDirty = true; prevChangedMs = 0.0; renderPreviewNow(); repaint (previewArea); return; }
    if (netArea.contains (p.toInt()))
    {
        const int h = netHit (p);
        if (h >= 0 && h < kOps) { linkFrom = h; linkPos = p; selectOperator (h); }
    }
}

void Matrix10Editor::mouseDrag (const juce::MouseEvent& e)
{
    if (dragSrc >= 0)
    {
        if (! undoPushed && std::abs (e.position.y - dragStartY) > 1.0f) { proc.pushUndo ("matrix 10 cell"); undoPushed = true; }
        if (! undoPushed) return;
        const float scale = e.mods.isShiftDown() ? 0.0015f : 0.006f;
        float v = dragStartV + (dragStartY - e.position.y) * scale;
        if (dragDst == kOps) v = juce::jlimit (0.0f, 1.0f, v);
        setCell (dragSrc, dragDst, v, false);
        repaint (matrixArea); repaint (netArea);
        return;
    }
    if (linkFrom >= 0) { linkPos = e.position; repaint (netArea); }
}

void Matrix10Editor::mouseUp (const juce::MouseEvent& e)
{
    if (linkFrom >= 0)
    {
        const int h = netHit (e.position);
        if (h == kOps) { auto n = node(); if (n) setParamUndo (opParam (linkFrom, oOut), n->p (opParam (linkFrom, oOut)) > 0.0f ? 0.0f : 1.0f, "matrix 10 output"); }
        else if (h >= 0 && h != linkFrom)
        {
            if (cellValue (linkFrom, h) == 0.0f) setCell (linkFrom, h, linkFrom > h ? 0.4f : 0.25f);
            selectOperator (h);
        }
        else if (h == linkFrom && e.getDistanceFromDragStart() > 30)
        {
            if (cellValue (h, h) == 0.0f) setCell (h, h, 0.25f);      // drag out of an operator and back onto it: self feedback
        }
        linkFrom = -1;
        repaint();
    }
    dragSrc = dragDst = -1;
}

void Matrix10Editor::mouseDoubleClick (const juce::MouseEvent& e)
{
    int s, d;
    if (! cellAt (e.position, s, d)) return;
    auto n = node(); if (! n) return;
    const float cur = d == kOps ? n->p (opParam (s, oOut)) : cellValue (s, d);
    setCell (s, d, cur != 0.0f ? 0.0f : (d == kOps ? 1.0f : (s > d ? 0.4f : 0.25f)));
    repaint();
}

void Matrix10Editor::mouseMove (const juce::MouseEvent& e)
{
    int s = -1, d = -1;
    if (! cellAt (e.position, s, d)) s = d = -1;
    if (s != hoverSrc || d != hoverDst) { hoverSrc = s; hoverDst = d; repaint (matrixArea); }
}

void Matrix10Editor::mouseExit (const juce::MouseEvent&)
{
    if (hoverSrc >= 0) { hoverSrc = hoverDst = -1; repaint (matrixArea); }
}

void Matrix10Editor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    int s, d;
    if (! cellAt (e.position, s, d)) { juce::Component::mouseWheelMove (e, w); return; }
    auto n = node(); if (! n) return;
    const float cur = d == kOps ? n->p (opParam (s, oOut)) : cellValue (s, d);
    const float step = (e.mods.isShiftDown() ? 0.01f : 0.05f) * (w.deltaY > 0 ? 1.0f : -1.0f);
    setCell (s, d, cur + step);
    repaint (matrixArea); repaint (netArea);
}
} // namespace sgui
