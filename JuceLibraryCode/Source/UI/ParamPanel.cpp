// =============================================================================
//  Spectra Grid - parameter panel (see ParamPanel.h)
// =============================================================================
#include "ParamPanel.h"
#include "../Core/SGParamText.h"
#include "../Core/SGNodesExt.h"

namespace sgui
{
// v39: controls that open the parameter menu on right-click instead of dragging
namespace
{
struct MenuSlider : juce::Slider
{
    using juce::Slider::Slider;
    std::function<void()> onMenu;
    bool menuDown = false;
    void mouseDown (const juce::MouseEvent& e) override { menuDown = e.mods.isPopupMenu(); if (menuDown) { if (onMenu) onMenu(); return; } juce::Slider::mouseDown (e); }
    void mouseDrag (const juce::MouseEvent& e) override { if (! menuDown) juce::Slider::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override   { if (! menuDown) juce::Slider::mouseUp (e); menuDown = false; }
};
struct MenuCombo : juce::ComboBox
{
    std::function<void()> onMenu;
    void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (onMenu) onMenu(); return; } juce::ComboBox::mouseDown (e); }
};
// value clipboard shared by every editor (actual units + the parameter it came from)
struct ValueClip { bool has = false; float value = 0; std::string unit; bool choice = false; };
ValueClip& valueClip() { static ValueClip c; return c; }
}

bool ParamPanel::isLocked (int param) const
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* n = proc.patch.find (nodeId);
    return n != nullptr && n->isLocked (param);
}

void ParamPanel::setLocked (int param, bool on)
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return;
        auto& v = n->lockedParams;
        v.erase (std::remove (v.begin(), v.end(), param), v.end());
        if (on) v.push_back (param);
    }
    ++proc.patchVersion;
    content.repaint();
}

void ParamPanel::setValueFromMenu (int param, float v)
{
    auto n = node();
    if (n == nullptr || param < 0 || param >= n->numParams()) return;
    proc.pushUndo (undo + " - " + juce::String (n->spec.params[(size_t) param].name));
    n->setParam (param, v);
    ++proc.patchVersion;
    timerCallback();
    if (onChange) onChange (param);
}

void ParamPanel::showParamMenu (int param)
{
    auto n = node();
    if (n == nullptr || param < 0 || param >= n->numParams()) return;
    const auto ps = n->spec.params[(size_t) param];
    const bool locked = isLocked (param);
    auto& clip = valueClip();
    const bool canPaste = (clip.has && clip.choice == ps.isChoice())
                       || sg::parseParamText (ps, juce::SystemClipboard::getTextFromClipboard().toStdString()).has_value();
    juce::PopupMenu m;
    m.addSectionHeader (juce::String (ps.name) + "  =  " + formatParam (ps, n->p (param)));
    m.addItem (1, locked ? "Unlock" : "Lock (keep when loading presets / Random)", true, locked);
    m.addSeparator();
    m.addItem (2, "Copy value");
    m.addItem (3, "Paste value", canPaste);
    m.addItem (4, "Type value...");
    m.addItem (5, "Reset to default", n->p (param) != ps.defV);
    m.addSeparator();
    m.addItem (6, "Lock all");
    m.addItem (7, "Unlock all");
    juce::Component::SafePointer<ParamPanel> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, param, ps] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto nn = safe->node();
        if (nn == nullptr || param >= nn->numParams()) return;
        auto& c = valueClip();
        if (r == 1) safe->setLocked (param, ! safe->isLocked (param));
        else if (r == 2)
        {
            c.has = true; c.value = nn->p (param); c.unit = ps.unit; c.choice = ps.isChoice();
            juce::SystemClipboard::copyTextToClipboard (ps.isChoice() ? formatParam (ps, c.value) : juce::String (sg::shortFloat (c.value)) + (ps.unrestricted || ps.unit.empty() || ps.unit == "pitchHz" ? "" : " " + juce::String (ps.unit)));
        }
        else if (r == 3)
        {
            // the system clipboard wins when it holds something else than what we copied (typed in another app)
            const auto txt = juce::SystemClipboard::getTextFromClipboard().toStdString();
            std::optional<float> v;
            if (c.has && c.choice == ps.isChoice() && (c.unit == ps.unit || ! ps.isChoice()))
            {
                const auto ours = ps.isChoice() ? formatParam (ps, c.value).toStdString() : sg::shortFloat (c.value) + (ps.unrestricted || ps.unit.empty() || ps.unit == "pitchHz" ? "" : " " + ps.unit);
                if (txt.empty() || txt == ours || c.unit == ps.unit) v = ps.unrestricted ? c.value : std::clamp (c.value, std::min (ps.minV, ps.maxV), std::max (ps.minV, ps.maxV));
            }
            if (! v) v = sg::parseParamText (ps, txt);
            if (v) safe->setValueFromMenu (param, *v);
        }
        else if (r == 4)
        {
            askText (safe.getComponent(), juce::String (ps.name), ps.unrestricted ? "Value must be a number only:" : "Value (units like Hz, kHz, ms, s, dB, % work):", ps.unrestricted ? juce::String (sg::shortFloat (nn->p (param))) : formatParam (ps, nn->p (param)),
                     [safe, param, ps] (const juce::String& t)
            {
                if (safe == nullptr) return;
                if (auto v = sg::parseParamText (ps, t.toStdString())) safe->setValueFromMenu (param, *v);
                else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, juce::String (ps.name), "\"" + t + "\" is not a value for this control.");
            }, false);
        }
        else if (r == 5) safe->setValueFromMenu (param, ps.defV);
        else if (r == 6 || r == 7)
        {
            {
                const juce::ScopedLock sl (safe->proc.patchLock);
                if (auto* pn = safe->proc.patch.find (safe->nodeId))
                {
                    pn->lockedParams.clear();
                    if (r == 6) for (auto& ctl : safe->controls) pn->lockedParams.push_back (ctl->param);
                }
            }
            ++safe->proc.patchVersion;
            safe->content.repaint();
        }
    });
}
ParamPanel::ParamPanel (SpectraGridProcessor& p) : proc (p)
{
    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    viewport.setScrollBarThickness (14);
    viewport.setSingleStepSizes (0, 42);
    auto& bar = viewport.getVerticalScrollBar();
    bar.setName ("Scroll module controls");
    bar.setColour (juce::ScrollBar::thumbColourId, col::textDim);
    bar.setColour (juce::ScrollBar::trackColourId, col::panel2);
    startTimerHz (15);
}
ParamPanel::~ParamPanel() = default;

std::shared_ptr<sg::Node> ParamPanel::node() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}

void ParamPanel::clear()
{
    controls.clear(); groups.clear(); groupAreas.clear(); nodeId = -1;
    resized();
}

juce::Slider* ParamPanel::sliderFor (int p) const { for (auto& c : controls) if (c->param == p) return c->slider.get(); return nullptr; }
juce::ComboBox* ParamPanel::comboFor (int p) const { for (auto& c : controls) if (c->param == p) return c->combo.get(); return nullptr; }

void ParamPanel::setNode (int id, std::vector<Group> gs, const juce::String& undoName, int excludedParam)
{
    controls.clear();
    if (nodeId != id) viewport.setViewPosition (0, 0);
    nodeId = id; undo = undoName;
    auto n = node();
    if (n == nullptr) { clear(); return; }
    const int np = n->numParams();
    // drop indices that do not exist, collect the rest into "More"
    std::vector<bool> used ((size_t) np, false);
    if (excludedParam >= 0 && excludedParam < np) used[(size_t) excludedParam] = true;
    for (auto& g : gs)
    {
        std::vector<int> ok;
        for (int p : g.params) if (p >= 0 && p < np && ! used[(size_t) p]) { ok.push_back (p); used[(size_t) p] = true; }
        g.params = ok;
    }
    // a group named "__hidden__" removes its parameters from the panel (they keep their values and stay automatable)
    gs.erase (std::remove_if (gs.begin(), gs.end(), [] (const Group& g) { return g.title == "__hidden__"; }), gs.end());
        Group more { gs.empty() ? "Parameters" : "More", {}, juce::Colour (0xff8395a7) };
    for (int p = 0; p < np; ++p) if (! used[(size_t) p]) more.params.push_back (p);
    if (! more.params.empty()) gs.push_back (more);
    gs.erase (std::remove_if (gs.begin(), gs.end(), [] (const Group& g) { return g.params.empty(); }), gs.end());
    groups = gs;
    for (int gi = 0; gi < (int) groups.size(); ++gi)
        for (int p : groups[(size_t) gi].params)
        {
            auto c = std::make_unique<Control>();
            c->param = p; c->group = gi;
            const auto& ps = n->spec.params[(size_t) p];
            c->name = juce::String (ps.shown());
            auto* cc = c.get();
            if (ps.isChoice())
            {
                auto mc = std::make_unique<MenuCombo>();
                mc->onMenu = [this, cc] { showParamMenu (cc->param); };
                c->combo = std::move (mc);
                for (int k = 0; k < (int) ps.choices.size(); ++k) c->combo->addItem (ps.choices[(size_t) k], k + 1);
                c->combo->setSelectedId ((int) std::lround (n->p (p)) + 1, juce::dontSendNotification);
                c->combo->setTooltip (c->name);
                c->combo->onChange = [this, cc]
                {
                    if (auto nn = node())
                    {
                        const float v = (float) (cc->combo->getSelectedId() - 1);
                        if (std::abs (nn->p (cc->param) - v) < 0.5f) return;
                        proc.pushUndo (undo);
                        nn->setParam (cc->param, v);
                        ++proc.patchVersion;
                        if (onChange) onChange (cc->param);
                    }
                };
                content.addAndMakeVisible (*c->combo);
            }
            else
            {
                auto ms = std::make_unique<MenuSlider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
                ms->onMenu = [this, cc] { showParamMenu (cc->param); };
                c->slider = std::move (ms);
                auto& s = *c->slider;
                s.setRange (0.0, 1.0, 0.0);
                s.setDoubleClickReturnValue (true, (double) ps.toNorm (ps.defV));
                s.setTextBoxStyle (juce::Slider::TextBoxBelow, true, cellW - 6, 14);
                s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
                s.setColour (juce::Slider::rotarySliderFillColourId, groups[(size_t) gi].colour);
                auto psCopy = ps;
                using SF = sg::SpectralFilterNode;
                if (n->spec.id == "spectral_filter" && (p == SF::pCutoff || p == SF::pRezFreq))
                {
                    const std::weak_ptr<sg::Node> weak = n;
                    s.textFromValueFunction = [psCopy, p, weak] (double v)
                    {
                        if (const auto current = weak.lock(); current
                            && current->pi (p == SF::pCutoff ? SF::pMode : SF::pRezMode) == (p == SF::pCutoff ? 7 : 3))
                            return juce::String (juce::roundToInt (v * 100.0)) + "%";
                        return formatParam (psCopy, psCopy.fromNorm (float (v)));
                    };
                }
                else s.textFromValueFunction = [psCopy] (double v) { return formatParam (psCopy, psCopy.fromNorm ((float) v)); };
                s.setValue ((double) ps.toNorm (n->p (p)), juce::dontSendNotification);
                if (auto it = displays.find (p); it != displays.end())
                {
                    // derived display: the knob position is linear in display units
                    const auto d = it->second;
                    c->name = d.name;
                    s.textFromValueFunction = [d] (double v) { return juce::String (d.lo + v * (d.hi - d.lo), d.decimals) + d.suffix; };
                    // double-click: the parameter's default shown in display units (BPM knob: the detected tempo)
                    s.setDoubleClickReturnValue (true, juce::jlimit (0.0, 1.0, (d.fromParam (ps.defV) - d.lo) / (d.hi - d.lo)));
                    s.setValue (juce::jlimit (0.0, 1.0, (d.fromParam (n->p (p)) - d.lo) / (d.hi - d.lo)), juce::dontSendNotification);
                }
                s.updateText();
                s.setTooltip (c->name + "  (double-click: default, right-click: lock / copy / paste / type value)");
                s.onDragStart = [this, cc] { cc->dragging = true; proc.pushUndo (undo + " - " + cc->name); };
                s.onDragEnd = [cc] { cc->dragging = false; };
                s.onValueChange = [this, cc]
                {
                    if (auto nn = node())
                    {
                        const auto& p2 = nn->spec.params[(size_t) cc->param];
                        if (! cc->dragging) proc.pushUndo (undo + " - " + cc->name);
                        if (auto it = displays.find (cc->param); it != displays.end())
                        {
                            const auto& d = it->second;
                            const double shown = d.lo + cc->slider->getValue() * (d.hi - d.lo);
                            nn->setParam (cc->param, juce::jlimit (p2.minV, p2.maxV, (float) d.toParam (shown)));
                        }
                        else
                            nn->setParam (cc->param, p2.fromNorm ((float) cc->slider->getValue()));
                        if (onChange) onChange (cc->param);
                    }
                };
                content.addAndMakeVisible (s);
            }
            controls.push_back (std::move (c));
        }
    resized();
    repaint();
}

void ParamPanel::timerCallback()
{
    if (! isShowing() || nodeId < 0) return;
    auto n = node();
    if (n == nullptr) return;
    // follow changes made elsewhere (grid knobs, undo, automation)
    for (auto& c : controls)
    {
        const float v = n->p (c->param);
        if (c->slider && ! c->dragging)
        {
            double nv = (double) n->spec.params[(size_t) c->param].toNorm (v);
            if (auto it = displays.find (c->param); it != displays.end())
            {
                const auto& d = it->second;
                nv = juce::jlimit (0.0, 1.0, (d.fromParam (v) - d.lo) / (d.hi - d.lo));
                const float defV = n->spec.params[(size_t) c->param].defV;
                c->slider->setDoubleClickReturnValue (true, juce::jlimit (0.0, 1.0, (d.fromParam (defV) - d.lo) / (d.hi - d.lo)));
                c->slider->updateText();                          // the derived value can change with live state (BPM)
            }
            if (std::abs (c->slider->getValue() - nv) > 1.0e-4) c->slider->setValue (nv, juce::dontSendNotification);
            else if (n->spec.id == "spectral_filter" && (c->param == sg::SpectralFilterNode::pCutoff
                || c->param == sg::SpectralFilterNode::pRezFreq)) c->slider->updateText();
        }
        if (c->combo && c->combo->getSelectedId() != (int) std::lround (v) + 1 && ! c->combo->isPopupActive())
            c->combo->setSelectedId ((int) std::lround (v) + 1, juce::dontSendNotification);
    }
}

int ParamPanel::columnCount (int width) const noexcept
{
    const int fit = juce::jmax (1, (width - 12) / cellW);
    return columns > 0 ? std::min (columns, fit) : fit;
}

int ParamPanel::idealHeight (int width) const { return layoutHeight (width, cellH); }

// v66: one plan for both the height estimate and the layout. Besides the flow layout (sections side by side, wrap to
// the next shelf) it tries one balanced shelf where every section uses more rows and fewer columns; the shorter of
// the two wins, so a section that would wrap alone no longer leaves a wide, mostly empty shelf.
void ParamPanel::planLayout (int width, std::vector<int>& cols, std::vector<int>& shelfOf, std::vector<int>& shelfRows) const
{
    const int maxCols = columnCount (width);
    const int G = (int) groups.size();
    std::vector<int> count ((size_t) G, 0);
    for (auto& c : controls) if (c->group >= 0 && c->group < G) ++count[(size_t) c->group];
    // flow
    std::vector<int> fc ((size_t) G), fs ((size_t) G); std::vector<int> fr;
    int x = 0;
    for (int gi = 0; gi < G; ++gi)
    {
        const int n = count[(size_t) gi];
        fc[(size_t) gi] = juce::jlimit (1, maxCols, n);
        const int rows = (n + fc[(size_t) gi] - 1) / fc[(size_t) gi], w = fc[(size_t) gi] * cellW + 12;
        if (fr.empty() || (x > 0 && x + w > width)) { fr.push_back (0); x = 0; }
        fs[(size_t) gi] = (int) fr.size() - 1;
        fr.back() = juce::jmax (fr.back(), rows);
        x += w + 8;
    }
    int flowRows = 0; for (int r : fr) flowRows += r;
    const int flowCost = flowRows * cellH + (int) fr.size() * 34;
    // one balanced shelf
    for (int r = 1; r <= 6 && G > 1; ++r)
    {
        int w = 0, rowsMax = 1;
        std::vector<int> bc ((size_t) G);
        for (int gi = 0; gi < G; ++gi)
        {
            const int n = count[(size_t) gi];
            bc[(size_t) gi] = juce::jlimit (1, maxCols, (n + r - 1) / r);
            rowsMax = juce::jmax (rowsMax, (n + bc[(size_t) gi] - 1) / bc[(size_t) gi]);
            w += bc[(size_t) gi] * cellW + 12 + 8;
        }
        if (w - 8 > width) continue;
        if (rowsMax * cellH + 34 < flowCost)
        {
            cols = bc; shelfOf.assign ((size_t) G, 0); shelfRows = { rowsMax };
            return;
        }
        break;
    }
    cols = fc; shelfOf = fs; shelfRows = fr;
}

int ParamPanel::layoutHeight (int width, int rowHeight) const
{
    std::vector<int> cols, shelfOf, shelfRows;
    planLayout (width, cols, shelfOf, shelfRows);
    int h = 0; for (int n : shelfRows) h += 22 + n * rowHeight + 6 + 6;
    return h;
}

void ParamPanel::resized()
{
    groupAreas.clear();
    const int previousY = viewport.getViewPositionY();
    viewport.setBounds (getLocalBounds());
    constexpr int minimumRowHeight = 62;
    const bool overflow = layoutHeight (getWidth(), minimumRowHeight) > getHeight();
    const int width = juce::jmax (0, getWidth() - (overflow ? viewport.getScrollBarThickness() : 0));
    auto r = juce::Rectangle<int> (0, 0, width, getHeight());
    const int maxCols = columnCount (width);
    // flow layout or one balanced shelf (planLayout): sections sit side by side on a shelf while they fit the width
    struct G { int count = 0, cols = 1, rows = 1, w = 0, shelf = 0; };
    std::vector<G> gs (groups.size());
    std::vector<int> shelfRows, pCols, pShelf;
    planLayout (r.getWidth(), pCols, pShelf, shelfRows);
    (void) maxCols;
    for (int gi = 0; gi < (int) groups.size(); ++gi)
    {
        auto& g = gs[(size_t) gi];
        for (auto& c : controls) if (c->group == gi) ++g.count;
        g.cols = pCols[(size_t) gi];
        g.rows = (g.count + g.cols - 1) / g.cols;
        g.w = g.cols * cellW + 12;
        g.shelf = pShelf[(size_t) gi];
    }
    // compact the knobs (down to 62 px rows) when all shelves would not fit the height
    int rowsTotal = 0; for (int n : shelfRows) rowsTotal += n;
    const int fixed = (int) shelfRows.size() * (22 + 6 + 6);
    const int rowH = rowsTotal > 0 ? juce::jlimit (minimumRowHeight, cellH, (r.getHeight() - fixed) / rowsTotal) : cellH;
    content.setSize (width, fixed + rowsTotal * rowH);
    std::vector<int> shelfY (shelfRows.size(), 0);
    for (size_t k = 1; k < shelfRows.size(); ++k) shelfY[k] = shelfY[k - 1] + 22 + shelfRows[k - 1] * rowH + 6 + 6;
    std::vector<int> shelfX (shelfRows.size(), 0);
    for (int gi = 0; gi < (int) groups.size(); ++gi)
    {
        const auto& g = gs[(size_t) gi];
        const bool lastOnShelf = gi + 1 >= (int) groups.size() || gs[(size_t) gi + 1].shelf != g.shelf;
        // v66: the free width of a shelf is shared by its sections (it used to go to the last one only, a wide empty box)
        int used = 0, members = 0;
        for (const auto& o : gs) if (o.shelf == g.shelf) { used += o.w + 8; ++members; }
        const int extra = undo == "Multiband Dynamics" ? 0 : juce::jmax (0, r.getWidth() - (used - 8)) / juce::jmax (1, members);
        const int gx = shelfX[(size_t) g.shelf];
        const int w = undo == "Multiband Dynamics" ? std::min(g.w, std::max(1, r.getWidth() - gx)) : (lastOnShelf ? r.getWidth() - gx : g.w + extra);
        juce::Rectangle<int> ga (r.getX() + gx, r.getY() + shelfY[(size_t) g.shelf], w, 22 + shelfRows[(size_t) g.shelf] * rowH + 6);
        shelfX[(size_t) g.shelf] += g.w + extra + 8;
        groupAreas.push_back (ga);
        auto body = ga.withTrimmedTop (22).reduced (6, 0);
        body = body.withWidth (juce::jmin (body.getWidth(), g.cols * cellW));
        int k = 0;
        for (auto& c : controls)
        {
            if (c->group != gi) continue;
            auto cell = juce::Rectangle<int> (body.getX() + (k % g.cols) * cellW, body.getY() + (k / g.cols) * rowH, cellW, rowH).reduced (2, 0);
            c->labelArea = cell.removeFromTop (14);
            if (c->combo) c->combo->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 24).translated (0, -12));
            if (c->slider)
            {
                c->slider->setScrollWheelEnabled (! overflow);
                c->slider->setBounds (cell);
            }
            ++k;
        }
    }
    viewport.setViewPosition (0, overflow ? previousY : 0);
    content.repaint();
}

void ParamPanel::paintContent (juce::Graphics& g)
{
    if (undo == "Pro EQ") { g.setColour(col::panel); g.fillRoundedRectangle(content.getLocalBounds().toFloat(), 8.0f); }
    for (int gi = 0; gi < (int) groups.size() && gi < (int) groupAreas.size(); ++gi)
    {
        const auto heading = groupAreas[(size_t) gi].toFloat().reduced (6.0f, 0.0f).withHeight (22.0f);
        const auto& group = groups[(size_t) gi];
        drawSectionHeading (g, heading, group.title, col::text, group.colour.withAlpha (0.36f));
    }
    g.setFont (uiFont (10.0f));
    std::vector<int> locks;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (nodeId)) locks = n->lockedParams;
    }
    for (auto& c : controls)
    {
        const bool lk = std::find (locks.begin(), locks.end(), c->param) != locks.end();
        g.setColour (lk ? col::warn : col::textDim);
        g.drawText (c->name, c->labelArea, juce::Justification::centred, true);
        if (lk)                                                 // v39: small padlock before the name
        {
            const float tw = (float) juce::jmin (c->labelArea.getWidth(), juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), c->name));
            const float x = (float) c->labelArea.getCentreX() - tw * 0.5f - 10.0f, y = (float) c->labelArea.getCentreY();
            g.drawRoundedRectangle (x + 1.5f, y - 4.0f, 5.0f, 5.0f, 2.5f, 1.2f);
            g.fillRoundedRectangle (x, y - 1.0f, 8.0f, 6.0f, 1.2f);
        }
    }
}
} // namespace sgui
