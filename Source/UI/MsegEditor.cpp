// =============================================================================
//  Spectra Grid - MSEG function editor (see MsegEditor.h)
// =============================================================================
#include <cstring>
#include "MsegEditor.h"
#include "ProductLayout.h"
#include "UserPresetTrash.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
namespace
{
constexpr int kMaxPoints = 72;
const char* kModeNames[4] = { "Free", "Steps", "Ramp Up", "Ramp Down" };
const char* kShapeNames[6] = { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "ADSR" };
const int kShapePresets[6] = { sg::Curve::Sine, sg::Curve::Triangle, sg::Curve::SawUp, sg::Curve::SawDown, sg::Curve::Square, sg::Curve::ADSR };

int paramIndex (const sg::Node& n, const char* name)
{
    for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == name) return i;
    return -1;
}
juce::String curveToText (const sg::Curve& c)
{
    juce::String s ("SGFN1");
    for (auto& p : c.pts) s << " " << juce::String (p.x, 5) << "," << juce::String (p.y, 5) << "," << juce::String (p.curve, 4);
    return s;
}
bool textToCurve (const juce::String& text, sg::Curve& out)
{
    auto t = juce::StringArray::fromTokens (text.trim(), " \n\r\t", "");
    if (t.size() < 3 || t[0] != "SGFN1") return false;
    sg::Curve c;
    for (int i = 1; i < t.size() && (int) c.pts.size() < kMaxPoints; ++i)
    {
        auto v = juce::StringArray::fromTokens (t[i], ",", "");
        if (v.size() != 3) return false;
        c.pts.push_back ({ v[0].getFloatValue(), v[1].getFloatValue(), v[2].getFloatValue() });
    }
    if (c.pts.size() < 2) return false;
    c.sanitize();
    out = c;
    return true;
}
} // namespace

//==============================================================================
MsegEditor::MsegEditor (SpectraGridProcessor& p) : proc (p), panel (p)
{
    setOpaque (true);
    addAndMakeVisible (view);
    addAndMakeVisible (panel);
    addAndMakeVisible (closeBtn);
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    for (int i = 0; i < 4; ++i)
    {
        auto& b = modeBtns[i];
        b.setButtonText (kModeNames[i]);
        b.setClickingTogglesState (false);
        b.setTooltip (i == 0 ? "Free: click to add a point and drag it; drag the round handles to bend a segment"
                     : i == 1 ? "Steps: click / drag across the grid to draw steps"
                     : i == 2 ? "Ramp Up: click / drag to draw rising ramps, one per grid cell"
                     : "Ramp Down: click / drag to draw falling ramps (saw), one per grid cell");
        b.onClick = [this, i] { drawMode = (DrawMode) i; refreshTools(); };
        addAndMakeVisible (b);
    }
    curveBtn.setTooltip ("Curve: drawn ramps get a gradual curve instead of a straight line");
    curveBtn.onClick = [this] { curveOn = ! curveOn; if (keep) setParam (paramIndex (*keep, "Draw Curve"), curveOn ? 1.0f : 0.0f); refreshTools(); };
    magnetBtn.setTooltip ("Magnet: snap points to the grid");
    magnetBtn.onClick = [this] { if (keep) setParam (paramIndex (*keep, "Snap"), snap() ? 0.0f : 1.0f); refreshTools(); };
    shiftL.setTooltip ("Shift the function one grid step earlier"); shiftL.onClick = [this] { shift (-1); };
    shiftR.setTooltip ("Shift the function one grid step later");   shiftR.onClick = [this] { shift (1); };
    x2Btn.setTooltip ("x2: repeat the function twice in the same length (doubles its rate)"); x2Btn.onClick = [this] { times2(); };
    for (int i = 0; i < 6; ++i)
    {
        shapeBtns[i].setButtonText (kShapeNames[i]);
        shapeBtns[i].setTooltip (juce::String ("Reset to a basic shape: ") + kShapeNames[i] + " (Undo brings the old one back)");
        shapeBtns[i].onClick = [this, i] { basicShape (i); };
        addAndMakeVisible (shapeBtns[i]);
    }
    presetBtn.setTooltip ("Function presets: factory shapes and your saved functions");
    presetBtn.onClick = [this] { showPresetMenu(); };
    saveBtn.setTooltip ("Save this function as a user preset");
    saveBtn.onClick = [this]
    {
        auto* w = new juce::AlertWindow ("Save function", "Preset name:", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", presetName);
        w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<MsegEditor> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int r)
        {
            if (safe && r == 1) safe->savePreset (w->getTextEditorContents ("name"));
        }), true);
    };
    copyBtn.setTooltip ("Copy this function (paste it into any MSEG)");
    copyBtn.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (clipboardText()); };
    pasteBtn.setTooltip ("Paste a copied function");
    pasteBtn.onClick = [this] { pasteFrom (juce::SystemClipboard::getTextFromClipboard()); };
    for (auto* b : { &curveBtn, &magnetBtn, &shiftL, &shiftR, &x2Btn, &presetBtn, &saveBtn, &copyBtn, &pasteBtn }) addAndMakeVisible (*b);
    for (int i = 1; i <= 64; i *= 2) { gridXBox.addItem (juce::String (i), i); }
    for (int i : { 3, 6, 12, 24, 48 }) gridXBox.addItem (juce::String (i), i);
    for (int i = 1; i <= 32; i *= 2) gridYBox.addItem (juce::String (i), i);
    for (int i : { 3, 6, 12, 24 }) gridYBox.addItem (juce::String (i), i);
    gridXBox.setTooltip ("Horizontal grid (also the step length of the draw modes)");
    gridYBox.setTooltip ("Vertical grid (value snapping)");
    gridXBox.onChange = [this] { if (keep) setParam (paramIndex (*keep, "Grid X"), (float) gridXBox.getSelectedId()); view.repaint(); };
    gridYBox.onChange = [this] { if (keep) setParam (paramIndex (*keep, "Grid Y"), (float) gridYBox.getSelectedId()); view.repaint(); };
    addAndMakeVisible (gridXBox); addAndMakeVisible (gridYBox);
    gridLabel.setText ("Grid", juce::dontSendNotification);
    gridLabel.setColour (juce::Label::textColourId, col::textDim);
    addAndMakeVisible (gridLabel);
}

std::shared_ptr<sg::Node> MsegEditor::node() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}

float MsegEditor::param (int i) const { return keep && i >= 0 && i < keep->numParams() ? keep->p (i) : 0.0f; }
void MsegEditor::setParam (int i, float v) { if (keep && i >= 0) { const juce::ScopedLock sl (proc.patchLock); keep->setParam (i, v); } }
int MsegEditor::gridX() const { return keep ? juce::jmax (1, juce::roundToInt (param (paramIndex (*keep, "Grid X")))) : 16; }
int MsegEditor::gridY() const { return keep ? juce::jmax (1, juce::roundToInt (param (paramIndex (*keep, "Grid Y")))) : 8; }
bool MsegEditor::snap() const { return keep && param (paramIndex (*keep, "Snap")) > 0.5f; }
int MsegEditor::sustainPoint() const { return keep ? juce::roundToInt (param (paramIndex (*keep, "Sustain Point"))) - 1 : -1; }

bool MsegEditor::open (int id)
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (id);
        if (n == nullptr || ! handles (n->node->spec)) return false;
        nodeId = id; keep = n->node;
        if (auto* h = dynamic_cast<sg::CurveHost*> (keep.get())) cur = h->getCurve (0);
    }
    accent = categoryColour (keep->spec.cat);
    auto grp = [this] (const juce::String& t, std::initializer_list<const char*> names, juce::Colour c)
    {
        ParamPanel::Group g { t, {}, c };
        for (auto* nm : names) if (int i = paramIndex (*keep, nm); i >= 0) g.params.push_back (i);
        return g;
    };
    std::vector<ParamPanel::Group> groups {
        grp ("Play", { "Mode", "Retrigger", "Sync", "Length", "Beats", "Rate", "Speed" }, juce::Colour (0xff5ee8d2)),
        grp ("Output", { "Depth", "Polarity", "Smooth", "Velocity" }, juce::Colour (0xfffeca57)),
        grp ("Loop", { "Loop", "Loop Start", "Loop End" }, juce::Colour (0xffb48ead)) };
    panel.setNode (id, std::move (groups), "mseg");
    curveOn = param (paramIndex (*keep, "Draw Curve")) > 0.5f;
    view.selected.clear();
    refreshTools();
    startTimerHz (30);
    resized();
    repaint();
    return true;
}

void MsegEditor::refreshTools()
{
    for (int i = 0; i < 4; ++i) modeBtns[i].setToggleState (drawMode == i, juce::dontSendNotification);
    curveBtn.setToggleState (curveOn, juce::dontSendNotification);
    magnetBtn.setToggleState (snap(), juce::dontSendNotification);
    gridXBox.setSelectedId (gridX(), juce::dontSendNotification);
    gridYBox.setSelectedId (gridY(), juce::dontSendNotification);
    for (auto* b : { &modeBtns[0], &modeBtns[1], &modeBtns[2], &modeBtns[3], &curveBtn, &magnetBtn })
        b->setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.85f));
    presetBtn.setButtonText (presetName + "  v");
    view.repaint();
}

void MsegEditor::commit()
{
    // keep the sustain point on the same breakpoint when points are added or removed before it
    if (keep == nullptr) return;
    cur.sanitize();
    if (auto* h = dynamic_cast<sg::CurveHost*> (keep.get())) { const juce::ScopedLock sl (proc.patchLock); h->setCurve (0, cur); }
    lastSig = 0;
    view.repaint();
}

void MsegEditor::setShape (const sg::Curve& c, const juce::String& what)
{
    proc.pushUndo (what);
    cur = c;
    if ((int) cur.pts.size() > kMaxPoints) cur.pts.resize ((size_t) kMaxPoints);
    view.selected.clear();
    setSustain (-1);
    commit();
}

void MsegEditor::setSustain (int pointIndex)
{
    if (keep) setParam (paramIndex (*keep, "Sustain Point"), (float) (pointIndex + 1));
    view.repaint();
}

void MsegEditor::basicShape (int which) { presetName = kShapeNames[which]; setShape (sg::Curve::preset (kShapePresets[juce::jlimit (0, 5, which)]), "function shape"); refreshTools(); }

void MsegEditor::shift (int dir)
{
    // rotate the (periodic) function by one horizontal grid step. The period boundary keeps its jump:
    // the old last point lands just before the boundary, the old first point on it.
    proc.pushUndo ("shift function");
    const float d = (float) dir / (float) gridX();
    const sg::Curve old = cur;
    const auto wrap = [] (float x) { x -= std::floor (x); return x; };
    const float b = wrap (d);
    sg::Curve c;
    const auto& P = old.pts;
    for (size_t i = 1; i + 1 < P.size(); ++i)
    {
        auto q = P[i];
        q.x = wrap (q.x + d);
        if (q.x > 1.0e-5f && q.x < 1.0f - 1.0e-5f) c.pts.push_back (q);
    }
    if (b > 2.0e-4f && b < 1.0f - 2.0e-4f)
    {
        c.pts.push_back ({ b - 1.0e-4f, P.back().y, 0.0f });
        c.pts.push_back ({ b, P.front().y, P.front().curve });
    }
    const float v0 = old.eval (wrap (-d) < 1.0e-6f ? 0.0f : wrap (-d));
    c.pts.push_back ({ 0.0f, b <= 2.0e-4f ? P.front().y : v0, 0.0f });
    c.pts.push_back ({ 1.0f, b <= 2.0e-4f ? P.back().y : v0, 0.0f });
    std::stable_sort (c.pts.begin(), c.pts.end(), [] (auto& p1, auto& p2) { return p1.x < p2.x; });
    // the segment that now starts at x = 0 continues the one that crossed the boundary: give it that segment's curve
    for (size_t i = 0; i + 1 < P.size(); ++i)
        if (wrap (P[i].x + d) > wrap (P[i + 1].x + d) && P[i + 1].x < 1.0f) { c.pts.front().curve = 0.0f; break; }
    cur = c;
    setSustain (-1);
    view.selected.clear();
    commit();
}

void MsegEditor::times2()
{
    const auto& P = cur.pts;
    const bool joinStep = std::abs (P.back().y - P.front().y) > 1.0e-4f;
    const size_t need = (P.size() - 1) * 2 + 1 + (joinStep ? 1 : 0);
    if (need > (size_t) kMaxPoints) return;          // would exceed the 72-point limit
    proc.pushUndo ("function x2");
    sg::Curve c;
    for (int half = 0; half < 2; ++half)
    {
        for (size_t i = 0; i + 1 < P.size(); ++i) c.pts.push_back ({ 0.5f * (float) half + P[i].x * 0.5f, P[i].y, P[i].curve });
        if (half == 0 && joinStep) c.pts.push_back ({ 0.5f - 1.0e-4f, P.back().y, 0.0f });
    }
    c.pts.push_back ({ 1.0f, P.back().y, 0.0f });
    cur = c;
    setSustain (-1);
    view.selected.clear();
    commit();
}

void MsegEditor::deleteSelected()
{
    if (view.selected.empty()) return;
    proc.pushUndo ("delete points");
    const int sus = sustainPoint();
    std::vector<sg::CurvePoint> keepPts;
    int newSus = -1;
    for (int i = 0; i < (int) cur.pts.size(); ++i)
    {
        const bool endPoint = i == 0 || i == (int) cur.pts.size() - 1;
        if (endPoint || view.selected.count (i) == 0) { if (i == sus) newSus = (int) keepPts.size(); keepPts.push_back (cur.pts[(size_t) i]); }
    }
    cur.pts = keepPts;
    view.selected.clear();
    setSustain (newSus);
    commit();
}

void MsegEditor::paintCell (juce::Point<float> v)
{
    // Steps / Ramp Up / Ramp Down: the grid cell under the mouse gets a step or a ramp (one segment)
    const int gx = gridX();
    const int cell = juce::jlimit (0, gx - 1, (int) std::floor (v.x * (float) gx));
    const float x0 = (float) cell / (float) gx, x1 = (float) (cell + 1) / (float) gx;
    float y = juce::jlimit (0.0f, 1.0f, v.y);
    if (snap()) y = std::round (y * (float) gridY()) / (float) gridY();
    const float c = curveOn ? (drawMode == RampUp ? -0.25f : 0.25f) : 0.0f;          // Curve: a gentle bend
    auto& P = cur.pts;
    const bool last = cell == gx - 1;
    std::vector<sg::CurvePoint> np;
    for (auto& q : P) if (! (q.x >= x0 - 1.0e-6f && q.x < x1 - 1.0e-6f)) np.push_back (q);
    if (last) np.erase (std::remove_if (np.begin(), np.end(), [] (const sg::CurvePoint& q) { return q.x >= 1.0f - 1.0e-6f; }), np.end());
    // remember where the sustain point is, to find it again after the rebuild
    const int susBefore = sustainPoint();
    const float susX = susBefore >= 0 && susBefore < (int) P.size() ? P[(size_t) susBefore].x : -1.0f;
    const float a = drawMode == Steps ? y : drawMode == RampUp ? 0.0f : y;
    const float b = drawMode == Steps ? y : drawMode == RampUp ? y : 0.0f;
    np.push_back ({ x0, a, drawMode == Steps ? 0.0f : c });
    if (last) np.push_back ({ 1.0f, b, 0.0f });
    else np.push_back ({ x1 - 1.0e-4f, b, 0.0f });
    std::stable_sort (np.begin(), np.end(), [] (auto& p1, auto& p2) { return p1.x < p2.x; });
    if ((int) np.size() > kMaxPoints) return;
    if (np.front().x > 0.0f) np.insert (np.begin(), { 0.0f, np.front().y, 0.0f });
    if (np.back().x < 1.0f) np.push_back ({ 1.0f, np.back().y, 0.0f });
    cur.pts = np;
    if (susX >= 0.0f)
    {
        int found = -1;
        for (int i = 0; i < (int) cur.pts.size(); ++i) if (std::abs (cur.pts[(size_t) i].x - susX) < 1.0e-5f) { found = i; break; }
        if (found != susBefore) setSustain (found);
    }
    commit();
}

//------------------------------------------------------------------------------ presets / clipboard
juce::File MsegEditor::presetDir() const
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Spectra Grid").getChildFile ("Functions");
}
bool MsegEditor::savePreset (const juce::String& nameIn)
{
    const auto name = juce::File::createLegalFileName (nameIn.trim());
    if (name.isEmpty()) return false;
    presetDir().createDirectory();
    const bool ok = presetDir().getChildFile (name + ".sgfn").replaceWithText (curveToText (cur));
    if (ok) { presetName = name; refreshTools(); }
    return ok;
}
bool MsegEditor::loadPreset (const juce::File& f)
{
    sg::Curve c;
    if (! textToCurve (f.loadFileAsString(), c)) return false;
    presetName = f.getFileNameWithoutExtension();
    setShape (c, "load function preset");
    refreshTools();
    return true;
}
juce::String MsegEditor::clipboardText() const { return curveToText (cur); }
bool MsegEditor::pasteFrom (const juce::String& text)
{
    sg::Curve c;
    if (! textToCurve (text, c)) return false;
    setShape (c, "paste function");
    return true;
}

void MsegEditor::showPresetMenu()
{
    juce::PopupMenu m, factory, user, del;
    const auto names = sg::Curve::presetNames();
    const auto hidden = hiddenfactory::load ("FunctionPresets");     // v29.27: factory shapes can be deleted (hidden) too
    for (int i = 0; i < (int) names.size(); ++i)
        if (! hidden.contains (juce::String (names[(size_t) i])))
        {
            factory.addItem (100 + i, names[(size_t) i]);
            del.addItem (5000 + i, juce::String (names[(size_t) i]) + "  (factory)");
        }
    m.addSubMenu ("Factory", factory);
    auto files = presetDir().findChildFiles (juce::File::findFiles, false, "*.sgfn");
    files.sort();
    if (del.getNumItems() > 0 && ! files.isEmpty()) del.addSeparator();
    for (int i = 0; i < files.size(); ++i) { user.addItem (1000 + i, files[i].getFileNameWithoutExtension()); del.addItem (3000 + i, files[i].getFileNameWithoutExtension()); }
    if (files.isEmpty()) user.addItem (-1, "(no saved functions yet - use Save)", false);
    m.addSubMenu ("User", user);
    m.addSubMenu ("Delete", del, del.getNumItems() > 0);
    if (! hidden.isEmpty()) m.addItem (2, "Restore factory presets (" + juce::String (hidden.size()) + " hidden)");
    juce::Component::SafePointer<MsegEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetBtn), [safe, files, names] (int r)
    {
        if (! safe || r <= 0) return;
        if (r == 2) { hiddenfactory::restore ("FunctionPresets"); return; }
        if (r >= 5000) { hiddenfactory::confirmHide (*safe.getComponent(), "FunctionPresets", juce::StringArray (juce::String (names[(size_t) (r - 5000)]))); return; }
        if (r >= 3000) { trashUserPreset (*safe.getComponent(), files[r - 3000]); return; }
        if (r >= 1000) { safe->loadPreset (files[r - 1000]); return; }
        safe->presetName = names[(size_t) (r - 100)];
        safe->setShape (sg::Curve::preset (r - 100), "function preset");
        safe->refreshTools();
    });
}

//------------------------------------------------------------------------------
void MsegEditor::timerCallback()
{
    if (! isShowing()) return;
    auto n = node();
    if (n == nullptr || n != keep) { stopTimer(); if (onClose) onClose(); return; }
    // follow changes made elsewhere (undo, the module face) when not dragging
    bool changed = false;
    float ph = -1.0f;
    if (auto* h = dynamic_cast<sg::CurveHost*> (n.get()))
    {
        ph = h->playhead (0);
        if (view.op == View::Op::None)
        {
            sg::Curve c; { const juce::ScopedLock sl (proc.patchLock); c = h->getCurve (0); }
            if (c.flatten() != cur.flatten()) { cur = c; view.selected.clear(); changed = true; }
        }
    }
    // v26: repaint only when the curve or the playhead moved (it was every frame)
    if (changed || std::abs (ph - lastPlayhead) > 1.0e-5f) { lastPlayhead = ph; view.repaint(); }
}

void MsegEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto t = headArea.reduced (16, 0);
    t.setRight(juce::jmax(t.getX(),modulePresetsButton.getX()-6));
    g.setColour (accent); g.fillRect (t.getX(), t.getY() + 12, 4, t.getHeight() - 24);
    g.setColour (col::text); g.setFont (uiFont (19.0f, true));
    g.drawText ("MSEG  -  FUNCTION", t.withTrimmedLeft (14).removeFromTop (t.getHeight() / 2 + 6).withTrimmedTop (6), juce::Justification::bottomLeft);
    g.setColour (col::textDim); g.setFont (uiFont (12.5f));
    juce::String sub ("up to 72 breakpoints  -  click adds, double-click deletes, drag the round handles to bend, Ctrl-drag selects, right-click a point to set the sustain");
    g.drawFittedText(sub,t.withTrimmedLeft(14).removeFromBottom(t.getHeight()/2-4),juce::Justification::topLeft,1,.65f);
    g.setColour (col::outline); g.drawHorizontalLine (toolArea.getBottom() + 2, (float) toolArea.getX(), (float) toolArea.getRight());
}

void MsegEditor::resized()
{
    auto r = getLocalBounds();
    headArea = r.removeFromTop (54);
    auto header = headArea.reduced (16, 12);
    closeBtn.setBounds (header.removeFromRight (80));
    header.removeFromRight (8);
    modulePresetsButton.setBounds (header.removeFromRight (120));
    r.reduce (16, 0); r.removeFromBottom (12);
    toolArea = r.removeFromTop (30);
    auto t = toolArea;
    for (auto& b : modeBtns) { b.setBounds (t.removeFromLeft (78).reduced (1, 2)); }
    t.removeFromLeft (10);
    curveBtn.setBounds (t.removeFromLeft (62).reduced (1, 2));
    magnetBtn.setBounds (t.removeFromLeft (70).reduced (1, 2));
    t.removeFromLeft (6);
    gridLabel.setBounds (t.removeFromLeft (36));
    gridXBox.setBounds (t.removeFromLeft (58).reduced (1, 3));
    gridYBox.setBounds (t.removeFromLeft (58).reduced (1, 3));
    t.removeFromLeft (10);
    shiftL.setBounds (t.removeFromLeft (30).reduced (1, 2));
    shiftR.setBounds (t.removeFromLeft (30).reduced (1, 2));
    x2Btn.setBounds (t.removeFromLeft (40).reduced (1, 2));
    t.removeFromLeft (10);
    if (t.getWidth() < 326 + 6 * 64)
    {
        t = r.removeFromTop (32);
        toolArea = toolArea.getUnion(t);
    }
    copyBtn.setBounds (t.removeFromRight (56).reduced (1, 2));
    pasteBtn.setBounds (t.removeFromRight (56).reduced (1, 2));
    saveBtn.setBounds (t.removeFromRight (56).reduced (1, 2));
    presetBtn.setBounds (t.removeFromRight (150).reduced (1, 2));
    t.removeFromRight (8);
    const int sw = juce::jmin (78, t.getWidth() / 6);
    for (auto& b : shapeBtns) b.setBounds (t.removeFromLeft (sw).reduced (1, 2));
    r.removeFromTop (8);
    panel.setBounds (r.removeFromBottom (productlayout::fittedPanelHeight(r.getHeight(), panel.idealHeight(r.getWidth()))));
    r.removeFromBottom (8);
    view.setBounds (r);
}

bool MsegEditor::keyPressed (const juce::KeyPress& k)
{
    if (k.isKeyCode (juce::KeyPress::escapeKey)) { if (onClose) onClose(); return true; }
    return view.keyPressed (k);
}

//==============================================================================
// the function view
juce::Rectangle<float> MsegEditor::View::plot() const { return getLocalBounds().toFloat().reduced (14.0f, 10.0f).withTrimmedBottom (18.0f); }
juce::Point<float> MsegEditor::View::toScreen (float x, float y) const { const auto p = plot(); return { p.getX() + x * p.getWidth(), p.getBottom() - y * p.getHeight() }; }
juce::Point<float> MsegEditor::View::toValue (juce::Point<float> s) const
{
    const auto p = plot();
    return { juce::jlimit (0.0f, 1.0f, (s.x - p.getX()) / p.getWidth()), juce::jlimit (0.0f, 1.0f, (p.getBottom() - s.y) / p.getHeight()) };
}
int MsegEditor::View::hitPoint (juce::Point<float> s) const
{
    const auto& P = owner.cur.pts;
    int best = -1; float bd = 9.0f;
    for (int i = 0; i < (int) P.size(); ++i) { const float d = toScreen (P[(size_t) i].x, P[(size_t) i].y).getDistanceFrom (s); if (d < bd) { bd = d; best = i; } }
    return best;
}
juce::Point<float> MsegEditor::View::handlePos (int seg) const
{
    const auto& P = owner.cur.pts;
    const float xm = 0.5f * (P[(size_t) seg].x + P[(size_t) seg + 1].x);
    return toScreen (xm, owner.cur.eval (xm));
}
int MsegEditor::View::hitHandle (juce::Point<float> s) const
{
    const auto& P = owner.cur.pts;
    for (int i = 0; i + 1 < (int) P.size(); ++i)
    {
        if (toScreen (P[(size_t) i + 1].x, 0).x - toScreen (P[(size_t) i].x, 0).x < 14.0f) continue;     // too short for a handle
        if (std::abs (P[(size_t) i + 1].y - P[(size_t) i].y) < 1.0e-4f) continue;                     // flat: nothing to bend
        if (handlePos (i).getDistanceFrom (s) < 8.0f) return i;
    }
    return -1;
}

void MsegEditor::View::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0e1116)); g.fillRoundedRectangle (b, 6.0f);
    const auto pr = plot();
    const int gx = owner.gridX(), gy = owner.gridY();
    for (int i = 0; i <= gx; ++i) { const float x = pr.getX() + pr.getWidth() * (float) i / (float) gx; g.setColour (juce::Colours::white.withAlpha (i % 4 == 0 ? 0.10f : 0.05f)); g.drawVerticalLine ((int) x, pr.getY(), pr.getBottom()); }
    for (int i = 0; i <= gy; ++i) { const float y = pr.getBottom() - pr.getHeight() * (float) i / (float) gy; g.setColour (juce::Colours::white.withAlpha (0.05f)); g.drawHorizontalLine ((int) y, pr.getX(), pr.getRight()); }
    const bool bip = owner.keep && owner.param (paramIndex (*owner.keep, "Polarity")) > 0.5f;
    if (bip) { g.setColour (juce::Colours::white.withAlpha (0.22f)); g.drawHorizontalLine ((int) pr.getCentreY(), pr.getX(), pr.getRight()); }
    const auto acc = owner.accent;
    // loop section (Envelope Loop, or the loop region switched on)
    const int mode = owner.keep ? juce::roundToInt (owner.param (paramIndex (*owner.keep, "Mode"))) : 0;
    const bool loopVisible = owner.keep && (mode == 3 || owner.param (paramIndex (*owner.keep, "Loop")) > 0.5f);
    if (loopVisible)
    {
        float ls = owner.param (paramIndex (*owner.keep, "Loop Start")), le = owner.param (paramIndex (*owner.keep, "Loop End"));
        if (le < ls) std::swap (ls, le);
        const float xa = toScreen (ls, 0).x, xb = toScreen (le, 0).x;
        g.setColour (juce::Colour (0xffb48ead).withAlpha (0.10f)); g.fillRect (juce::Rectangle<float> (xa, pr.getY(), xb - xa, pr.getHeight()));
        g.setColour (juce::Colour (0xffb48ead));
        for (float x : { xa, xb })
        {
            g.drawVerticalLine ((int) x, pr.getY(), pr.getBottom());
            juce::Path tri; tri.addTriangle (x - 7, pr.getBottom() + 16, x + 7, pr.getBottom() + 16, x, pr.getBottom() + 4); g.fillPath (tri);
        }
        g.setFont (uiFont (10.0f, true)); g.drawText ("LOOP", juce::Rectangle<float> (xa + 4, pr.getY() + 2, 60, 12), juce::Justification::centredLeft);
    }
    // the curve
    juce::Path path;
    const int N = juce::jmax (64, (int) pr.getWidth());
    for (int i = 0; i <= N; ++i)
    {
        const float x = (float) i / (float) N;
        const auto s = toScreen (x, owner.cur.eval (x));
        if (i == 0) path.startNewSubPath (s); else path.lineTo (s);
    }
    juce::Path fill (path); fill.lineTo (pr.getRight(), pr.getBottom()); fill.lineTo (pr.getX(), pr.getBottom()); fill.closeSubPath();
    g.setGradientFill (juce::ColourGradient (acc.withAlpha (0.28f), pr.getX(), pr.getY(), acc.withAlpha (0.02f), pr.getX(), pr.getBottom(), false));
    g.fillPath (fill);
    g.setColour (acc.withAlpha (0.25f)); g.strokePath (path, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (acc); g.strokePath (path, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // grab handles
    const auto& P = owner.cur.pts;
    for (int i = 0; i + 1 < (int) P.size(); ++i)
    {
        if (toScreen (P[(size_t) i + 1].x, 0).x - toScreen (P[(size_t) i].x, 0).x < 14.0f || std::abs (P[(size_t) i + 1].y - P[(size_t) i].y) < 1.0e-4f) continue;
        const auto h = handlePos (i);
        g.setColour (i == hoverHandle || (op == Op::Handle && active == i) ? juce::Colours::white : acc.withAlpha (0.55f));
        g.drawEllipse (h.x - 4.0f, h.y - 4.0f, 8.0f, 8.0f, 1.5f);
    }
    // breakpoints
    const int sus = owner.sustainPoint();
    for (int i = 0; i < (int) P.size(); ++i)
    {
        const auto s = toScreen (P[(size_t) i].x, P[(size_t) i].y);
        const bool sel = selected.count (i) > 0, hot = i == hover;
        const float r = sel || hot ? 6.0f : 4.5f;
        g.setColour (juce::Colour (0xff0e1116)); g.fillEllipse (s.x - r, s.y - r, 2 * r, 2 * r);
        g.setColour (sel ? juce::Colours::white : acc); g.drawEllipse (s.x - r, s.y - r, 2 * r, 2 * r, 2.0f);
        if (i == sus)
        {
            g.setColour (juce::Colour (0xfffeca57));
            g.drawEllipse (s.x - 9, s.y - 9, 18, 18, 1.5f);
            g.setFont (uiFont (10.0f, true)); g.drawText ("S", juce::Rectangle<float> (s.x - 8, s.y - 24, 16, 12), juce::Justification::centred);
            g.setColour (juce::Colour (0xfffeca57).withAlpha (0.35f)); g.drawVerticalLine ((int) s.x, pr.getY(), pr.getBottom());
        }
    }
    // playhead
    if (owner.keep)
        if (auto* h = dynamic_cast<sg::CurveHost*> (owner.keep.get()))
        {
            const float ph = h->playhead (0);
            if (ph >= 0.0f && ph <= 1.0f && owner.proc.engine.stats.activeVoices.load() > 0)
            {
                const auto s = toScreen (ph, owner.cur.eval (ph));
                g.setColour (juce::Colours::white.withAlpha (0.35f)); g.drawVerticalLine ((int) s.x, pr.getY(), pr.getBottom());
                g.setColour (juce::Colours::white); g.fillEllipse (s.x - 4, s.y - 4, 8, 8);
            }
        }
    if (op == Op::Box)
    {
        const auto box = juce::Rectangle<float> (downPos, boxEnd);
        g.setColour (col::select.withAlpha (0.12f)); g.fillRect (box);
        g.setColour (col::select); g.drawRect (box, 1.0f);
    }
    g.setColour (juce::Colours::white.withAlpha (0.45f)); g.setFont (uiFont (10.5f));
    g.drawText (juce::String ((int) P.size()) + " / 72 points   draw: " + kModeNames[(int) owner.drawMode], b.reduced (10.0f, 3.0f), juce::Justification::bottomRight);
}

juce::String MsegEditor::View::getTooltip()
{
    const auto m = getMouseXYRelative().toFloat();
    if (hitPoint (m) >= 0) return "Drag to move; double-click to delete; right-click: set sustain / delete";
    if (hitHandle (m) >= 0) return "Drag up / down to bend this segment; double-click to straighten it";
    return owner.drawMode == Free ? "Click to add a breakpoint (Ctrl-drag to select several)" : "Click or drag across the grid to draw";
}

void MsegEditor::View::mouseMove (const juce::MouseEvent& e)
{
    const int h = hitPoint (e.position), hh = h < 0 ? hitHandle (e.position) : -1;
    if (h != hover || hh != hoverHandle) { hover = h; hoverHandle = hh; repaint(); }
    setMouseCursor (h >= 0 ? juce::MouseCursor::DraggingHandCursor : hh >= 0 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::CrosshairCursor);
}

void MsegEditor::View::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    downPos = e.position; boxEnd = e.position;
    op = Op::None; active = -1; lastCell = -1;
    auto& P = owner.cur.pts;
    const int hp = hitPoint (e.position);
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu m;
        if (hp >= 0)
        {
            const bool end = hp == 0 || hp == (int) P.size() - 1;
            m.addItem (1, "Delete point", ! end);
            m.addItem (2, "Set sustain", true, owner.sustainPoint() == hp);
            if (owner.sustainPoint() >= 0) m.addItem (3, "Clear sustain");
        }
        if (! selected.empty()) m.addItem (4, "Delete selected points (" + juce::String ((int) selected.size()) + ")");
        if (m.getNumItems() == 0) return;
        juce::Component::SafePointer<View> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, hp] (int r)
        {
            if (! safe) return;
            auto& o = safe->owner;
            if (r == 1) { safe->selected = { hp }; o.deleteSelected(); }
            else if (r == 2) { o.proc.pushUndo ("set sustain"); o.setSustain (hp); }
            else if (r == 3) { o.proc.pushUndo ("clear sustain"); o.setSustain (-1); }
            else if (r == 4) o.deleteSelected();
        });
        return;
    }
    // loop markers
    if (owner.keep)
    {
        const auto pr = plot();
        const int mode = juce::roundToInt (owner.param (paramIndex (*owner.keep, "Mode")));
        if ((mode == 3 || owner.param (paramIndex (*owner.keep, "Loop")) > 0.5f) && e.position.y > pr.getBottom())
        {
            const float xa = toScreen (owner.param (paramIndex (*owner.keep, "Loop Start")), 0).x, xb = toScreen (owner.param (paramIndex (*owner.keep, "Loop End")), 0).x;
            if (std::abs (e.position.x - xa) < 10.0f) { owner.proc.pushUndo ("loop start"); op = Op::LoopStart; return; }
            if (std::abs (e.position.x - xb) < 10.0f) { owner.proc.pushUndo ("loop end"); op = Op::LoopEnd; return; }
        }
    }
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) { op = Op::Box; return; }
    if (hp >= 0)
    {
        owner.proc.pushUndo ("move point");
        if (! selected.count (hp)) selected = { hp };
        active = hp; op = Op::MovePoint; return;
    }
    if (const int hh = hitHandle (e.position); hh >= 0)
    {
        owner.proc.pushUndo ("bend segment");
        active = hh; handleStart = P[(size_t) hh].curve; op = Op::Handle; return;
    }
    selected.clear();
    if (owner.drawMode != Free)
    {
        owner.proc.pushUndo ("draw function");
        op = Op::Paint;
        owner.paintCell (toValue (e.position));
        lastCell = (int) std::floor (toValue (e.position).x * (float) owner.gridX());
        return;
    }
    // Free: click on empty space adds a breakpoint (and keeps dragging it)
    if ((int) P.size() >= kMaxPoints) return;
    owner.proc.pushUndo ("add point");
    auto v = toValue (e.position);
    if (owner.snap()) { v.x = std::round (v.x * (float) owner.gridX()) / (float) owner.gridX(); v.y = std::round (v.y * (float) owner.gridY()) / (float) owner.gridY(); }
    v.x = juce::jlimit (1.0e-4f, 1.0f - 1.0e-4f, v.x);
    const int sus = owner.sustainPoint();
    int at = 1; while (at < (int) P.size() && P[(size_t) at].x < v.x) ++at;
    P.insert (P.begin() + at, { v.x, v.y, 0.0f });
    if (sus >= at) owner.setSustain (sus + 1);
    selected = { at }; active = at; op = Op::MovePoint;
    owner.commit();
}

void MsegEditor::View::mouseDrag (const juce::MouseEvent& e)
{
    auto& P = owner.cur.pts;
    switch (op)
    {
        case Op::MovePoint:
        {
            if (active < 0 || active >= (int) P.size()) return;
            auto v = toValue (e.position);
            if (owner.snap()) { v.x = std::round (v.x * (float) owner.gridX()) / (float) owner.gridX(); v.y = std::round (v.y * (float) owner.gridY()) / (float) owner.gridY(); }
            const bool first = active == 0, last = active == (int) P.size() - 1;
            const float lo = first ? 0.0f : P[(size_t) active - 1].x, hi = last ? 1.0f : P[(size_t) active + 1].x;
            P[(size_t) active].x = first ? 0.0f : last ? 1.0f : juce::jlimit (lo, hi, v.x);
            P[(size_t) active].y = v.y;
            owner.commit();
            break;
        }
        case Op::Handle:
        {
            if (active < 0 || active + 1 >= (int) P.size()) return;
            const bool rising = P[(size_t) active + 1].y > P[(size_t) active].y;
            const float dy = (downPos.y - e.position.y) / 120.0f;         // drag up = bulge up
            P[(size_t) active].curve = juce::jlimit (-1.0f, 1.0f, handleStart + (rising ? -dy : dy));
            owner.commit();
            break;
        }
        case Op::Paint:
        {
            const auto v = toValue (e.position);
            const int cell = (int) std::floor (v.x * (float) owner.gridX());
            if (cell != lastCell || owner.drawMode == Steps) { owner.paintCell (v); lastCell = cell; }
            break;
        }
        case Op::Box:
        {
            boxEnd = e.position;
            const auto box = juce::Rectangle<float> (downPos, boxEnd);
            selected.clear();
            for (int i = 0; i < (int) P.size(); ++i) if (box.contains (toScreen (P[(size_t) i].x, P[(size_t) i].y))) selected.insert (i);
            repaint();
            break;
        }
        case Op::LoopStart:
        case Op::LoopEnd:
        {
            // loop markers snap to the neighbouring breakpoints
            float x = toValue (e.position).x, best = 1.0e9f;
            for (auto& q : P) if (std::abs (q.x - x) < best) { best = std::abs (q.x - x); }
            for (auto& q : P) if (std::abs (q.x - x) == best) { x = q.x; break; }
            owner.setParam (paramIndex (*owner.keep, op == Op::LoopStart ? "Loop Start" : "Loop End"), x);
            repaint();
            break;
        }
        default: break;
    }
}

void MsegEditor::View::mouseUp (const juce::MouseEvent&) { op = Op::None; active = -1; repaint(); }

void MsegEditor::View::mouseDoubleClick (const juce::MouseEvent& e)
{
    auto& P = owner.cur.pts;
    const int hp = hitPoint (e.position);
    if (hp > 0 && hp < (int) P.size() - 1) { selected = { hp }; owner.deleteSelected(); return; }
    if (const int hh = hitHandle (e.position); hh >= 0) { owner.proc.pushUndo ("straighten segment"); P[(size_t) hh].curve = 0.0f; owner.commit(); }
}

bool MsegEditor::View::keyPressed (const juce::KeyPress& k)
{
    if (k.isKeyCode (juce::KeyPress::deleteKey) || k.isKeyCode (juce::KeyPress::backspaceKey)) { owner.deleteSelected(); return true; }
    if (k == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)) { selected.clear(); for (int i = 0; i < (int) owner.cur.pts.size(); ++i) selected.insert (i); repaint(); return true; }
    return false;
}
} // namespace sgui
