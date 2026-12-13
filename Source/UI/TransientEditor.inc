// Compiled only as part of ModuleEditors.cpp (it defines SG_MODULE_EDITORS_IMPL); if the IDE builds this file on its own
// it compiles to nothing.
#ifdef SG_MODULE_EDITORS_IMPL
// =============================================================================
//  v62 Transient Shaper full-screen editor: an interactive Attack / Body / Sustain shape (drag the three gain handles up
//  and down, drag the two segment borders sideways = Attack Time / Body Time) and a live history that colours every hit
//  by the segment being shaped.  Included by ModuleEditors.cpp (members of ModuleEditorOverlay).
// =============================================================================

namespace
{
    const juce::Colour tsAttackColour { 0xffff6b6b }, tsBodyColour { 0xfffeca57 }, tsSustainColour { 0xff5ee8d2 };
    enum { tsAttackGain, tsBodyGain, tsSustainGain, tsAttackEdge, tsBodyEdge };
}

juce::Rectangle<float> ModuleEditorOverlay::transientShapeArea() const
{
    auto a = compressorGraphArea().reduced (14.0f, 10.0f).withTrimmedTop (26.0f);
    return a.withWidth (a.getWidth() * 0.42f);
}
juce::Rectangle<float> ModuleEditorOverlay::transientHistoryArea() const
{
    auto a = compressorGraphArea().reduced (14.0f, 10.0f).withTrimmedTop (26.0f);
    return a.withTrimmedLeft (a.getWidth() * 0.42f + 16.0f);
}
// shape plot: time 0..700 ms on a square-root axis (the attack gets room), gain -24..+24 dB
float ModuleEditorOverlay::tsX (float ms) const
{
    const auto p = transientShapeArea().reduced (28.0f, 16.0f);
    return p.getX() + p.getWidth() * std::sqrt (juce::jlimit (0.0f, 700.0f, ms) / 700.0f);
}
float ModuleEditorOverlay::tsMsAt (float x) const
{
    const auto p = transientShapeArea().reduced (28.0f, 16.0f);
    const float u = juce::jlimit (0.0f, 1.0f, (x - p.getX()) / std::max (1.0f, p.getWidth()));
    return 700.0f * u * u;
}
float ModuleEditorOverlay::tsY (float db) const
{
    const auto p = transientShapeArea().reduced (28.0f, 16.0f);
    return p.getCentreY() - juce::jlimit (-24.0f, 24.0f, db) / 24.0f * p.getHeight() * 0.5f;
}

juce::Point<float> ModuleEditorOverlay::tsHandle (const sg::Node& n, int which) const
{
    using T = sg::TransientShaperNode;
    const float ta = n.p (T::pAttackTime), tb = n.p (T::pBodyTime);
    switch (which)
    {
        case tsAttackGain:  return { tsX (ta * 0.5f), tsY (n.p (T::pAttack)) };
        case tsBodyGain:    return { tsX (ta + tb * 0.5f), tsY (n.p (T::pBody)) };
        case tsSustainGain: return { tsX (std::min (650.0f, ta + tb + 0.5f * (700.0f - ta - tb))), tsY (n.p (T::pSustain)) };
        case tsAttackEdge:  return { tsX (ta), transientShapeArea().reduced (28.0f, 16.0f).getBottom() - 8.0f };
        default:            return { tsX (ta + tb), transientShapeArea().reduced (28.0f, 16.0f).getBottom() - 8.0f };
    }
}

int ModuleEditorOverlay::tsHit (juce::Point<float> pos) const
{
    auto node = currentNode();
    if (node == nullptr || ! transientShapeArea().contains (pos)) return -1;
    int best = -1; float bestD = 16.0f;
    for (int h = 0; h < 5; ++h)
    {
        const auto hp = tsHandle (*node, h);
        const float d = h >= tsAttackEdge ? std::abs (hp.x - pos.x) * 1.4f : hp.getDistanceFrom (pos);
        if (d < bestD) { bestD = d; best = h; }
    }
    return best;
}

void ModuleEditorOverlay::drawTransient (juce::Graphics& g)
{
    using T = sg::TransientShaperNode;
    const auto area = compressorGraphArea();
    g.setColour (col::panel); g.fillRoundedRectangle (area, 8.0f);
    auto node = currentNode();
    auto* ts = dynamic_cast<T*> (node.get());
    if (ts == nullptr) return;
    const float attDb = ts->p (T::pAttack), bodyDb = ts->p (T::pBody), susDb = ts->p (T::pSustain);
    const float ta = ts->p (T::pAttackTime), tb = ts->p (T::pBodyTime);
    // header readouts
    auto head = area.reduced (18.0f, 8.0f).removeFromTop (22.0f);
    g.setFont (uiFont (12.0f, true));
    auto chip = [&] (const juce::String& txt, juce::Colour c, float w)
    {
        auto r = head.removeFromLeft (w).reduced (2.0f, 1.0f);
        g.setColour (c.withAlpha (0.16f)); g.fillRoundedRectangle (r, 4.0f);
        g.setColour (c); g.drawText (txt, r, juce::Justification::centred);
    };
    auto sgn = [] (float v) { return (v > 0.0f ? "+" : "") + juce::String (v, 1); };
    chip ("ATTACK " + sgn (attDb) + " dB", tsAttackColour, 130.0f);
    chip ("BODY " + sgn (bodyDb) + " dB", tsBodyColour, 116.0f);
    chip ("SUSTAIN " + sgn (susDb) + " dB", tsSustainColour, 136.0f);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f));
    g.drawText ("now " + sgn (ts->displayValue.load (std::memory_order_relaxed)) + " dB   |   drag the dots = gain, the borders = time   |   double-click a dot = 0 dB",
                head, juce::Justification::centredRight);

    // ---- shape panel
    const auto shape = transientShapeArea();
    g.setColour (col::bg.darker (0.25f)); g.fillRoundedRectangle (shape, 6.0f);
    const auto p = shape.reduced (28.0f, 16.0f);
    auto zone = [&] (float ms0, float ms1, juce::Colour c, const juce::String& label)
    {
        const auto r = juce::Rectangle<float>::leftTopRightBottom (tsX (ms0), p.getY(), tsX (ms1), p.getBottom());
        g.setGradientFill (juce::ColourGradient (c.withAlpha (0.20f), 0, r.getY(), c.withAlpha (0.04f), 0, r.getBottom(), false));
        g.fillRect (r);
        g.setColour (c); g.setFont (uiFont (10.0f, true));
        g.drawText (label, r.withHeight (14.0f).translated (0.0f, 2.0f), juce::Justification::centred);
    };
    zone (0.0f, ta, tsAttackColour, "ATTACK");
    zone (ta, ta + tb, tsBodyColour, "BODY");
    zone (ta + tb, 700.0f, tsSustainColour, "SUSTAIN");
    g.setFont (uiFont (9.0f));
    for (float db : { -18.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f, 18.0f })
    {
        g.setColour (db == 0.0f ? col::outline : col::grid); g.drawHorizontalLine ((int) tsY (db), p.getX(), p.getRight());
        g.setColour (col::textDim); g.drawText ((db > 0 ? "+" : "") + juce::String ((int) db), juce::Rectangle<float> (shape.getX() + 2.0f, tsY (db) - 6.0f, 24.0f, 12.0f), juce::Justification::centredRight);
    }
    for (float ms : { 5.0f, 25.0f, 100.0f, 250.0f, 500.0f })
    {
        g.setColour (col::textDim);
        g.drawText (juce::String ((int) ms) + " ms", juce::Rectangle<float> (tsX (ms) - 22.0f, p.getBottom() + 2.0f, 44.0f, 12.0f), juce::Justification::centred);
    }
    // an idealised hit (fast rise, two-stage decay) and the same hit after shaping, both on a level scale under the gain grid
    juce::Path dry, wet;
    const double Ta = std::max (1.0f, ta), Tb = std::max (1.0f, tb);
    for (int i = 0; i <= 160; ++i)
    {
        const float ms = 700.0f * (float) (i * i) / (160.0f * 160.0f);
        const double env = (1.0 - std::exp (-ms / 0.6)) * (0.55 * std::exp (-ms / 18.0) + 0.45 * std::exp (-ms / 260.0));
        const double a = std::exp (-ms / Ta), b = (1.0 - a) * std::exp (-ms / (Ta + Tb));
        const double gdb = a * attDb + b * bodyDb + (1.0 - a - b) * susDb;
        const float yD = p.getBottom() - p.getHeight() * 0.92f * (float) env / 1.6f;
        const float yW = p.getBottom() - p.getHeight() * 0.92f * (float) juce::jlimit (0.0, 1.6, env * std::pow (10.0, gdb / 20.0)) / 1.6f;
        const float x = tsX (ms);
        if (i == 0) { dry.startNewSubPath (x, yD); wet.startNewSubPath (x, std::max (p.getY(), yW)); }
        else { dry.lineTo (x, yD); wet.lineTo (x, std::max (p.getY(), yW)); }
    }
    g.setColour (juce::Colours::white.withAlpha (0.25f)); g.strokePath (dry, juce::PathStrokeType (1.2f));
    g.setColour (juce::Colours::white.withAlpha (0.9f)); g.strokePath (wet, juce::PathStrokeType (2.0f));
    // gain curve over time and the handles
    juce::Path gc;
    for (int i = 0; i <= 120; ++i)
    {
        const float ms = 700.0f * (float) (i * i) / (120.0f * 120.0f);
        const double a = std::exp (-ms / Ta), b = (1.0 - a) * std::exp (-ms / (Ta + Tb));
        const float y = tsY ((float) (a * attDb + b * bodyDb + (1.0 - a - b) * susDb));
        if (i == 0) gc.startNewSubPath (tsX (ms), y); else gc.lineTo (tsX (ms), y);
    }
    const float dashes[] { 4.0f, 3.0f };
    juce::Path dashed; juce::PathStrokeType (1.4f).createDashedStroke (dashed, gc, dashes, 2);
    g.setColour (juce::Colour (0xffa29bfe)); g.fillPath (dashed);
    const juce::Colour hc[5] = { tsAttackColour, tsBodyColour, tsSustainColour, tsAttackColour, tsBodyColour };
    for (int h = 0; h < 5; ++h)
    {
        const auto hp = tsHandle (*ts, h);
        const bool hot = h == transientDrag || h == transientHover;
        if (h >= tsAttackEdge)
        {
            g.setColour (hc[h].withAlpha (hot ? 0.9f : 0.5f)); g.drawLine (hp.x, p.getY(), hp.x, p.getBottom(), hot ? 2.0f : 1.0f);
            g.fillRoundedRectangle (juce::Rectangle<float> (10.0f, 18.0f).withCentre (hp), 3.0f);
            g.setColour (col::bg); g.drawLine (hp.x - 2.0f, hp.y - 4.0f, hp.x - 2.0f, hp.y + 4.0f); g.drawLine (hp.x + 2.0f, hp.y - 4.0f, hp.x + 2.0f, hp.y + 4.0f);
            if (hot)
            {
                g.setColour (hc[h]); g.setFont (uiFont (10.0f, true));
                g.drawText (juce::String (h == tsAttackEdge ? ta : tb, 0) + " ms", juce::Rectangle<float> (60.0f, 14.0f).withCentre ({ hp.x, p.getY() + 24.0f }), juce::Justification::centred);
            }
        }
        else
        {
            const float r = hot ? 9.0f : 7.5f;
            g.setColour (col::bg); g.fillEllipse (juce::Rectangle<float> (r * 2 + 4, r * 2 + 4).withCentre (hp));
            g.setColour (hc[h]); g.fillEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (hp));
            g.setColour (col::bg); g.setFont (uiFont (10.0f, true));
            g.drawText (h == tsAttackGain ? "A" : h == tsBodyGain ? "B" : "S", juce::Rectangle<float> (r * 2, r * 2).withCentre (hp), juce::Justification::centred);
        }
    }

    // ---- live history (one point = 32 samples): level, gain, segment colouring
    const auto hist = transientHistoryArea();
    g.setColour (col::bg.darker (0.25f)); g.fillRoundedRectangle (hist, 6.0f);
    const auto hp = hist.reduced (10.0f, 12.0f);
    const int Np = juce::jlimit (16, 4096, (int) hp.getWidth());
    std::vector<float> lv ((size_t) Np), gn ((size_t) Np), wa ((size_t) Np), wb ((size_t) Np);
    const auto* r0 = ts->displayRingN (0); const auto* r1 = ts->displayRingN (1);
    const auto* r2 = ts->displayRingN (2); const auto* r3 = ts->displayRingN (3);
    if (r0 == nullptr || r1 == nullptr || r2 == nullptr || r3 == nullptr) return;
    r0->readLatest (lv.data(), Np); r1->readLatest (gn.data(), Np); r2->readLatest (wa.data(), Np); r3->readLatest (wb.data(), Np);
    const float dx = hp.getWidth() / (float) (Np - 1);
    for (int i = 0; i < Np; ++i)
    {
        const float x = hp.getX() + dx * (float) i;
        const float a = juce::jlimit (0.0f, 1.0f, wa[(size_t) i]), b = juce::jlimit (0.0f, 1.0f, wb[(size_t) i]);
        const juce::Colour c = a >= b ? tsAttackColour.withAlpha (0.55f * a) : tsBodyColour.withAlpha (0.45f * b);
        if (std::max (a, b) > 0.03f) { g.setColour (c); g.fillRect (x, hp.getY(), dx + 0.6f, hp.getHeight()); }
    }
    auto yLv = [&hp] (float db) { return hp.getBottom() - hp.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
    auto yGn = [&hp] (float db) { return hp.getCentreY() - hp.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, db / 24.0f); };
    juce::Path pl, pg;
    for (int i = 0; i < Np; ++i)
    {
        const float x = hp.getX() + dx * (float) i;
        if (i == 0) { pl.startNewSubPath (x, yLv (lv[0])); pg.startNewSubPath (x, yGn (gn[0])); }
        else { pl.lineTo (x, yLv (lv[(size_t) i])); pg.lineTo (x, yGn (gn[(size_t) i])); }
    }
    g.setColour (col::outline); g.drawHorizontalLine ((int) hp.getCentreY(), hp.getX(), hp.getRight());
    g.setColour (juce::Colour (0xff74a8ce).withAlpha (0.7f)); g.strokePath (pl, juce::PathStrokeType (1.0f));
    g.setColour (tsSustainColour); g.strokePath (pg, juce::PathStrokeType (1.8f));
    g.setFont (uiFont (10.0f, true));
    auto lg = hist.reduced (10.0f, 2.0f).removeFromTop (12.0f);
    g.setColour (juce::Colour (0xff74a8ce)); g.drawText ("LEVEL", lg.removeFromLeft (50.0f), juce::Justification::centredLeft);
    g.setColour (tsSustainColour); g.drawText ("GAIN", lg.removeFromLeft (44.0f), juce::Justification::centredLeft);
    g.setColour (tsAttackColour); g.drawText ("ATTACK", lg.removeFromLeft (56.0f), juce::Justification::centredLeft);
    g.setColour (tsBodyColour); g.drawText ("BODY", lg.removeFromLeft (44.0f), juce::Justification::centredLeft);
}

bool ModuleEditorOverlay::transientMouseDown (const juce::MouseEvent& e)
{
    const int h = tsHit (e.position);
    if (h < 0) return false;
    proc.pushUndo ("transient shape");
    transientDrag = h;
    return true;
}

bool ModuleEditorOverlay::transientMouseDrag (const juce::MouseEvent& e)
{
    if (transientDrag < 0) return false;
    using T = sg::TransientShaperNode;
    auto node = currentNode();
    if (node == nullptr) return true;
    const auto p = transientShapeArea().reduced (28.0f, 16.0f);
    const float db = juce::jlimit (-24.0f, 24.0f, (p.getCentreY() - e.position.y) / std::max (1.0f, p.getHeight() * 0.5f) * 24.0f);
    const float snapped = e.mods.isShiftDown() ? db : std::round (db * 2.0f) / 2.0f;
    const float ms = tsMsAt (e.position.x);
    switch (transientDrag)
    {
        case tsAttackGain:  proEqSetParam (T::pAttack, snapped); break;
        case tsBodyGain:    proEqSetParam (T::pBody, snapped); break;
        case tsSustainGain: proEqSetParam (T::pSustain, snapped); break;
        case tsAttackEdge:  proEqSetParam (T::pAttackTime, juce::jlimit (1.0f, 60.0f, ms)); break;
        default:            proEqSetParam (T::pBodyTime, juce::jlimit (10.0f, 500.0f, ms - node->p (T::pAttackTime))); break;
    }
    repaint (compressorGraphArea().getSmallestIntegerContainer());
    return true;
}

void ModuleEditorOverlay::transientMouseMove (const juce::MouseEvent& e)
{
    const int h = tsHit (e.position);
    if (h != transientHover)
    {
        transientHover = h;
        setMouseCursor (h >= tsAttackEdge ? juce::MouseCursor::LeftRightResizeCursor : h >= 0 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
        repaint (compressorGraphArea().getSmallestIntegerContainer());
    }
}

bool ModuleEditorOverlay::transientDoubleClick (const juce::MouseEvent& e)
{
    using T = sg::TransientShaperNode;
    const int h = tsHit (e.position);
    if (h < 0) return false;
    proc.pushUndo ("transient shape");
    if (h == tsAttackGain) proEqSetParam (T::pAttack, 0.0f);
    else if (h == tsBodyGain) proEqSetParam (T::pBody, 0.0f);
    else if (h == tsSustainGain) proEqSetParam (T::pSustain, 0.0f);
    else if (h == tsAttackEdge) proEqSetParam (T::pAttackTime, 12.0f);
    else proEqSetParam (T::pBodyTime, 90.0f);
    ++proc.patchVersion;
    repaint();
    return true;
}

#endif // SG_MODULE_EDITORS_IMPL
