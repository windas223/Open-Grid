// =============================================================================
//  Spectra Grid - keybed side strip: pitch bend, mod wheel, voices (see KeybedSide.h)
// =============================================================================
#include "KeybedSide.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
KeybedSide::KeybedSide (SpectraGridProcessor& p) : proc (p)
{
    setTooltip ("PB: pitch bend (springs back, right-click = range)   MOD: mod wheel (right-click = vibrato / assign)   "
                "MONO: mono on/off (right-click = Poly / Mono / Legato)   GLIDE: portamento (right-click: Always / Legato, time / rate)   VOICES: click to set the polyphony");
    startTimerHz (30);
}
KeybedSide::~KeybedSide() = default;

juce::Rectangle<float> KeybedSide::bendArea() const { auto r = getLocalBounds().toFloat().reduced (4.0f, 4.0f); return r.removeFromLeft (30.0f).withTrimmedBottom (14.0f); }
juce::Rectangle<float> KeybedSide::modArea() const  { auto r = getLocalBounds().toFloat().reduced (4.0f, 4.0f); r.removeFromLeft (38.0f); return r.removeFromLeft (30.0f).withTrimmedBottom (14.0f); }
static juce::Rectangle<float> rightColumn (juce::Rectangle<float> b) { auto r = b.reduced (4.0f, 4.0f); r.removeFromLeft (78.0f); return r; }
juce::Rectangle<float> KeybedSide::voiceArea() const { auto r = rightColumn (getLocalBounds().toFloat()); return r.removeFromTop (r.getHeight() * 0.5f - 2.0f); }
juce::Rectangle<float> KeybedSide::monoArea() const  { auto r = rightColumn (getLocalBounds().toFloat()); r.removeFromTop (r.getHeight() * 0.5f + 2.0f); return r.removeFromLeft (r.getWidth() * 0.44f); }
juce::Rectangle<float> KeybedSide::glideArea() const { auto r = rightColumn (getLocalBounds().toFloat()); r.removeFromTop (r.getHeight() * 0.5f + 2.0f); r.removeFromLeft (r.getWidth() * 0.44f + 4.0f); return r; }

// v29.24: global glide range 0 .. 35 ms
static float glideToNorm (float ms) { return std::sqrt (juce::jlimit (0.0f, 35.0f, ms) / 35.0f); }
static float normToGlide (float x)  { x = juce::jlimit (0.0f, 1.0f, x); const float ms = 35.0f * x * x; return ms < 0.1f ? 0.0f : ms; }
static juce::String glideText (float ms) { return ms <= 0.0f ? juce::String ("OFF") : juce::String (ms, ms < 10.0f ? 1 : 0) + " ms"; }

void KeybedSide::sendBend (float b)
{
    bend = juce::jlimit (-1.0f, 1.0f, b);
    proc.uiBendOut.store (juce::jlimit (0, 16383, (int) std::lround (8192.0f + bend * 8191.0f)));
    proc.shownBend.store (bend);
    repaint();
}
void KeybedSide::sendMod (float m)
{
    mod = juce::jlimit (0.0f, 1.0f, m);
    proc.uiModOut.store (juce::jlimit (0, 127, (int) std::lround (mod * 127.0f)));
    proc.shownMod.store (mod);
    repaint();
}

void KeybedSide::timerCallback()
{
    if (! isShowing()) return;
    bool dirty = false;
    // pitch bend springs back to the centre (fast ease-out, ~120 ms)
    if (springT0 >= 0.0)
    {
        const double t = (juce::Time::getMillisecondCounterHiRes() - springT0) / 120.0;
        if (t >= 1.0) { springT0 = -1.0; sendBend (0.0f); }
        else { const float e = (float) ((1.0 - t) * (1.0 - t)); sendBend (springFrom * e); }
        dirty = true;
    }
    else if (drag == Drag::None)
    {
        // follow a hardware controller
        const float hb = proc.shownBend.load(), hm = proc.shownMod.load();
        if (std::abs (hb - bend) > 1.0e-4f) { bend = hb; dirty = true; }
        if (drag != Drag::Mod && std::abs (hm - mod) > 1.0e-4f) { mod = hm; dirty = true; }
    }
    // The keybed meter represents keys currently held. Release tails still consume
    // DSP voices and remain visible in CPU/debug statistics, but should not make
    // a quick one-finger slide look like several simultaneous notes.
    const int a = proc.engine.stats.heldVoices.load (std::memory_order_relaxed), l = juce::jmax (1, proc.patch.settings.voices);
    if (a != shownActive || l != shownLimit) { shownActive = a; shownLimit = l; dirty = true; }
    const int md = (int) proc.patch.settings.mode; const float gl = proc.patch.settings.glideMs;
    if (md != shownMode || std::abs (gl - shownGlide) > 0.01f) { shownMode = md; shownGlide = gl; dirty = true; }
    if (dirty) repaint();
}

static void drawWheel (juce::Graphics& g, juce::Rectangle<float> r, float v01, bool centred, juce::Colour acc, const juce::String& name)
{
    // slot
    g.setColour (juce::Colour (0xff07080a)); g.fillRoundedRectangle (r.expanded (2.0f), 6.0f);
    g.setColour (juce::Colour (0xff2a2f37)); g.drawRoundedRectangle (r.expanded (2.0f), 6.0f, 1.0f);
    // the wheel: a shaded cylinder whose ridges scroll with the value
    auto w = r.reduced (3.0f, 2.0f);
    juce::ColourGradient cyl (juce::Colour (0xff15181d), w.getX(), w.getY(), juce::Colour (0xff15181d), w.getX(), w.getBottom(), false);
    cyl.addColour (0.5, juce::Colour (0xff3b414b));
    g.setGradientFill (cyl); g.fillRoundedRectangle (w, 4.0f);
    const float travel = w.getHeight();
    const float off = std::fmod ((1.0f - v01) * travel * 1.7f, 7.0f);
    for (float y = w.getY() - 7.0f + off; y < w.getBottom(); y += 7.0f)
    {
        if (y < w.getY() + 1.0f) continue;
        const float rel = (y - w.getCentreY()) / (w.getHeight() * 0.5f);           // -1..1 across the cylinder
        g.setColour (juce::Colours::black.withAlpha (0.45f * (1.0f - std::abs (rel) * 0.7f)));
        g.drawHorizontalLine ((int) y, w.getX() + 2.0f, w.getRight() - 2.0f);
    }
    // value marker
    const float y = w.getBottom() - v01 * w.getHeight();
    g.setColour (acc.withAlpha (0.25f)); g.fillRect (juce::Rectangle<float> (w.getX(), y - 4.0f, w.getWidth(), 8.0f));
    g.setColour (acc); g.fillRect (juce::Rectangle<float> (w.getX() + 1.0f, y - 1.5f, w.getWidth() - 2.0f, 3.0f));
    if (centred) { g.setColour (juce::Colours::white.withAlpha (0.35f)); g.drawHorizontalLine ((int) w.getCentreY(), r.getX() - 2.0f, r.getX() + 2.0f); g.drawHorizontalLine ((int) w.getCentreY(), r.getRight() - 2.0f, r.getRight() + 2.0f); }
    g.setColour (col::textDim); g.setFont (uiFont (9.5f, true));
    g.drawText (name, juce::Rectangle<float> (r.getX() - 4.0f, r.getBottom() + 3.0f, r.getWidth() + 8.0f, 11.0f), juce::Justification::centred);
}

void KeybedSide::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff0e1014)); g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
    drawWheel (g, bendArea(), (bend + 1.0f) * 0.5f, true, juce::Colour (0xff5ee8d2), "PB");
    drawWheel (g, modArea(), mod, false, juce::Colour (0xfffeca57), "MOD");
    // voices
    auto v = voiceArea();
    g.setColour (juce::Colour (0xff07080a)); g.fillRoundedRectangle (v, 5.0f);
    g.setColour (juce::Colour (0xff2a2f37)); g.drawRoundedRectangle (v, 5.0f, 1.0f);
    auto t = v.reduced (6.0f, 3.0f);
    auto head = t.removeFromTop (12.0f);
    g.setColour (col::textDim); g.setFont (uiFont (9.5f, true));
    g.drawText ("HELD", head, juce::Justification::centredLeft);
    const int a = juce::jmax (0, shownActive), l = juce::jmax (1, shownLimit);
    auto meter = t.removeFromBottom (juce::jmin (6.0f, t.getHeight())).reduced (0.0f, 0.5f);
    g.setColour (a > 0 ? juce::Colours::white : col::textDim); g.setFont (uiFont (16.0f, true));
    const juce::String num (a);
    const float nw = juce::GlyphArrangement::getStringWidth (uiFont (16.0f, true), num);
    g.drawText (num, t.withWidth (nw + 2.0f), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText (" of " + juce::String (l), t.withTrimmedLeft (nw + 2.0f), juce::Justification::centredLeft);
    // activity: one segment per voice (grouped when there are many)
    const int segs = juce::jmin (l, 16);
    const float sw = meter.getWidth() / (float) segs;
    const int lit = (int) std::ceil ((double) a * segs / l);
    for (int i = 0; i < segs; ++i)
    {
        g.setColour (i < lit ? (a >= l ? juce::Colour (0xffff7b72) : juce::Colour (0xff5ee8d2)) : juce::Colour (0xff20242b));
        g.fillRect (juce::Rectangle<float> (meter.getX() + sw * (float) i + 0.5f, meter.getY(), juce::jmax (1.0f, sw - 1.0f), meter.getHeight()));
    }

    // MONO button (lit when the patch is Mono or Legato)
    {
        const auto r = monoArea();
        const int md = juce::jmax (0, shownMode);
        const bool on = md != 0;
        const auto acc = juce::Colour (0xfffeca57);
        g.setColour (on ? acc.withAlpha (0.18f) : juce::Colour (0xff07080a)); g.fillRoundedRectangle (r, 5.0f);
        g.setColour (on ? acc : juce::Colour (0xff2a2f37)); g.drawRoundedRectangle (r, 5.0f, 1.0f);
        auto rr = r.reduced (3.0f);
        auto led = rr.removeFromTop (8.0f).withSizeKeepingCentre (14.0f, 4.0f);
        g.setColour (on ? acc : juce::Colour (0xff2a2f37)); g.fillRoundedRectangle (led, 2.0f);
        g.setColour (on ? juce::Colours::white : col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText ("MONO", rr.removeFromTop (rr.getHeight() * 0.55f), juce::Justification::centred);
        g.setColour (on ? acc : col::textDim.withAlpha (0.7f)); g.setFont (uiFont (8.5f));
        g.drawText (md == 2 ? "LEGATO" : md == 1 ? "RETRIG" : "POLY", rr, juce::Justification::centredTop);
    }
    // GLIDE knob
    {
        const auto r = glideArea();
        const float gl = juce::jmax (0.0f, shownGlide);
        auto k = r.withTrimmedBottom (11.0f);
        const float d = juce::jmin (k.getWidth(), k.getHeight());
        auto c = k.withSizeKeepingCentre (d, d).reduced (2.0f);
        const float a0 = juce::MathConstants<float>::pi * 1.25f, a1 = juce::MathConstants<float>::pi * 2.75f;
        drawRotaryControl (g, c, glideToNorm (gl), 0.0f, a0, a1, col::accent, false);
        g.setColour (gl > 0.0f ? juce::Colours::white.withAlpha (0.85f) : col::textDim); g.setFont (uiFont (8.5f, true));
        g.drawText ((proc.patch.settings.glideMode == 1 ? "LEG " : "GLIDE ") + glideText (gl) + (proc.patch.settings.glideType == 1 && gl > 0.0f ? "/oct" : ""), juce::Rectangle<float> (r.getX() - 6.0f, r.getBottom() - 11.0f, r.getWidth() + 10.0f, 11.0f), juce::Justification::centred);
    }
    // vibrato hint under MOD when the wheel drives the built-in vibrato
    if (mod > 0.01f && proc.engine.wheelVibratoActive())
    {
        g.setColour (juce::Colour (0xfffeca57).withAlpha (0.8f)); g.fillEllipse (modArea().getRight() - 3.0f, modArea().getY() - 3.0f, 5.0f, 5.0f);
    }
}

void KeybedSide::mouseDown (const juce::MouseEvent& e)
{
    startY = e.position.y;
    const bool popup = e.mods.isPopupMenu();
    if (bendArea().expanded (4.0f).contains (e.position)) { if (popup) { showBendMenu(); return; } drag = Drag::Bend; springT0 = -1.0; startVal = bend; return; }
    if (modArea().expanded (4.0f).contains (e.position))  { if (popup) { showModMenu(); return; } drag = Drag::Mod; startVal = mod; return; }
    if (monoArea().contains (e.position))
    {
        if (popup) { showModeMenu(); return; }
        const int md = (int) proc.patch.settings.mode;
        setVoiceMode (md == 0 ? lastMonoMode : 0);
        return;
    }
    if (glideArea().contains (e.position))
    {
        if (popup) { showGlideMenu(); return; }
        drag = Drag::Glide; startVal = glideToNorm (proc.patch.settings.glideMs); return;
    }
    if (voiceArea().contains (e.position))
    {
        juce::PopupMenu m;
        m.addSectionHeader ("Polyphony");
        for (int i : { 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 16, 20, 24, 32, 48, 64, 96, 128 }) m.addItem (i, juce::String (i) + (i == 1 ? " voice" : " voices"), true, i == shownLimit);
        juce::Component::SafePointer<KeybedSide> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r) { if (safe && r > 0 && safe->onSetVoices) safe->onSetVoices (r); });
    }
}

void KeybedSide::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (monoArea().contains (e.position) || voiceArea().contains (e.position) ? juce::MouseCursor::PointingHandCursor
                    : glideArea().contains (e.position) || bendArea().expanded (4.0f).contains (e.position) || modArea().expanded (4.0f).contains (e.position)
                        ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void KeybedSide::mouseDrag (const juce::MouseEvent& e)
{
    if (drag == Drag::Glide)
    {
        const float d = (startY - e.position.y) / (e.mods.isShiftDown() ? 600.0f : 150.0f);
        setGlide (normToGlide (startVal + d), false);
        return;
    }
    const float h = (drag == Drag::Bend ? bendArea() : modArea()).getHeight();
    const float d = (startY - e.position.y) / juce::jmax (20.0f, h);
    if (drag == Drag::Bend) sendBend (startVal + d * 2.0f);
    else if (drag == Drag::Mod) sendMod (startVal + d);
}

void KeybedSide::mouseUp (const juce::MouseEvent&)
{
    if (drag == Drag::Bend && std::abs (bend) > 1.0e-4f) { springFrom = bend; springT0 = juce::Time::getMillisecondCounterHiRes(); }
    if (drag == Drag::Glide) setGlide (proc.patch.settings.glideMs, true);
    drag = Drag::None;
}

void KeybedSide::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (modArea().expanded (4.0f).contains (e.position)) sendMod (0.0f);
    else if (bendArea().expanded (4.0f).contains (e.position)) sendBend (0.0f);
    else if (glideArea().contains (e.position)) setGlide (0.0f, true);
}

//------------------------------------------------------------------------------ patch actions
void KeybedSide::setVoiceMode (int mode)
{
    mode = juce::jlimit (0, 2, mode);
    if (mode != 0) lastMonoMode = mode;
    if ((int) proc.patch.settings.mode == mode) return;
    proc.pushUndo (mode == 0 ? "poly" : "mono");
    { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.mode = (sg::VoiceMode) mode; }
    proc.requestCompile();
    repaint();
}

// v63: glide behaviour (right-click the GLIDE knob)
void KeybedSide::showGlideMenu()
{
    const int gm = proc.patch.settings.glideMode, gt = proc.patch.settings.glideType;
    juce::PopupMenu m;
    m.addSectionHeader ("Glide");
    m.addItem (1, "Always (every note slides from the last one)", true, gm == 0);
    m.addItem (2, "Legato (slide only while another key is held)", true, gm == 1);
    m.addSeparator();
    m.addItem (3, "Constant time (Glide = slide length)", true, gt == 0);
    m.addItem (4, "Constant rate (Glide = time per octave)", true, gt == 1);
    m.addSeparator();
    m.addItem (5, "Glide off", proc.patch.settings.glideMs > 0.0f);
    juce::Component::SafePointer<KeybedSide> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        auto& pr = safe->proc;
        if (r == 5) { safe->setGlide (0.0f, true); return; }
        pr.pushUndo ("glide mode");
        {
            const juce::ScopedLock sl (pr.patchLock);
            if (r <= 2) pr.patch.settings.glideMode = r - 1; else pr.patch.settings.glideType = r - 3;
        }
        pr.engine.setGlideModeLive (pr.patch.settings.glideMode, pr.patch.settings.glideType);
        safe->repaint();
    });
}

void KeybedSide::setGlide (float ms, bool final)
{
    ms = juce::jlimit (0.0f, 3000.0f, ms);
    static bool undoPushed = false;
    if (! undoPushed && std::abs (ms - proc.patch.settings.glideMs) > 0.01f) { proc.pushUndo ("glide"); undoPushed = true; }
    { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.glideMs = ms; }
    proc.engine.setGlideLive (ms);                     // audible while dragging, no recompile
    if (final) undoPushed = false;
    repaint();
}

void KeybedSide::setBendRange (float st)
{
    proc.pushUndo ("bend range");
    { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.bendRange = st; }
    proc.engine.setBendRangeLive (st);
    proc.requestCompile();
}

void KeybedSide::setWheelVibrato (float st)
{
    proc.pushUndo ("mod wheel vibrato");
    { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.wheelVibrato = st; }
    proc.requestCompile();
}

bool KeybedSide::modWheelPatched() const
{
    const juce::ScopedLock sl (proc.patchLock);
    for (auto& cb : proc.patch.cables)
        if (cb.srcPort == 5) if (auto* sn = proc.patch.find (cb.srcNode)) if (sn->type == "note_in") return true;
    return false;
}

bool KeybedSide::assignModWheel (int nodeId, int input)
{
    proc.pushUndo ("assign mod wheel");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& P = proc.patch;
        auto* tn = P.find (nodeId);
        if (tn == nullptr || tn->node == nullptr || input < 0 || input >= (int) tn->node->spec.ins.size()) return false;
        const int prm = tn->node->spec.ins[(size_t) input].param;
        if (prm < 0) return false;
        const bool glob = tn->global;
        // a Note In in the same scope (and the same domain, so a global target is not driven once per voice)
        int ni = -1;
        for (auto& n : P.nodes) if (n.type == "note_in" && n.parent == tn->parent && n.global == glob) { ni = n.id; break; }
        if (ni < 0)
        {
            auto* nn = P.add ("note_in", tn->x - 420.0f, tn->y + 60.0f);
            if (nn == nullptr) return false;
            nn->parent = tn->parent; nn->global = glob; ni = nn->id;
        }
        // Scale/Offset: wheel 0..1 sweeps half the knob's range upwards (edit it like any module)
        const auto& ps = tn->node->spec.params[(size_t) prm];
        auto* mp = P.add ("map", tn->x - 210.0f, tn->y + 150.0f);
        if (mp == nullptr) return false;
        mp->parent = tn->parent; mp->global = glob;
        mp->label = "Mod Wheel > " + ps.name;
        mp->node->setParam (0, juce::jlimit (-100.0f, 100.0f, 0.5f * (ps.maxV - ps.minV)));
        mp->node->setParam (1, 0.0f);
        mp->node->snapSmoothing();
        P.connect (ni, 5, mp->id, 0);
        P.connect (mp->id, 0, nodeId, input);
    }
    proc.requestCompile();
    ++proc.patchVersion;
    return true;
}

int KeybedSide::removeModWheelAssignments()
{
    int removed = 0;
    proc.pushUndo ("remove mod wheel assignments");
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto& P = proc.patch;
        std::vector<int> maps;
        for (auto& cb : P.cables)
            if (cb.srcPort == 5) if (auto* sn = P.find (cb.srcNode)) if (sn->type == "note_in")
            {
                auto* dn = P.find (cb.dstNode);
                if (dn != nullptr && dn->type == "map" && juce::String (dn->label).startsWith ("Mod Wheel")) maps.push_back (dn->id);
            }
        for (int id : maps) { P.remove (id); ++removed; }
        // plain cables straight from the wheel
        const auto before = P.cables.size();
        P.cables.erase (std::remove_if (P.cables.begin(), P.cables.end(), [&] (const sg::Cable& cb)
        { auto* sn = P.find (cb.srcNode); return cb.srcPort == 5 && sn != nullptr && sn->type == "note_in"; }), P.cables.end());
        removed += (int) (before - P.cables.size());
    }
    proc.requestCompile();
    ++proc.patchVersion;
    return removed;
}

//------------------------------------------------------------------------------ menus
void KeybedSide::showBendMenu()
{
    juce::PopupMenu m;
    m.addSectionHeader ("Pitch bend range");
    const float cur = proc.patch.settings.bendRange;
    for (int st : { 1, 2, 3, 4, 5, 7, 12, 24, 48 }) m.addItem (st, juce::String (st) + (st == 1 ? " semitone" : " semitones"), true, std::abs (cur - (float) st) < 0.01f);
    juce::Component::SafePointer<KeybedSide> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r) { if (safe && r > 0) safe->setBendRange ((float) r); });
}

void KeybedSide::showModeMenu()
{
    juce::PopupMenu m;
    const int md = (int) proc.patch.settings.mode;
    m.addItem (1, "Poly", true, md == 0);
    m.addItem (2, "Mono (retrigger every note)", true, md == 1);
    m.addItem (3, "Mono Legato (no retrigger while held)", true, md == 2);
    juce::Component::SafePointer<KeybedSide> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r) { if (safe && r > 0) safe->setVoiceMode (r - 1); });
}

void KeybedSide::showModMenu()
{
    juce::PopupMenu m, vib, assign;
    const bool patched = modWheelPatched();
    const float cur = proc.patch.settings.wheelVibrato;
    const std::pair<int, float> depths[] = { { 0, 0.0f }, { 10, 0.1f }, { 20, 0.2f }, { 30, 0.3f }, { 50, 0.5f }, { 100, 1.0f }, { 200, 2.0f } };
    for (auto& [cents, st] : depths) vib.addItem (10 + cents, cents == 0 ? juce::String ("Off") : "+/- " + juce::String (cents) + " cents", true, std::abs (cur - st) < 0.005f);
    m.addSubMenu (patched ? "Built-in vibrato (bypassed: the wheel is patched)" : "Built-in vibrato", vib);
    // every top-level module knob that has a modulation input
    std::vector<std::pair<int, int>> targets;
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (auto& n : proc.patch.nodes)
        {
            if (n.node == nullptr || n.parent != -1 || n.type == "note_in" || n.type == "map" || n.type == "audio_out" || n.type == "audio_in") continue;
            juce::PopupMenu sub;
            for (int i = 0; i < (int) n.node->spec.ins.size(); ++i)
            {
                const int prm = n.node->spec.ins[(size_t) i].param;
                if (prm < 0 || ! n.node->spec.params[(size_t) prm].choices.empty()) continue;
                sub.addItem (1000 + (int) targets.size(), n.node->spec.params[(size_t) prm].name);
                targets.push_back ({ n.id, i });
            }
            if (sub.getNumItems() > 0) assign.addSubMenu (n.label.empty() ? n.node->spec.name : n.label, sub);
        }
    }
    m.addSubMenu ("Assign mod wheel to", assign, ! targets.empty());
    m.addItem (2, "Remove mod wheel assignments", patched);
    juce::Component::SafePointer<KeybedSide> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe, targets] (int r)
    {
        if (! safe || r <= 0) return;
        if (r == 2) safe->removeModWheelAssignments();
        else if (r >= 1000 && r - 1000 < (int) targets.size()) safe->assignModWheel (targets[(size_t) (r - 1000)].first, targets[(size_t) (r - 1000)].second);
        else if (r >= 10 && r <= 210) safe->setWheelVibrato ((float) (r - 10) / 100.0f);
    });
}
} // namespace sgui
