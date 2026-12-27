// Compiled only as part of ModuleEditors.cpp (it defines SG_MODULE_EDITORS_IMPL); if the IDE builds this file on its own
// it compiles to nothing.
#ifdef SG_MODULE_EDITORS_IMPL
// =============================================================================
//  v61 full-screen editors: Pro EQ (analyser + draggable bands) and Limiter (gain-reduction history + true-peak meter).
//  Included by ModuleEditors.cpp (member functions of ModuleEditorOverlay).
// =============================================================================

namespace
{
    const juce::Colour proEqBandColours[8] = { juce::Colour (0xff5ee8d2), juce::Colour (0xff54a0ff), juce::Colour (0xffa29bfe), juce::Colour (0xfffeca57),
                                               juce::Colour (0xffff9f6b), juce::Colour (0xffff6b9d), juce::Colour (0xff7bed9f), juce::Colour (0xff70d6ff) };
    const char* proEqTypeShort[8] = { "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass", "Tilt" };
    const char* proEqChanShort[5] = { "ST", "M", "S", "L", "R" };
    juce::String proEqHz (float hz) { return hz >= 1000.0f ? juce::String (hz / 1000.0f, hz >= 10000.0f ? 1 : 2) + "k" : juce::String ((int) std::round (hz)); }
}

std::shared_ptr<sg::Node> ModuleEditorOverlay::currentNode() const
{
    const juce::ScopedLock lock (proc.patchLock);
    if (auto* entry = proc.patch.find (nodeId)) return entry->node;
    return {};
}

juce::Rectangle<float> ModuleEditorOverlay::proEqPlot() const
{
    return compressorGraphArea().reduced (16.0f, 8.0f).withTrimmedTop (30.0f).withTrimmedBottom (34.0f).withTrimmedLeft (26.0f);
}

float ModuleEditorOverlay::proEqX (float hz) const
{
    const auto p = proEqPlot();
    return p.getX() + p.getWidth() * std::log (juce::jlimit (10.0f, 30000.0f, hz) / 20.0f) / std::log (1000.0f);
}
float ModuleEditorOverlay::proEqHzAt (float x) const
{
    const auto p = proEqPlot();
    return juce::jlimit (10.0f, 22000.0f, 20.0f * std::pow (1000.0f, (x - p.getX()) / std::max (1.0f, p.getWidth())));
}
float ModuleEditorOverlay::proEqY (float db) const
{
    const auto p = proEqPlot();
    return p.getCentreY() - db / proEqRange * p.getHeight() * 0.5f;
}
float ModuleEditorOverlay::proEqDbAt (float y) const
{
    const auto p = proEqPlot();
    return juce::jlimit (-30.0f, 30.0f, (p.getCentreY() - y) / std::max (1.0f, p.getHeight() * 0.5f) * proEqRange);
}

juce::Point<float> ModuleEditorOverlay::proEqNodePos (const sg::Node& n, int b) const
{
    using namespace sg::proeq;
    const int t = n.pi (bandBase(b) + pType);
    const float gain = (t == LowCut || t == HighCut || t == Notch || t == BandPass) ? 0.0f : n.p (bandBase(b) + pGain);
    return { proEqX (n.p (bandBase(b) + pFreq)), proEqY (gain) };
}

int ModuleEditorOverlay::proEqHit (juce::Point<float> pos) const
{
    auto node = currentNode();
    if (node == nullptr) return -1;
    int best = -1; float bestD = 14.0f;
    for (int b = 0; b < sg::proeq::kBands; ++b)
    {
        if (node->p (sg::proeq::bandBase(b) + sg::proeq::pOn) < 0.5f) continue;
        const float d = proEqNodePos (*node, b).getDistanceFrom (pos);
        if (d < bestD) { bestD = d; best = b; }
    }
    return best;
}

void ModuleEditorOverlay::proEqSelect (int b)
{
    proEqSel = b;
    juceDspParams->setVisible (b >= 0 || b == -2);
    using G = ParamPanel::Group;
    using namespace sg::proeq;
    std::vector<G> groups;
    if (b >= 0)
    {
        const int o = bandBase(b);
        groups.push_back (G { "Band " + juce::String (b + 1), { o+pType, o+pFreq, o+pGain, o+pQ, slopeParam(b), o+pChan, targetParam(b), spectralParam(b) }, proEqBandColours[b % 8] });
        auto n = currentNode();
        if (n)
            groups.push_back (G { "Dynamic", { o+pDynRange, o+pDynThr, detectorParam(b), ratioParam(b), pAttack, pRelease }, juce::Colour (0xffffbd6d) });
        if (n && n->pi(targetParam(b)) != TargetAll)
            groups.push_back (G { "Transient / sustain", { pTSSens, pTSRelease }, juce::Colour (0xffff6b9d) });
    }
    if (b == -2) groups.push_back (G { "Global settings", { pAnalyzer, pOutput, pAutoGain, pDrive, pAttack, pRelease, pTSSens, pTSRelease }, juce::Colour (0xff5ee8d2) });
    // ParamPanel normally appends every unlisted parameter to More. Explicitly hide them.
    G hidden { "__hidden__", {}, {} };
    for (int i=0; i<kNumParams; ++i)
    {
        bool shown=false;
        for (const auto& group: groups) for (int param: group.params) if (param==i) shown=true;
        if (!shown) hidden.params.push_back(i);
    }
    groups.push_back(std::move(hidden));
    juceDspParams->setNode (nodeId, groups, "Pro EQ");
    resized();
    repaint();
}

void ModuleEditorOverlay::proEqSetParam (int index, float value)
{
    const juce::ScopedLock lock (proc.patchLock);
    if (auto* entry = proc.patch.find (nodeId)) entry->node->setParam (index, value);
}

void ModuleEditorOverlay::proEqUpdateSpectrum()
{
    auto node = currentNode();
    if (node == nullptr) return;
    constexpr int order = 12, N = 1 << order;
    static juce::dsp::FFT fft (order);
    static std::vector<float> window;
    if ((int) window.size() != N)
    {
        window.resize (N);
        for (int i = 0; i < N; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) N);
    }
    if(proEqMatchCapture) {
        auto* eq=dynamic_cast<sg::ProEQNode*>(node.get());
        if(!eq || !(eq->connectedIns.load(std::memory_order_relaxed)&2u)) proEqMatchCapture=false;
        else if(eq->pre.sequence()>=proEqMatchSequence+N && eq->sidechain.sequence()>=N) {
            proEqMatchSequence=eq->pre.sequence();
            std::array<float,2*N> a{}, b{};
            eq->pre.readLatest(a.data(),N); eq->sidechain.readLatest(b.data(),N);
            double ea=0,eb=0;
            for(int i=0;i<N;++i){a[i]*=window[i]; b[i]*=window[i]; ea+=a[i]*a[i]; eb+=b[i]*b[i];}
            if(ea>1e-6 && eb>1e-6) {
                fft.performFrequencyOnlyForwardTransform(a.data()); fft.performFrequencyOnlyForwardTransform(b.data());
                const float sr=(float)proc.getSampleRate();
                for(int j=0;j<12;++j){
                    const float f=80.f*std::pow(2.f,j*.65f); if(f>sr*.4f) continue;
                    const int lo=std::max(1,(int)(f*.8f*N/sr)), hi=std::min(N/2-1,(int)(f*1.25f*N/sr));
                    for(int k=lo;k<=hi;++k){proEqMatchSource[j]+=a[k]*a[k]/ea; proEqMatchReference[j]+=b[k]*b[k]/eb;}
                }
                ++proEqMatchFrames;
            }
        }
    }
    const int analyzer = node->pi (sg::proeq::pAnalyzer);
    for (int which = 0; which < 3; ++which)
    {
        auto& out = which == 0 ? proEqSpecPost : which == 1 ? proEqSpecPre : proEqSpecSidechain;
        const bool want = which == 0 ? (analyzer == 2 || analyzer == 3) : which == 1 ? (analyzer == 1 || analyzer == 3) : (analyzer != 0 && (node->connectedIns.load(std::memory_order_relaxed)&2u));
        if (! want) { out.clear(); continue; }
        const auto* ring = node->displayRingN (which);
        if (ring == nullptr) { out.clear(); continue; }
        std::vector<float> buf ((size_t) N * 2, 0.0f);
        ring->readLatest (buf.data(), N);
        for (int i = 0; i < N; ++i) buf[(size_t) i] *= window[(size_t) i];
        fft.performFrequencyOnlyForwardTransform (buf.data());
        if ((int) out.size() != N / 2) out.assign ((size_t) N / 2, -120.0f);
        const float norm = 4.0f / (float) N;
        for (int k = 1; k < N / 2; ++k)
        {
            // +3 dB/oct tilt so pink material reads flat (the usual analyser convention)
            const float hz = (float) k * (float) proc.getSampleRate() / (float) N;
            const float db = juce::Decibels::gainToDecibels (buf[(size_t) k] * norm, -120.0f) + 3.0f * std::log2 (std::max (20.0f, hz) / 1000.0f);
            auto& v = out[(size_t) k];
            v = db > v ? v + (db - v) * 0.6f : v + (db - v) * 0.12f;      // fast rise, slow fall
        }
    }
}

void ModuleEditorOverlay::drawProEQ (juce::Graphics& g)
{
    const auto area = compressorGraphArea();
    g.setColour (col::panel); g.fillRoundedRectangle (area, 8.0f);
    auto node = currentNode();
    auto* eq = dynamic_cast<sg::ProEQNode*> (node.get());
    if (eq == nullptr) return;
    using namespace sg::proeq;
    const auto plot = proEqPlot();
    const double sr = std::max (8000.0, proc.getSampleRate());
    // header
    auto head = area.reduced (18.0f, 8.0f).removeFromTop (22.0f);
    g.setFont (uiFont (12.0f, true));
    g.setColour (juce::Colour (0xff5ee8d2));
    int active = 0;
    for (int b = 0; b < kBands; ++b) active += eq->p (bandBase(b) + pOn) > 0.5f ? 1 : 0;
    g.drawText ("PRO EQ  " + juce::String (active) + " / 30 bands", head.removeFromLeft (200.0f), juce::Justification::centredLeft);
    auto settings = head.removeFromRight (80.0f);
    g.setColour (col::textDim); g.drawRoundedRectangle(settings.reduced(2),4,1); g.drawText("Settings",settings,juce::Justification::centred);
    auto ab = head.removeFromRight(76.0f);
    auto match = head.removeFromRight(82.0f);
    g.drawText(proEqMatchCapture ? (proEqMatchFrames < 8 ? "Capture " + juce::String(proEqMatchFrames) + "/8" : juce::String("Apply Match")) : juce::String("EQ Match"), match, juce::Justification::centred);
    g.drawText(eq->comparisonActive == 0 ? "A / B" : "B / A", ab, juce::Justification::centred);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    const int listen = eq->pi (pListen);
    g.drawText (listen > 0 ? juce::String ("LISTENING to band ") + juce::String (listen) + "  (Listen = Off to stop)"
                           : juce::String ("double-click: add band   |   drag: freq / gain   |   wheel: Q   |   right-click: menu   |   Alt + drag: listen"),
                head, juce::Justification::centredRight);
    // grid
    g.setFont (uiFont (9.5f));
    for (float f : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f })
    {
        const float x = proEqX (f);
        g.setColour (col::grid); g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (col::textDim); g.drawText (proEqHz (f), juce::Rectangle<float> (x - 20.0f, plot.getBottom() + 2.0f, 40.0f, 12.0f), juce::Justification::centred);
    }
    for (float db : { -24.0f, -18.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f, 18.0f, 24.0f })
    {
        if (std::abs (db) > proEqRange) continue;
        const float y = proEqY (db);
        g.setColour (db == 0.0f ? col::outline : col::grid); g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
        g.setColour (col::textDim); g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 26.0f, y - 6.0f, 22.0f, 12.0f), juce::Justification::centredRight);
    }
    // analyser (0 dB at the top third, 72 dB range)
    auto drawSpec = [&] (const std::vector<float>& s, juce::Colour c, bool fill)
    {
        if (s.size() < 8) return;
        juce::Path pth; bool started = false;
        const float binHz = (float) sr / (float) (s.size() * 2);
        float lastX = -1.0f;
        for (size_t k = 1; k < s.size(); ++k)
        {
            const float hz = (float) k * binHz;
            if (hz < 18.0f) continue;
            if (hz > 22000.0f) break;
            const float x = proEqX (hz);
            if (x - lastX < 1.5f && k + 1 < s.size()) continue;
            lastX = x;
            const float y = juce::jlimit (plot.getY(), plot.getBottom(), plot.getY() + plot.getHeight() * (-s[k] - 6.0f) / 84.0f);
            if (! started) { pth.startNewSubPath (x, plot.getBottom()); pth.lineTo (x, y); started = true; } else pth.lineTo (x, y);
        }
        if (! started) return;
        if (fill)
        {
            juce::Path f = pth; f.lineTo (lastX, plot.getBottom()); f.closeSubPath();
            g.setGradientFill (juce::ColourGradient (c.withAlpha (0.28f), 0, plot.getY(), c.withAlpha (0.03f), 0, plot.getBottom(), false));
            g.fillPath (f);
        }
        g.setColour (c.withAlpha (fill ? 0.55f : 0.35f)); g.strokePath (pth, juce::PathStrokeType (1.0f));
    };
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (plot.getSmallestIntegerContainer());
        drawSpec (proEqSpecPre, juce::Colour (0xff8a99b0), false);
        drawSpec (proEqSpecSidechain, juce::Colour (0xffe6aa66), false);
        drawSpec (proEqSpecPost, juce::Colour (0xff5ee8d2), true);
    }
    // band curves + the summed response (stereo / mid / side drawn as separate sums when used)
    const int W = std::max (2, (int) plot.getWidth());
    std::vector<float> sum[3];
    for (auto& v : sum) v.assign ((size_t) W, 0.0f);
    bool usesChan[3] { true, false, false };
    for (int b = 0; b < kBands; ++b)
    {
        const int o = bandBase(b);
        if (eq->p (o + pOn) < 0.5f) continue;
        const int t = eq->pi (o + pType), ch = eq->pi (o + pChan);
        const float gainNow = eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed);
        Coef st[8]; const int ns = design (t, eq->p (o + pFreq), gainNow, eq->p (o + pQ), sr, st, 1 + std::clamp(eq->pi(slopeParam(b)),0,7));
        const int lane = ch == Mid ? 1 : ch == Side ? 2 : 0;
        if (lane > 0) usesChan[lane] = true;
        juce::Path band, fillP;
        const float y0 = proEqY (0.0f);
        for (int i = 0; i < W; ++i)
        {
            const float x = plot.getX() + (float) i, hz = proEqHzAt (x);
            const float db = (float) magDb (st, ns, hz, sr);
            sum[(size_t) lane][(size_t) i] += db;
            if (lane == 0 && ch != Left && ch != Right) { /* stereo bands also count for mid and side */ sum[1][(size_t) i] += db; sum[2][(size_t) i] += db; }
            const float y = juce::jlimit (plot.getY(), plot.getBottom(), proEqY (db));
            if (i == 0) { band.startNewSubPath (x, y); fillP.startNewSubPath (x, y0); fillP.lineTo (x, y); } else { band.lineTo (x, y); fillP.lineTo (x, y); }
        }
        fillP.lineTo (plot.getRight(), y0); fillP.closeSubPath();
        const auto c = proEqBandColours[b % 8];
        g.setColour (c.withAlpha (proEqSelected[b] ? 0.22f : 0.10f)); g.fillPath (fillP);
        g.setColour (c.withAlpha (proEqSelected[b] ? 0.9f : 0.45f)); g.strokePath (band, juce::PathStrokeType (proEqSelected[b] ? 1.6f : 1.0f));
    }
    auto drawSum = [&] (const std::vector<float>& s, juce::Colour c, float width)
    {
        juce::Path pth;
        for (int i = 0; i < W; ++i)
        {
            const float y = juce::jlimit (plot.getY(), plot.getBottom(), proEqY (s[(size_t) i]));
            if (i == 0) pth.startNewSubPath (plot.getX(), y); else pth.lineTo (plot.getX() + (float) i, y);
        }
        g.setColour (c); g.strokePath (pth, juce::PathStrokeType (width));
    };
    if (usesChan[1]) drawSum (sum[1], juce::Colour (0xffffc857).withAlpha (0.85f), 1.4f);
    if (usesChan[2]) drawSum (sum[2], juce::Colour (0xffff6b9d).withAlpha (0.85f), 1.4f);
    drawSum (sum[0], juce::Colours::white.withAlpha (0.92f), 2.0f);
    if (usesChan[1] || usesChan[2])
    {
        g.setFont (uiFont (10.0f, true));
        auto lg = juce::Rectangle<float> (plot.getRight() - 180.0f, plot.getY() + 4.0f, 176.0f, 14.0f);
        g.setColour (juce::Colours::white.withAlpha (0.9f)); g.drawText ("STEREO", lg.removeFromLeft (60.0f), juce::Justification::centredRight);
        if (usesChan[1]) { g.setColour (juce::Colour (0xffffc857)); g.drawText ("MID", lg.removeFromLeft (52.0f), juce::Justification::centredRight); }
        if (usesChan[2]) { g.setColour (juce::Colour (0xffff6b9d)); g.drawText ("SIDE", lg.removeFromLeft (56.0f), juce::Justification::centredRight); }
    }
    // band nodes (with the dynamic range ghost and the live dynamic gain)
    for (int b = 0; b < kBands; ++b)
    {
        const int o = bandBase(b);
        if (eq->p (o + pOn) < 0.5f) continue;
        const auto c = proEqBandColours[b % 8];
        const auto pos = proEqNodePos (*eq, b);
        const float range = eq->p (o + pDynRange);
        if (std::abs (range) > 0.05f)
        {
            const float yR = proEqY (eq->p (o + pGain) + range), yD = proEqY (eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed));
            g.setColour (c.withAlpha (0.35f)); g.drawLine (pos.x, pos.y, pos.x, yR, 3.0f);
            g.setColour (c); g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ pos.x, yD }));
        }
        const float r = proEqSelected[b] ? 9.0f : 7.5f;
        g.setColour (col::bg.withAlpha (0.85f)); g.fillEllipse (juce::Rectangle<float> (r * 2 + 4, r * 2 + 4).withCentre (pos));
        g.setColour (listen == b + 1 ? juce::Colours::white : c); g.fillEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (pos));
        g.setColour (col::bg); g.setFont (uiFont (10.5f, true));
        g.drawText (juce::String (b + 1), juce::Rectangle<float> (r * 2, r * 2).withCentre (pos), juce::Justification::centred);
        const int target = eq->pi (targetParam(b));
        if (target != TargetAll)
        {   // v62: T / S badge, the ring lights up while the band is acting (transient weight or its inverse)
            const float tw = juce::jlimit (0.0f, 1.0f, eq->bandTransient[b].load (std::memory_order_relaxed));
            const float act = target == TargetTransient ? tw : 1.0f - tw;
            g.setColour (c.withAlpha (0.25f + 0.75f * act));
            g.drawEllipse (juce::Rectangle<float> (r * 2 + 10.0f, r * 2 + 10.0f).withCentre (pos), 1.0f + 2.0f * act);
            g.setColour (juce::Colour (0xffff6b9d)); g.setFont (uiFont (9.0f, true));
            g.drawText (target == TargetTransient ? "T" : "S", juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ pos.x + r + 6.0f, pos.y - r - 4.0f }), juce::Justification::centred);
        }
        if (b == proEqSel || b == proEqHover)
        {
            const juce::String label = juce::String (proEqTypeShort[juce::jlimit (0, 7, eq->pi (o + pType))]) + "  " + proEqHz (eq->p (o + pFreq)) + " Hz  "
                                     + juce::String (eq->p (o + pGain), 1) + " dB  Q " + juce::String (eq->p (o + pQ), 2) + "  " + proEqChanShort[juce::jlimit (0, 4, eq->pi (o + pChan))]
                                     + (eq->pi (targetParam(b)) == TargetTransient ? "  TRANS" : eq->pi (targetParam(b)) == TargetSustain ? "  SUST" : "");
            g.setFont (uiFont (10.5f, true));
            auto box = juce::Rectangle<float> (270.0f, 18.0f).withCentre ({ pos.x, pos.y - 22.0f });
            box = box.withX (juce::jlimit (plot.getX(), plot.getRight() - box.getWidth(), box.getX())).withY (std::max (plot.getY(), box.getY()));
            g.setColour (col::bg.withAlpha (0.88f)); g.fillRoundedRectangle (box, 4.0f);
            g.setColour (c); g.drawText (label, box, juce::Justification::centred);
        }
    }
    proEqListenRect = {};
    if (proEqSel >= 0 && eq->p (bandBase(proEqSel) + pOn) > 0.5f)
    {
        const auto pos = proEqNodePos (*eq, proEqSel);
        proEqListenRect = juce::Rectangle<float> (24, 22).withCentre ({pos.x, std::max(plot.getY()+12, pos.y-48)});
        g.setColour (col::bg); g.fillRoundedRectangle (proEqListenRect, 5);
        g.setColour (listen == proEqSel+1 ? juce::Colours::white : proEqBandColours[proEqSel%8]);
        auto h = proEqListenRect.reduced(5,4);
        juce::Path arc; arc.addCentredArc(h.getCentreX(), h.getCentreY(), h.getWidth()/2, h.getHeight()/2, 0, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
        g.strokePath(arc, juce::PathStrokeType(1.5f));
        g.fillRoundedRectangle(h.getX(), h.getCentreY(), 3, 6, 1);
        g.fillRoundedRectangle(h.getRight()-3, h.getCentreY(), 3, 6, 1);
    }
    if (proEqBoxSelecting)
    {
        auto box = juce::Rectangle<float>(proEqBoxStart, proEqBoxEnd);
        g.setColour(col::textDim.withAlpha(0.15f)); g.fillRect(box);
        g.setColour(col::textDim); g.drawRect(box, 1);
    }
    if (proEqCursorValid && proEqHover < 0 && !proEqBoxSelecting && proEqDrag < 0 && plot.contains(proEqCursor))
    {
        const int peak = proEqPeakAt(proEqCursor);
        const float hz = peak > 0 ? peak * (float)sr / (float)(4096) : proEqHzAt(proEqCursor.x);
        const int t = proEqSmartType(hz, proEqDbAt(proEqCursor.y));
        const float gain = (t == LowCut || t == HighCut) ? 0.f : proEqDbAt(proEqCursor.y);
        Coef st[8]; const int ns = design(t,hz,gain,1,sr,st);
        juce::Path ghost;
        for(int i=0;i<W;++i) { const float x=plot.getX()+i; const float y=juce::jlimit(plot.getY(),plot.getBottom(),proEqY((float)magDb(st,ns,proEqHzAt(x),sr))); if(i==0) ghost.startNewSubPath(x,y); else ghost.lineTo(x,y); }
        g.setColour(col::textDim.withAlpha(.55f)); g.strokePath(ghost,juce::PathStrokeType(1));
        g.drawText(juce::String(peak>0 ? "Grab " : proEqTypeShort[t])+" "+proEqHz(hz)+" Hz", plot.withHeight(16),juce::Justification::centred);
    }
}

bool ModuleEditorOverlay::proEqMouseDown (const juce::MouseEvent& e)
{
    using namespace sg::proeq;
    auto node = currentNode();
    if (node == nullptr) return false;
    auto settings = compressorGraphArea().reduced(18.0f,8.0f).removeFromTop(22.0f).removeFromRight(80.0f);
    auto ab = settings.translated(-76.0f,0).withWidth(76.0f);
    auto match = ab.translated(-82.0f,0).withWidth(82.0f);
    if(match.contains(e.position)) {
        auto* eq=dynamic_cast<sg::ProEQNode*>(node.get());
        if(!eq || !(eq->connectedIns.load(std::memory_order_relaxed)&2u)) return true;
        if (!proEqMatchCapture) {
            proEqMatchCapture=true; proEqMatchFrames=0; proEqMatchSequence=eq->pre.sequence();
            proEqMatchSource.fill(0); proEqMatchReference.fill(0); repaint(); return true;
        }
        proEqMatchCapture=false;
        if(proEqMatchFrames<8) { repaint(); return true; }
        const float sr=(float)proc.getSampleRate();
        std::array<float,12> freq{}, delta{}; float mean=0; int valid=0; std::array<bool,12> usable{};
        for(int j=0;j<12;++j) {
            freq[j]=80.f*std::pow(2.f,j*.65f);
            if(freq[j]>sr*.4f) continue;
            const double x=proEqMatchSource[j], y=proEqMatchReference[j];
            if(x<1e-5 || y<1e-5) continue;
            delta[j]=(float)std::clamp(10.*std::log10(y/x),-36.,36.); mean+=delta[j]; usable[j]=true; ++valid;
        }
        if(valid<4) return true;
        mean/=valid; proc.pushUndo("pro eq match");
        for(int j=0;j<12;++j) {
            if(!usable[j] || std::abs(delta[j]-mean)<.5f) continue;
            int slot=-1; for(int k=0;k<kBands;++k) if(node->p(bandBase(k)+pOn)<.5f){slot=k;break;}
            if(slot<0) break;
            const int o=bandBase(slot); proEqSetParam(o+pType,Bell); proEqSetParam(o+pFreq,freq[j]);
            proEqSetParam(o+pGain,std::clamp((delta[j]-mean)*.65f,-9.f,9.f)); proEqSetParam(o+pQ,1.8f);
            proEqSetParam(o+pChan,Stereo); proEqSetParam(o+pDynRange,0); proEqSetParam(targetParam(slot),TargetAll); proEqSetParam(o+pOn,1);
        }
        ++proc.patchVersion; repaint(); return true;
    }
    if(ab.contains(e.position)) {
        proc.pushUndo("pro eq A/B");
        const juce::ScopedLock lock(proc.patchLock);
        if(auto* eq=dynamic_cast<sg::ProEQNode*>(node.get())) {
            const int from=eq->comparisonActive, to=1-from;
            if(e.mods.isShiftDown()) { for(int i=0;i<kNumParams;++i) eq->comparison[to][i]=eq->p(i); eq->comparisonReady[to]=true; repaint(); return true; }
            for(int i=0;i<kNumParams;++i) eq->comparison[from][i]=eq->p(i);
            eq->comparisonReady[from]=true;
            if(!eq->comparisonReady[to]) { eq->comparison[to]=eq->comparison[from]; eq->comparisonReady[to]=true; }
            for(int i=0;i<kNumParams;++i) if(i!=pListen) eq->setParam(i,eq->comparison[to][i]);
            eq->comparisonActive=to;
            eq->setParam(pListen,0);
            ++proc.patchVersion;
        }
        repaint(); return true;
    }
    if(settings.contains(e.position)) { proEqSelected.fill(false); proEqSelect(proEqSel == -2 ? -1 : -2); return true; }
    if (proEqListenRect.contains(e.position) && proEqSel >= 0)
    { proEqListenHeld = true; proEqSetParam(pListen, (float)(proEqSel+1)); repaint(); return true; }
    const auto plot = proEqPlot();
    if (! plot.expanded (10.0f).contains (e.position)) return false;
    const int hit = proEqHit (e.position);
    if (e.mods.isPopupMenu())
    {
        if (hit < 0) return true;
        const int o = bandBase(hit);
        juce::PopupMenu m, types, chans;
        for (int t = 0; t < kNumTypes; ++t) types.addItem (100 + t, proEqTypeShort[t], true, node->pi (o + pType) == t);
        const char* chanNames[] = { "Stereo", "Mid", "Side", "Left", "Right" };
        for (int c = 0; c < 5; ++c) chans.addItem (200 + c, chanNames[c], true, node->pi (o + pChan) == c);
        m.addSectionHeader ("Band " + juce::String (hit + 1));
        m.addSubMenu ("Type", types);
        m.addSubMenu ("Channel", chans);
        juce::PopupMenu targets;
        const char* targetNames[] = { "All (normal EQ)", "Transients only (attacks)", "Sustain only (tails, steady tone)" };
        for (int t = 0; t < 3; ++t) targets.addItem (300 + t, targetNames[t], true, node->pi (targetParam(hit)) == t);
        m.addSubMenu ("Target", targets);
        m.addItem (3, node->pi (pListen) == hit + 1 ? "Stop listening" : "Listen (solo this band)");
        m.addItem (4, std::abs (node->p (o + pDynRange)) > 0.05f ? "Make static" : "Make dynamic (-6 dB above threshold)");
        m.addSeparator();
        m.addItem (1, "Remove band");
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [this, hit, o] (int r)
        {
            if (r == 0) return;
            proc.pushUndo ("pro eq band");
            auto n = currentNode();
            if (n == nullptr) return;
            if (r == 1) { proEqSetParam (o + pOn, 0.0f); if (n->pi (pListen) == hit + 1) proEqSetParam (pListen, 0.0f); proEqSelected[hit]=false; proEqSelect (-1); }
            else if (r == 3) proEqSetParam (pListen, n->pi (pListen) == hit + 1 ? 0.0f : (float) (hit + 1));
            else if (r == 4) proEqSetParam (o + pDynRange, std::abs (n->p (o + pDynRange)) > 0.05f ? 0.0f : -6.0f);
            else if (r >= 300) proEqSetParam (targetParam(hit), (float) (r - 300));
            else if (r >= 200) proEqSetParam (o + pChan, (float) (r - 200));
            else if (r >= 100) proEqSetParam (o + pType, (float) (r - 100));
            if (r != 1) proEqSelect(hit);
            ++proc.patchVersion;
            repaint();
        });
        return true;
    }
    if (hit >= 0)
    {
        if (e.mods.isCommandDown()) { proEqSelected[hit] = !proEqSelected[hit]; if (!proEqSelected[hit]) { int first=-1; for(int b=0;b<kBands;++b) if(proEqSelected[b]) {first=b;break;} proEqSelect(first); return true; } }
        else if (!proEqSelected[hit]) { proEqSelected.fill(false); proEqSelected[hit]=true; }
        proc.pushUndo ("pro eq drag");
        proEqDrag = hit;
        proEqSelect (hit);
        if (e.mods.isAltDown()) { proEqListenHeld = true; proEqSetParam (pListen, (float) (hit + 1)); }
    }
    else
    {
        const int peak = proEqPeakAt(e.position);
        proEqSelected.fill(false);
        if (peak > 0 && !e.mods.isShiftDown())
        {
            proc.pushUndo("pro eq spectrum grab");
            const float hz=peak*(float)proc.getSampleRate()/(float)(4096);
            const auto& spec=proEqSpecPost.empty() ? proEqSpecPre : proEqSpecPost;
            int lo=peak, hi=peak;
            while(lo>1 && spec[lo]>spec[peak]-3.f) --lo;
            while(hi+1<(int)spec.size() && spec[hi]>spec[peak]-3.f) ++hi;
            const float q=juce::jlimit(.3f, 20.f, (float)peak/std::max(1,hi-lo));
            proEqDrag=proEqCreate(hz,0,Bell,q);
        }
        else { proEqSelect(-1); proEqBoxSelecting=true; proEqBoxStart=proEqBoxEnd=e.position; }
    }
    for(int b=0;b<kBands;++b) { proEqStartFreq[b]=node->p(bandBase(b)+pFreq); proEqStartGain[b]=node->p(bandBase(b)+pGain); }
    return true;
}

bool ModuleEditorOverlay::proEqMouseDrag (const juce::MouseEvent& e)
{
    if (proEqBoxSelecting) { proEqBoxEnd=e.position; repaint(); return true; }
    if (proEqDrag < 0) return false;
    using namespace sg::proeq;
    auto node=currentNode(); if(!node) return true;
    const float fine=e.mods.isShiftDown()?.25f:1.f;
    float ratio=std::pow(proEqHzAt(e.position.x)/proEqHzAt(e.mouseDownPosition.x),fine);
    float delta=(proEqDbAt(e.position.y)-proEqDbAt(e.mouseDownPosition.y))*fine;
    for(int b=0;b<kBands;++b) if(proEqSelected[b]) { ratio=juce::jlimit(10.f/proEqStartFreq[b],22000.f/proEqStartFreq[b],ratio); delta=juce::jlimit(-30.f-proEqStartGain[b],30.f-proEqStartGain[b],delta); }
    for(int b=0;b<kBands;++b) if(proEqSelected[b]) { const int o=bandBase(b),t=node->pi(o+pType); proEqSetParam(o+pFreq,proEqStartFreq[b]*ratio); if(t!=LowCut && t!=HighCut && t!=Notch && t!=BandPass) proEqSetParam(o+pGain,proEqStartGain[b]+delta); }
    repaint (compressorGraphArea().getSmallestIntegerContainer());
    return true;
}

void ModuleEditorOverlay::proEqMouseUp()
{
    if(proEqBoxSelecting) { proEqBoxSelecting=false; auto n=currentNode(); int first=-1; if(n) for(int b=0;b<sg::proeq::kBands;++b) if(n->p(sg::proeq::bandBase(b)+sg::proeq::pOn)>.5f && juce::Rectangle<float>(proEqBoxStart,proEqBoxEnd).contains(proEqNodePos(*n,b))) { proEqSelected[b]=true; if(first<0) first=b; } proEqSelect(first); }
    if (proEqListenHeld) proEqSetParam (sg::proeq::pListen, 0.0f);
    if (proEqDrag >= 0) ++proc.patchVersion;
    proEqListenHeld = false;
    proEqDrag = -1;
}

bool ModuleEditorOverlay::proEqDoubleClick (const juce::MouseEvent& e)
{
    using namespace sg::proeq;
    if (! proEqPlot().contains (e.position)) return false;
    auto node = currentNode();
    if (node == nullptr) return true;
    const int hit = proEqHit (e.position);
    proc.pushUndo ("pro eq band");
    if (hit >= 0)
    {   // double-click a node: reset its gain
        proEqSetParam (bandBase(hit) + pGain, 0.0f);
    }
    else
    {
        const float hz=proEqHzAt(e.position.x), db=proEqDbAt(e.position.y);
        proEqCreate(hz,db,proEqSmartType(hz,db),1.f);
    }
    ++proc.patchVersion;
    repaint();
    return true;
}

int ModuleEditorOverlay::proEqSmartType(float hz,float db) const
{ using namespace sg::proeq; if(hz<40) return LowCut; if(hz>15000) return HighCut; if(hz<120) return LowShelf; if(hz>8000) return HighShelf; return db < -25 ? Notch : Bell; }
int ModuleEditorOverlay::proEqPeakAt(juce::Point<float> p) const
{
    const auto& s=proEqSpecPost.empty() ? proEqSpecPre : proEqSpecPost; if(s.size()<8) return -1;
    const float bin=(float)proc.getSampleRate()/(float)(s.size()*2); if(bin<=0) return -1;
    const auto plot=proEqPlot(); int best=-1; float distance=10;
    for(size_t k=2;k+2<s.size();++k) if(s[k]>-65 && s[k]>=s[k-1] && s[k]>s[k+1]) { float x=proEqX(k*bin); float y=juce::jlimit(plot.getY(),plot.getBottom(),plot.getY()+plot.getHeight()*(-s[k]-6)/84); float d=p.getDistanceFrom({x,y}); if(d<distance) {distance=d;best=(int)k;} } return best;
}
int ModuleEditorOverlay::proEqCreate(float hz,float db,int type,float q)
{
    using namespace sg::proeq; auto node=currentNode(); if(!node) return -1;
        int b = -1;
        for (int i = 0; i < kBands && b < 0; ++i) if (node->p (bandBase(i) + pOn) < 0.5f) b = i;
        if (b < 0) return -1;      // all 30 bands in use
        const int o = bandBase(b);

        proEqSetParam (o + pType, (float) type);
        proEqSetParam (o + pFreq, hz);
        proEqSetParam (o + pGain, (type == LowCut || type == HighCut) ? 0.f : db);
        proEqSetParam (o + pQ, q);
        proEqSetParam (o + pChan, 0.0f);
        proEqSetParam (o + pDynRange, 0.0f);
        proEqSetParam (o + pDynThr, -24.0f);
        proEqSetParam (detectorParam(b), 0.0f);
        proEqSetParam (ratioParam(b), 2.0f);
        proEqSetParam (slopeParam(b), 1.0f);
        proEqSetParam (targetParam(b), 0.0f);
        proEqSetParam (o + pOn, 1.0f);
        proEqSelected.fill(false); proEqSelected[b]=true; proEqSelect (b); return b;
}
bool ModuleEditorOverlay::proEqWheel (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    using namespace sg::proeq;
    if (! proEqPlot().contains (e.position)) return false;
    int b = proEqHit (e.position);
    if (b < 0) b = proEqSel;
    auto node = currentNode();
    if (b < 0 || node == nullptr || node->p (bandBase(b) + pOn) < 0.5f) return true;
    proc.pushUndo("pro eq Q");
    float factor=std::exp((w.deltaY+w.deltaX)*(e.mods.isShiftDown()?.3f:1.2f));
    for(int i=0;i<kBands;++i) if(i==b || (proEqSelected[b] && proEqSelected[i])) { const float q=std::max(.1f,node->p(bandBase(i)+pQ)); factor=juce::jlimit(.1f/q,30.f/q,factor); }
    for(int i=0;i<kBands;++i) if(i==b || (proEqSelected[b] && proEqSelected[i])) { const int o=bandBase(i); proEqSetParam(o+pQ,juce::jlimit(.1f,30.f,node->p(o+pQ)*factor)); }
    ++proc.patchVersion;
    repaint (compressorGraphArea().getSmallestIntegerContainer());
    return true;
}

void ModuleEditorOverlay::proEqMouseMove (const juce::MouseEvent& e)
{
    const int h = proEqHit (e.position);
    proEqCursor=e.position; proEqCursorValid=proEqPlot().contains(e.position); proEqHover=h; repaint(compressorGraphArea().getSmallestIntegerContainer());
}

//==============================================================================
// Limiter: input / output peak and gain reduction history, true-peak readout, ceiling line
void ModuleEditorOverlay::drawLimiter (juce::Graphics& g)
{
    const auto area = compressorGraphArea();
    g.setColour (col::panel); g.fillRoundedRectangle (area, 8.0f);
    auto node = currentNode();
    if (node == nullptr) return;
    const float ceiling = node->p (1);
    const bool tp = node->pi (4) == 1;
    const int os = node->pi (5);
    auto inner = area.reduced (18.0f, 10.0f);
    auto head = inner.removeFromTop (22.0f);
    const auto meter = compressorHistoryCount > 0
        ? compressorHistory[(compressorHistoryNext + compressorHistorySize - 1) % compressorHistorySize] : sg::Node::DynamicsMeter {};
    float maxGr = 0.0f;
    for (size_t i = 0; i < compressorHistoryCount; ++i) maxGr = std::min (maxGr, compressorHistory[i].gain);
    g.setFont (uiFont (12.0f, true));
    g.setColour (juce::Colour (0xffff6b6b));
    g.drawText ("GR " + juce::String (meter.gain, 1) + " dB  (max " + juce::String (maxGr, 1) + ")", head.removeFromLeft (220.0f), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawText (juce::String (tp ? "TRUE PEAK " : "SAMPLE PEAK ") + juce::String (tp ? (os == 0 ? "1x" : os == 1 ? "2x" : "4x") : "") + "  |  ceiling "
                + juce::String (ceiling, 1) + (tp ? " dBTP" : " dBFS") + "  |  latency " + juce::String ((int) node->latencySamples()) + " smp",
                head, juce::Justification::centredRight);
    // right: big output meter with the ceiling
    auto meters = inner.removeFromRight (86.0f).reduced (6.0f, 4.0f);
    inner.removeFromRight (10.0f);
    auto dbY = [] (juce::Rectangle<float> r, float db) { return r.getBottom() - r.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 51.0f); };
    auto bar = [&] (juce::Rectangle<float> r, float lin, juce::Colour c, const juce::String& label)
    {
        g.setColour (col::bg.darker (0.3f)); g.fillRoundedRectangle (r, 3.0f);
        const float db = sg::gainToDb (std::max (1.0e-6f, lin));
        const float y = dbY (r, db);
        g.setGradientFill (juce::ColourGradient (c, 0, r.getBottom(), db > ceiling - 0.05f ? juce::Colour (0xffff6b6b) : c.brighter (0.4f), 0, r.getY(), false));
        g.fillRoundedRectangle (r.withTop (y), 3.0f);
        g.setColour (col::textDim); g.setFont (uiFont (9.5f, true));
        g.drawText (label, r.withY (r.getBottom() + 1.0f).withHeight (12.0f), juce::Justification::centred);
    };
    auto mInner = meters.withTrimmedBottom (14.0f);
    auto mIn = mInner.removeFromLeft (mInner.getWidth() * 0.5f).reduced (4.0f, 0.0f);
    auto mOut = mInner.reduced (4.0f, 0.0f);
    bar (mIn, meter.input, juce::Colour (0xff74a8ce), "IN");
    bar (mOut, meter.output, juce::Colour (0xff69e2cf), "OUT");
    g.setColour (juce::Colour (0xffff6b6b)); g.drawLine (meters.getX(), dbY (mOut, ceiling), meters.getRight(), dbY (mOut, ceiling), 1.4f);
    // history: input level, output level, gain reduction from the top
    auto plot = inner.withTrimmedTop (6.0f).withTrimmedBottom (16.0f).withTrimmedLeft (26.0f);
    g.setFont (uiFont (9.5f));
    for (float db : { -42.0f, -30.0f, -18.0f, -12.0f, -6.0f, 0.0f })
    {
        const float y = dbY (plot, db);
        g.setColour (col::grid); g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
        g.setColour (col::textDim); g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 26.0f, y - 6.0f, 22.0f, 12.0f), juce::Justification::centredRight);
    }
    if (compressorHistoryCount < 2) return;
    juce::Path pin, pout, gr, grFill;
    const size_t n = compressorHistoryCount;
    const float grScale = plot.getHeight() / 24.0f;     // 24 dB of gain reduction = the full height
    for (size_t i = 0; i < n; ++i)
    {
        const auto& m = compressorHistory[(compressorHistoryNext + compressorHistorySize - n + i) % compressorHistorySize];
        const float x = plot.getX() + plot.getWidth() * (float) (i + compressorHistorySize - n) / (float) (compressorHistorySize - 1);
        const float yi = dbY (plot, sg::gainToDb (std::max (1.0e-6f, m.input)));
        const float yo = dbY (plot, sg::gainToDb (std::max (1.0e-6f, m.output)));
        const float yg = plot.getY() + std::min (plot.getHeight(), -m.gain * grScale);
        if (i == 0) { pin.startNewSubPath (x, yi); pout.startNewSubPath (x, yo); gr.startNewSubPath (x, yg); grFill.startNewSubPath (x, plot.getY()); grFill.lineTo (x, yg); }
        else { pin.lineTo (x, yi); pout.lineTo (x, yo); gr.lineTo (x, yg); grFill.lineTo (x, yg); }
        if (i + 1 == n) { grFill.lineTo (x, plot.getY()); grFill.closeSubPath(); }
    }
    g.setColour (juce::Colour (0xff74a8ce).withAlpha (0.45f)); g.strokePath (pin, juce::PathStrokeType (1.0f));
    g.setColour (juce::Colour (0xff69e2cf)); g.strokePath (pout, juce::PathStrokeType (1.6f));
    g.setColour (juce::Colour (0xffff6b6b).withAlpha (0.18f)); g.fillPath (grFill);
    g.setColour (juce::Colour (0xffff6b6b)); g.strokePath (gr, juce::PathStrokeType (1.6f));
    const float yc = dbY (plot, ceiling);
    const float dashes[] { 5.0f, 4.0f };
    g.setColour (juce::Colour (0xffff6b6b).withAlpha (0.7f)); g.drawDashedLine ({ plot.getX(), yc, plot.getRight(), yc }, dashes, 2, 1.0f);
    g.setFont (uiFont (10.0f, true)); g.drawText ("ceiling", juce::Rectangle<float> (plot.getRight() - 60.0f, yc - 14.0f, 58.0f, 12.0f), juce::Justification::centredRight);
}

#endif // SG_MODULE_EDITORS_IMPL
