// =============================================================================
//  Spectra Grid - theme / look and feel
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGNode.h"

namespace sgui
{
namespace col
{
    // 2026 palette: deep graphite with a faint blue cast, one vivid mint accent, warm secondary
    const juce::Colour bg        { 0xff0a0c11 };
    const juce::Colour panel     { 0xff11141b };
    const juce::Colour panel2    { 0xff181c25 };
    const juce::Colour outline   { 0xff252a35 };
    const juce::Colour grid      { 0xff1a1e27 };
    const juce::Colour gridMajor { 0xff262b37 };
    const juce::Colour node      { 0xff161a22 };
    const juce::Colour nodeHi    { 0xff1d222c };
    const juce::Colour text      { 0xffe9edf3 };
    const juce::Colour textDim   { 0xffb9c3d0 };   // brighter secondary text (readability)
    const juce::Colour accent    { 0xff5ee8d2 };
    const juce::Colour accent2   { 0xffff9a5c };
    const juce::Colour warn      { 0xffffc14d };
    const juce::Colour error     { 0xffff5d6e };
    const juce::Colour select    { 0xff8fd9ff };
    // extra tokens used by the look and feel
    const juce::Colour surfaceHi { 0xff20252f };     // raised control face (top of the gradient)
    const juce::Colour surfaceLo { 0xff151920 };     // raised control face (bottom)
    const juce::Colour hairline  { 0x14ffffff };     // 1 px top highlight on raised surfaces
    const juce::Colour violet    { 0xff9a8cff };
}

namespace metrics
{
    constexpr float radius      = 7.0f;   // controls
    constexpr float radiusLarge = 10.0f;  // panels, popups, nodes
}

inline juce::Colour categoryColour (sg::Category c)
{
    static const juce::uint32 cols[] = {
        0xff8a96a3, 0xfff2c14e, 0xffb48ead, 0xffff6b6b, 0xffff9f43, 0xff48dbfb, 0xfffeca57, 0xff1dd1a1,
        0xff54a0ff, 0xffee5253, 0xff9c88ff, 0xffc8d6e5, 0xff8395a7, 0xff10ac84, 0xffa4b0be, 0xffe056fd, 0xff26c6da, 0xff39cdb9 };
    return juce::Colour (cols[juce::jlimit (0, 17, (int) c)]);
}

inline juce::Colour signalColour (sg::SigType t)
{
    switch (t)
    {
        case sg::SigType::Audio: return juce::Colour (0xff5ee8d2);
        case sg::SigType::Pitch: return juce::Colour (0xfff6c177);
        case sg::SigType::Gate:  return juce::Colour (0xffff6b81);
        case sg::SigType::Mod:   return juce::Colour (0xff74b9ff);
        case sg::SigType::Phase: return juce::Colour (0xffc39bd3);
    }
    return juce::Colours::white;
}

// selected list row: rounded pill with an accent bar on the left (2026 list style)
inline void drawRowHighlight (juce::Graphics& g, int w, int h, juce::Colour c)
{
    auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (3.0f, 1.0f);
    g.setColour (c); g.fillRoundedRectangle (r, 5.0f);
    g.setColour (c.withAlpha (1.0f)); g.fillRoundedRectangle (r.withWidth (2.5f).reduced (0.0f, juce::jmin (5.0f, r.getHeight() * 0.25f)), 1.2f);
}

inline void drawBrowserSelection (juce::Graphics& g, juce::Rectangle<int> row, juce::Colour colour)
{
    g.setColour (colour.withAlpha (0.22f));
    g.fillRoundedRectangle (row.toFloat().reduced (3.0f, 1.0f), 5.0f);
}

inline void drawBrowserSelection (juce::Graphics& g, int w, int h, juce::Colour colour)
{
    drawBrowserSelection (g, juce::Rectangle<int> (w, h), colour);
}

// v35: text zoom (Ctrl + mouse wheel) - a panel sets its scale while it paints; uiFont / monoFont follow it (default 1)
inline float& textScaleRef() noexcept { static float s = 1.0f; return s; }
struct ScopedTextScale
{
    float prev;
    explicit ScopedTextScale (float s) noexcept : prev (textScaleRef()) { textScaleRef() = s; }
    ~ScopedTextScale() { textScaleRef() = prev; }
};
inline float zoomStep (float scale, float wheelDelta) noexcept { return juce::jlimit (0.75f, 2.0f, scale * (wheelDelta > 0.0f ? 1.1f : 1.0f / 1.1f)); }
inline float wheelOf (const juce::MouseWheelDetails& d) noexcept { return std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX; }

inline juce::Font uiFont (float h, bool bold = false)
{
    juce::ignoreUnused (bold);
    return juce::Font (juce::FontOptions (h * textScaleRef(), juce::Font::bold));
}
inline juce::Font monoFont (float h)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), h * textScaleRef(), juce::Font::plain));
}

inline void drawSectionHeading (juce::Graphics& g, juce::Rectangle<float> area,
                                const juce::String& title, juce::Colour ink, juce::Colour rule)
{
    const auto font = uiFont (11.5f, true);
    g.setFont (font);
    const float titleWidth = juce::jmin (area.getWidth(), juce::GlyphArrangement::getStringWidth (font, title) + 2.0f);
    const auto label = area.removeFromLeft (titleWidth);
    g.setColour (ink);
    g.drawText (title, label, juce::Justification::centredLeft, true);
    if (area.getWidth() > 10.0f)
    {
        g.setColour (rule);
        g.drawHorizontalLine (juce::roundToInt (area.getCentreY()), area.getX() + 8.0f, area.getRight());
    }
}

inline void drawRotaryControl (juce::Graphics& g, juce::Rectangle<float> area,
                               float position, float zero, float first, float last,
                               juce::Colour accent, bool active, bool enabled = true)
{
    const float radius = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f;
    if (radius < 3.0f) return;
    const auto centre = area.getCentre();
    const float angle = juce::jmap (juce::jlimit (0.0f, 1.0f, position), first, last);
    const float origin = juce::jmap (juce::jlimit (0.0f, 1.0f, zero), first, last);
    const float weight = juce::jlimit (1.0f, 2.1f, radius * 0.08f);
    const float trackRadius = radius - weight;
    const float opacity = enabled ? 1.0f : 0.36f;
    const auto at = [&] (float distance, float a)
    {
        return juce::Point<float> { centre.x + std::sin (a) * distance, centre.y - std::cos (a) * distance };
    };
    const auto stroke = [&] (float from, float to, juce::Colour colour)
    {
        juce::Path arc;
        arc.addCentredArc (centre.x, centre.y, trackRadius, trackRadius, 0.0f, from, to, true);
        g.setColour (colour.withMultipliedAlpha (opacity));
        g.strokePath (arc, juce::PathStrokeType (weight, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    stroke (first, last, col::textDim.withAlpha (0.28f));
    if (std::abs (angle - origin) > 0.001f)
        stroke (juce::jmin (origin, angle), juce::jmax (origin, angle), accent);

    const auto cap = juce::Rectangle<float> (radius * 1.36f, radius * 1.36f).withCentre (centre);
    g.setColour ((active ? col::surfaceHi.brighter (0.12f) : col::surfaceHi).withMultipliedAlpha (opacity));
    g.fillEllipse (cap);
    g.setColour (col::textDim.withAlpha ((active ? 0.58f : 0.30f) * opacity));
    g.drawEllipse (cap, 1.0f);
    g.setColour (col::text.withMultipliedAlpha (opacity));
    g.drawLine (juce::Line<float> (at (radius * 0.27f, angle), at (radius * 0.61f, angle)),
                juce::jlimit (1.2f, 2.6f, radius * 0.11f));
}

// v41: audition buttons - a click plays the note for 2 s, holding longer plays until the button is released
constexpr juce::uint32 kAuditionMs = 2000;
inline juce::uint32& auditionStartMs (const void* button) { static std::map<const void*, juce::uint32> m; return m[button]; }
inline bool auditionMayStop (const void* button) { return juce::Time::getMillisecondCounter() - auditionStartMs (button) >= kAuditionMs; }

// v38: ask for a name (rename / new category); 'done' gets a file-system-safe, non-empty name
inline void askText (juce::Component* parent, const juce::String& title, const juce::String& prompt, const juce::String& initial,
                     std::function<void (const juce::String&)> done, bool asFileName = true)
{
    auto* w = new juce::AlertWindow (title, prompt, juce::MessageBoxIconType::NoIcon, parent);
    w->addTextEditor ("name", initial, "Name");
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([w, done, asFileName] (int r)
    {
        const auto raw = w->getTextEditorContents ("name").trim();
        const auto nm = asFileName ? juce::File::createLegalFileName (raw) : raw;
        if (r == 1 && nm.isNotEmpty() && done) done (nm);
    }), true);
}
// rename a file in place (same folder, same extension); false if the name is taken
inline bool renameFile (const juce::File& f, const juce::String& newName, juce::File* result = nullptr)
{
    const auto target = f.getSiblingFile (newName + f.getFileExtension());
    if (target == f) { if (result) *result = f; return true; }
    if (target.exists() || ! f.moveFileTo (target)) return false;
    if (result) *result = target;
    return true;
}

// Windows-style rubber-band selection shared by the browser lists: started on the empty background (left or right
// button) or by a right-button drag that begins on a row; Ctrl / Shift add to the existing selection.
struct BrowserMarquee
{
    virtual ~BrowserMarquee() = default;
    virtual void beginMarquee (juce::Point<int> listPos, bool additive) = 0;
    virtual void dragMarquee (juce::Point<int> listPos) = 0;
    virtual void endMarquee() = 0;
};
// Own row mouse dispatch: JUCE's default row changes selection before the
// model callback, which makes a second Ctrl toggle incorrect.
class BrowserSelectionRow final : public juce::Component
{
public:
    BrowserSelectionRow (juce::ListBox& owner, juce::ListBoxModel& model, int& anchorRef)
        : list (owner), source (model), anchor (anchorRef) { setInterceptsMouseClicks (true, false); setViewportIgnoreDragFlag (true); }
    std::function<bool(int)> selectable;
    void update (int index, bool selected) { row = index; active = selected; repaint(); }
    void paint (juce::Graphics& g) override
    { source.paintListBoxItem (row, g, getWidth(), getHeight(), active); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragged = false; pendingSingle = false; rightMarquee = false;
        if (! juce::isPositiveAndBelow (row, source.getNumRows())) return;
        if (selectable && !selectable (row)) return;
        list.grabKeyboardFocus();
        const bool ctrl = e.mods.isCtrlDown() || e.mods.isCommandDown();
        if (e.mods.isShiftDown())
        {
            if (! juce::isPositiveAndBelow (anchor, source.getNumRows())) anchor = row;
            juce::SparseSet<int> selected;
            if (ctrl) selected = list.getSelectedRows();
            for (int i = juce::jmin (anchor, row); i <= juce::jmax (anchor, row); ++i)
                if (!selectable || selectable (i)) selected.addRange ({ i, i + 1 });
            list.setSelectedRows (selected);
        }
        else if (ctrl)
        {
            auto selected = list.getSelectedRows();
            if (selected.contains (row)) selected.removeRange ({ row, row + 1 });
            else selected.addRange ({ row, row + 1 });
            list.setSelectedRows (selected); anchor = row;
        }
        else
        {
            if (!list.isRowSelected (row)) list.selectRow (row, false, true);
            else if (!e.mods.isPopupMenu()) pendingSingle = true;
            anchor = row;
        }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (rightMarquee) { rightMarquee = false; if (auto* m = dynamic_cast<BrowserMarquee*> (&list)) m->endMarquee(); return; }   // no menu after a band selection
        if (!juce::isPositiveAndBelow (row, source.getNumRows())) return;
        if (pendingSingle && !dragged && e.mouseWasClicked()) list.selectRow (row, false, true);
        if (! dragged && e.mouseWasClicked() && ! e.mods.isShiftDown() && ! e.mods.isCtrlDown() && ! e.mods.isCommandDown())
            source.listBoxItemClicked (row, e);
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() && ! e.mods.isShiftDown() && ! e.mods.isCtrlDown() && ! e.mods.isCommandDown())
            source.listBoxItemDoubleClicked (row, e);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        // right-button drag from a row: rubber-band selection (a right click without a drag still opens the menu)
        if (e.mods.isRightButtonDown())
            if (auto* m = dynamic_cast<BrowserMarquee*> (&list))
            {
                const auto p = list.getLocalPoint (this, e.getPosition());
                if (! rightMarquee && e.getDistanceFromDragStart() > 4)
                { rightMarquee = true; m->beginMarquee (list.getLocalPoint (this, e.getMouseDownPosition()), e.mods.isCtrlDown() || e.mods.isCommandDown() || e.mods.isShiftDown()); }
                if (rightMarquee) m->dragMarquee (p);
                return;
            }
        if (dragged || ! e.mouseWasDraggedSinceMouseDown() || ! e.mods.isLeftButtonDown()) return;
        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
        {
            auto description = source.getDragSourceDescription (list.getSelectedRows());
            if (! description.isVoid() && ! description.toString().isEmpty())
            { dragged = true; container->startDragging (description, this); }
        }
    }
private:
    juce::ListBox& list;
    juce::ListBoxModel& source;
    int& anchor;
    int row = -1;
    bool active = false, dragged = false, pendingSingle = false, rightMarquee = false;
};
inline juce::Component* browserSelectionRow (juce::ListBox& list, juce::ListBoxModel& model,
                                             int& anchor, int row, bool selected, juce::Component* old,
                                             std::function<bool(int)> selectable = {})
{
    auto* component = dynamic_cast<BrowserSelectionRow*> (old);
    if (component == nullptr) { delete old; component = new BrowserSelectionRow (list, model, anchor); }
    component->selectable = std::move (selectable);
    component->update (row, selected);
    return component;
}

// Shared background marquee for browsers. Row drags remain module drags.
struct WindowsBrowserList : juce::ListBox, BrowserMarquee
{
    using juce::ListBox::ListBox;
    std::function<bool(int)> selectable;
    bool enableMarquee = false;
    void beginMarquee (juce::Point<int> p, bool additive) override
    {
        grabKeyboardFocus();
        marquee = true; start = p; area = {};
        base.clear();
        if (additive) base = getSelectedRows();
        setSelectedRows (base); repaint();
    }
    void dragMarquee (juce::Point<int> p) override
    {
        if (! marquee) return;
        area = juce::Rectangle<int> (start, p);
        auto rows = base;
        if (auto* listModel = getListBoxModel())
            for (int i = 0; i < listModel->getNumRows(); ++i)
                if ((!selectable || selectable (i)) && area.intersects (getRowPosition (i, true)))
                    rows.addRange ({ i, i + 1 });
        setSelectedRows (rows); repaint();
    }
    void endMarquee() override { marquee = false; area = {}; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (!enableMarquee || ! (e.mods.isLeftButtonDown() || e.mods.isRightButtonDown()) || getRowContainingPosition (e.x, e.y) >= 0)
        { juce::ListBox::mouseDown (e); return; }
        beginMarquee (e.getPosition(), e.mods.isCtrlDown() || e.mods.isCommandDown() || e.mods.isShiftDown());
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (!marquee) { juce::ListBox::mouseDrag (e); return; }
        dragMarquee (e.getPosition());
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (!marquee) { juce::ListBox::mouseUp (e); return; }
        endMarquee();
    }
    void paintOverChildren (juce::Graphics& g) override
    {
        juce::ListBox::paintOverChildren (g);
        if (marquee && !area.isEmpty()) { g.setColour (col::accent.withAlpha (0.15f)); g.fillRect (area); g.setColour (col::accent); g.drawRect (area); }
    }
private:
    bool marquee = false;
    juce::Point<int> start;
    juce::Rectangle<int> area;
    juce::SparseSet<int> base;
};

// a ListBox that turns Ctrl / Cmd + wheel into text zoom instead of scrolling (same as the module browser)
struct ZoomListBox : WindowsBrowserList
{
    std::function<void (float)> onZoomWheel;
    using WindowsBrowserList::WindowsBrowserList;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && wheelOf (d) != 0.0f) { if (onZoomWheel) onZoomWheel (wheelOf (d)); return; }
        juce::ListBox::mouseWheelMove (e, d);
    }
};

// JUCE's String (double, 0) means "full precision", so round explicitly
inline juce::String fmt (double v, int decimals)
{
    if (decimals <= 0) return juce::String (juce::roundToInt (v));
    return juce::String (v, decimals);
}

inline juce::String formatParam (const sg::ParamSpec& ps, float v)
{
    if (ps.isChoice()) return juce::String (ps.choices[(size_t) juce::jlimit (0, (int) ps.choices.size() - 1, (int) std::lround (v))]);
    if (ps.unit == "pitchHz")
    {
        const float hz = sg::pitchToFreq (v);
        return hz >= 1000.0f ? fmt (hz / 1000.0f, 2) + " kHz" : fmt (hz, hz < 100 ? 1 : 0) + " Hz";
    }
    if (ps.isInt) return juce::String ((int) std::lround (v)) + (ps.unit.empty() ? "" : " " + juce::String (ps.unit));
    if (ps.unit == "Hz" && v >= 1000.0f) return fmt (v / 1000.0f, 2) + " kHz";
    if (ps.unit == "ms" && v >= 1000.0f) return fmt (v / 1000.0f, 2) + " s";
    const float a = std::abs (v);
    const int dec = a >= 100 ? 0 : (a >= 10 ? 1 : 2);
    return fmt (v, dec) + (ps.unit.empty() ? "" : " " + juce::String (ps.unit));
}

// =============================================================================
//  SGLookAndFeel - the 2026 design system. Every stock JUCE widget is redrawn:
//  soft gradients, hairline highlights, focus/hover glows, pill toggles,
//  rounded popups with shadow, thin overlay scrollbars, ring knobs.
// =============================================================================
class SGLookAndFeel : public juce::LookAndFeel_V4
{
public:
    SGLookAndFeel()
    {
       #if JUCE_WINDOWS
        setDefaultSansSerifTypefaceName ("Segoe UI");
       #endif
        setColourScheme ({ col::panel, col::bg, col::panel2, col::outline, col::text, col::accent,
                           juce::Colours::black, col::accent, col::text });
        setColour (juce::ResizableWindow::backgroundColourId, col::bg);
        setColour (juce::DocumentWindow::textColourId, col::text);
        setColour (juce::TextButton::buttonColourId, col::panel2);
        setColour (juce::TextButton::buttonOnColourId, col::accent.withAlpha (0.22f));
        setColour (juce::TextButton::textColourOffId, col::text);
        setColour (juce::TextButton::textColourOnId, col::accent.brighter (0.3f));
        setColour (juce::ComboBox::backgroundColourId, col::panel2);
        setColour (juce::ComboBox::outlineColourId, col::outline);
        setColour (juce::ComboBox::textColourId, col::text);
        setColour (juce::ComboBox::arrowColourId, col::textDim);
        setColour (juce::ComboBox::focusedOutlineColourId, col::accent);
        setColour (juce::PopupMenu::backgroundColourId, col::panel);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, col::accent.withAlpha (0.16f));
        setColour (juce::PopupMenu::highlightedTextColourId, col::text);
        setColour (juce::PopupMenu::textColourId, col::text);
        setColour (juce::PopupMenu::headerTextColourId, col::textDim);
        setColour (juce::TextEditor::backgroundColourId, col::bg);
        setColour (juce::TextEditor::outlineColourId, col::outline);
        setColour (juce::TextEditor::focusedOutlineColourId, col::accent);
        setColour (juce::TextEditor::textColourId, col::text);
        setColour (juce::TextEditor::highlightColourId, col::accent.withAlpha (0.28f));
        setColour (juce::TextEditor::highlightedTextColourId, col::text);
        setColour (juce::CaretComponent::caretColourId, col::accent);
        setColour (juce::Slider::backgroundColourId, col::outline);
        setColour (juce::Slider::trackColourId, col::accent);
        setColour (juce::Slider::thumbColourId, col::text);
        setColour (juce::Slider::textBoxTextColourId, col::text);
        setColour (juce::Slider::textBoxBackgroundColourId, col::bg);
        setColour (juce::Slider::textBoxHighlightColourId, col::accent.withAlpha (0.28f));
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::rotarySliderFillColourId, col::accent);
        setColour (juce::Slider::rotarySliderOutlineColourId, col::outline);
        setColour (juce::Label::textColourId, col::text);
        setColour (juce::Label::textWhenEditingColourId, col::text);
        setColour (juce::Label::backgroundWhenEditingColourId, col::bg);
        setColour (juce::Label::outlineWhenEditingColourId, col::accent);
        setColour (juce::ListBox::backgroundColourId, col::panel);
        setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::ScrollBar::thumbColourId, col::textDim.withAlpha (0.35f));
        setColour (juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);
        setColour (juce::ToggleButton::textColourId, col::text);
        setColour (juce::ToggleButton::tickColourId, col::accent);
        setColour (juce::ToggleButton::tickDisabledColourId, col::outline);
        setColour (juce::TooltipWindow::backgroundColourId, col::panel2);
        setColour (juce::TooltipWindow::textColourId, col::text);
        setColour (juce::TooltipWindow::outlineColourId, col::outline);
        setColour (juce::AlertWindow::backgroundColourId, col::panel);
        setColour (juce::AlertWindow::textColourId, col::text);
        setColour (juce::AlertWindow::outlineColourId, col::outline);
        setColour (juce::TabbedButtonBar::tabOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::TabbedButtonBar::frontOutlineColourId, col::accent);
        setColour (juce::TabbedComponent::backgroundColourId, col::panel);
        setColour (juce::TabbedComponent::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::GroupComponent::outlineColourId, col::outline);
        setColour (juce::GroupComponent::textColourId, col::textDim);
        setColour (juce::ProgressBar::backgroundColourId, col::panel2);
        setColour (juce::ProgressBar::foregroundColourId, col::accent);
        setColour (juce::TreeView::backgroundColourId, col::panel);
        setColour (juce::TreeView::selectedItemBackgroundColourId, col::accent.withAlpha (0.16f));
        setColour (juce::DirectoryContentsDisplayComponent::highlightColourId, col::accent.withAlpha (0.16f));
        setColour (juce::DirectoryContentsDisplayComponent::textColourId, col::text);
        setColour (juce::HyperlinkButton::textColourId, col::accent);
    }

    // ---- typography ---------------------------------------------------------------
    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return uiFont (juce::jmin (13.5f, (float) h * 0.52f), true); }
    juce::Font getComboBoxFont (juce::ComboBox& b) override       { return uiFont (juce::jmin (13.5f, (float) b.getHeight() * 0.52f)); }
    juce::Font getPopupMenuFont() override                         { return uiFont (13.5f); }
    juce::Font getLabelFont (juce::Label& l) override              { return uiFont (juce::jmin (13.5f, (float) l.getHeight() * 0.68f)); }
    juce::Font getAlertWindowTitleFont() override                  { return uiFont (17.0f, true); }
    juce::Font getAlertWindowMessageFont() override                { return uiFont (14.0f); }
    juce::Font getAlertWindowFont() override                       { return uiFont (13.5f); }

    // ---- shared helpers -----------------------------------------------------------
    static void raisedFace (juce::Graphics& g, juce::Rectangle<float> r, float rad, juce::Colour base, bool hover, bool down)
    {
        auto top = base.brighter (down ? 0.02f : (hover ? 0.22f : 0.14f));
        auto bot = base.darker (down ? 0.05f : 0.18f);
        g.setGradientFill (juce::ColourGradient (top, r.getX(), r.getY(), bot, r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle (r, rad);
        if (! down)
        {
            g.setColour (col::hairline);
            g.drawHorizontalLine ((int) r.getY() + 1, r.getX() + rad * 0.6f, r.getRight() - rad * 0.6f);
        }
    }
    static void glowRing (juce::Graphics& g, juce::Rectangle<float> r, float rad, juce::Colour c)
    {
        g.setColour (c.withAlpha (0.18f)); g.drawRoundedRectangle (r.expanded (1.5f), rad + 1.5f, 3.0f);
        g.setColour (c.withAlpha (0.85f)); g.drawRoundedRectangle (r, rad, 1.0f);
    }

    // ---- buttons ------------------------------------------------------------------
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& bgc, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const float rad = juce::jmin (metrics::radius, r.getHeight() * 0.5f);
        const bool on = b.getToggleState();
        const float a = b.isEnabled() ? 1.0f : 0.45f;
        if (on)
        {
            g.setColour (col::accent.withAlpha (0.10f * a)); g.fillRoundedRectangle (r.expanded (1.0f), rad + 1.0f);
            auto c = findColour (juce::TextButton::buttonOnColourId);
            g.setGradientFill (juce::ColourGradient (c.brighter (over ? 0.25f : 0.1f).withMultipliedAlpha (a), r.getX(), r.getY(),
                                                     c.withMultipliedAlpha (a), r.getX(), r.getBottom(), false));
            g.fillRoundedRectangle (r, rad);
            g.setColour (col::accent.withAlpha (0.75f * a)); g.drawRoundedRectangle (r, rad, 1.0f);
            return;
        }
        raisedFace (g, r, rad, bgc.withMultipliedAlpha (a), over && b.isEnabled(), down);
        g.setColour ((over ? col::outline.brighter (0.35f) : col::outline).withMultipliedAlpha (a));
        g.drawRoundedRectangle (r, rad, 1.0f);
        if (b.hasKeyboardFocus (false) && b.getWantsKeyboardFocus()) glowRing (g, r, rad, col::accent);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool) override
    {
        g.setFont (getTextButtonFont (b, b.getHeight()));
        auto c = b.findColour (b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);
        if (! b.isEnabled()) c = c.withMultipliedAlpha (0.4f);
        else if (over && ! b.getToggleState()) c = c.brighter (0.15f);
        g.setColour (c);
        const int pad = juce::jmin (8, b.getHeight() / 3);
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (pad, 0), juce::Justification::centred, 1, 0.8f);
    }

    // toggle = iOS/2026-style pill switch
    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        auto r = b.getLocalBounds().toFloat();
        const float h = juce::jmin (16.0f, r.getHeight() - 4.0f), w = h * 1.75f;
        auto sw = juce::Rectangle<float> (r.getX() + 3.0f, r.getCentreY() - h * 0.5f, w, h);
        const bool on = b.getToggleState();
        const float a = b.isEnabled() ? 1.0f : 0.4f;
        g.setColour ((on ? col::accent.withAlpha (0.9f) : col::outline.brighter (over ? 0.25f : 0.0f)).withMultipliedAlpha (a));
        g.fillRoundedRectangle (sw, h * 0.5f);
        const float d = h - 4.0f;
        auto knob = juce::Rectangle<float> (on ? sw.getRight() - d - 2.0f : sw.getX() + 2.0f, sw.getY() + 2.0f, d, d);
        g.setColour (juce::Colours::black.withAlpha (0.3f)); g.fillEllipse (knob.translated (0.0f, 0.8f));
        g.setColour ((on ? juce::Colour (0xff06110f) : col::text).withMultipliedAlpha (a)); g.fillEllipse (knob);
        g.setColour (b.findColour (juce::ToggleButton::textColourId).withMultipliedAlpha (a));
        g.setFont (uiFont (juce::jmin (13.5f, r.getHeight() * 0.62f)));
        g.drawFittedText (b.getButtonText(), r.withTrimmedLeft (w + 9.0f).toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
    }

    void drawTickBox (juce::Graphics& g, juce::Component&, float x, float y, float w, float h,
                      bool ticked, bool enabled, bool over, bool) override
    {
        auto r = juce::Rectangle<float> (x, y, w, h).reduced (1.0f);
        const float a = enabled ? 1.0f : 0.4f;
        g.setColour ((ticked ? col::accent : col::panel2.brighter (over ? 0.15f : 0.0f)).withMultipliedAlpha (a));
        g.fillRoundedRectangle (r, 4.0f);
        if (! ticked) { g.setColour (col::outline.brighter (0.2f)); g.drawRoundedRectangle (r, 4.0f, 1.0f); return; }
        juce::Path p;
        p.startNewSubPath (r.getX() + r.getWidth() * 0.24f, r.getCentreY());
        p.lineTo (r.getX() + r.getWidth() * 0.43f, r.getBottom() - r.getHeight() * 0.27f);
        p.lineTo (r.getRight() - r.getWidth() * 0.22f, r.getY() + r.getHeight() * 0.27f);
        g.setColour (juce::Colour (0xff06110f).withMultipliedAlpha (a));
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // ---- combo box ----------------------------------------------------------------
    void drawComboBox (juce::Graphics& g, int w, int h, bool down, int, int, int, int, juce::ComboBox& b) override
    {
        auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (0.5f);
        const float rad = juce::jmin (metrics::radius, r.getHeight() * 0.5f);
        const bool over = b.isMouseOver (true);
        raisedFace (g, r, rad, b.findColour (juce::ComboBox::backgroundColourId), over, down);
        g.setColour (over ? col::outline.brighter (0.35f) : b.findColour (juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle (r, rad, 1.0f);
        if (b.hasKeyboardFocus (true)) glowRing (g, r, rad, col::accent);
        const float cx = r.getRight() - juce::jmin (12.0f, r.getHeight() * 0.5f), cy = r.getCentreY();
        const float k = juce::jmin (3.6f, r.getHeight() * 0.14f);
        juce::Path ch; ch.startNewSubPath (cx - k, cy - k * 0.5f); ch.lineTo (cx, cy + k * 0.5f); ch.lineTo (cx + k, cy - k * 0.5f);
        g.setColour ((over ? col::text : b.findColour (juce::ComboBox::arrowColourId)).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
        g.strokePath (ch, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    void positionComboBoxText (juce::ComboBox& b, juce::Label& l) override
    {
        l.setBounds (4, 1, b.getWidth() - juce::jmin (26, b.getHeight()) - 2, b.getHeight() - 2);
        l.setFont (getComboBoxFont (b));
    }

    // ---- popup menus --------------------------------------------------------------
    // Compact menus: item heights follow the (globally scaled) menu font instead of a fixed 26 px minimum, and section
    // headers are sized from their own small font. JUCE adds 50 % to a header's ideal height, which together with the
    // old 26 px item height and bottom-aligned text left ~25 px of empty space above every header (module and code menus).
    int getPopupMenuBorderSize() override { return 6; }
    // 2026 menu look (matches DSP Lab, Debugger, Build Studio and Help Center): deep surface, hairline border,
    // rounded teal selection with an accent bar, teal section headers with a rule, toggle ticks as teal checks,
    // and trailing hints such as "(F1)" or "- compiler name" shown dimmed on the right.
    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h);
        g.fillAll (juce::Colour (0xff151a22));
        g.setColour (juce::Colour (0xff303a45)); g.drawRect (r, 1.0f);
        g.setColour (col::accent.withAlpha (0.55f)); g.fillRect (r.removeFromTop (2.0f));
    }
    static void splitMenuHint (const juce::String& text, juce::String& main, juce::String& hint)
    {
        main = text; hint = {};
        const int dbl = text.indexOf ("  ");
        if (dbl > 0) { main = text.substring (0, dbl).trimEnd(); hint = text.substring (dbl).trim(); }
        if (hint.startsWith ("- ")) hint = hint.substring (2).trim();
        if (hint.startsWith ("(") && hint.endsWith (")") && hint.length() < 40) hint = hint.substring (1, hint.length() - 1);
    }
    void getIdealPopupMenuItemSize (const juce::String& text, bool sep, int stdH, int& iw, int& ih) override
    {
        if (sep) { iw = 50; ih = 9; return; }
        const auto f = getPopupMenuFont();
        const int fromFont = juce::roundToInt (f.getHeight() * 1.85f);
        ih = stdH > 0 ? juce::jmax (stdH, fromFont) : fromFont;
        juce::String main, hint; splitMenuHint (text, main, hint);
        iw = juce::roundToInt (juce::GlyphArrangement::getStringWidth (f, main)
                               + (hint.isNotEmpty() ? juce::GlyphArrangement::getStringWidth (uiFont (11.5f), hint) + 28.0f : 0.0f)) + ih * 2 + 24;
        iw = juce::jmin (iw, 720);
    }
    void getIdealPopupMenuSectionHeaderSizeWithOptions (const juce::String& text, int, int& iw, int& ih, const juce::PopupMenu::Options&) override
    {
        const auto f = uiFont (10.5f, true);
        // JUCE enlarges this by 50 % (height) and 25 % (width)
        ih = juce::roundToInt (f.getHeight() * 1.9f / 1.5f);
        iw = juce::roundToInt (juce::GlyphArrangement::getStringWidth (f, text.toUpperCase()) / 1.25f) + 40;
    }
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool sep, bool active, bool hi, bool ticked,
                            bool sub, const juce::String& text, const juce::String& shortcut, const juce::Drawable* icon,
                            const juce::Colour* textCol) override
    {
        if (sep)
        {
            g.setColour (juce::Colour (0xff303a45));
            g.fillRect (area.reduced (12, 0).withSizeKeepingCentre (area.getWidth() - 24, 1));
            return;
        }
        auto r = area.toFloat().reduced (4.0f, 1.5f);
        if (hi && active)
        {
            g.setColour (col::accent.withAlpha (0.14f)); g.fillRoundedRectangle (r, 5.0f);
            g.setColour (col::accent.withAlpha (0.35f)); g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
            g.setColour (col::accent); g.fillRoundedRectangle (r.withWidth (3.0f).reduced (0.0f, 6.0f), 1.5f);
        }
        auto c = textCol != nullptr ? *textCol : juce::Colour (0xffc5cdd7);
        if (hi && active) c = col::text;
        if (! active) c = c.withAlpha (0.35f);
        auto tr = area.reduced (12, 0);
        auto iconArea = tr.removeFromLeft (area.getHeight() - 4).toFloat();
        if (icon != nullptr)
            icon->drawWithin (g, iconArea.reduced (5.0f), juce::RectanglePlacement::centred | juce::RectanglePlacement::onlyReduceInSize, 1.0f);
        else if (ticked)
        {
            auto box = iconArea.withSizeKeepingCentre (15.0f, 15.0f);
            g.setColour (col::accent.withAlpha (0.18f)); g.fillRoundedRectangle (box, 4.0f);
            g.setColour (col::accent.withAlpha (0.6f)); g.drawRoundedRectangle (box, 4.0f, 1.0f);
            const auto cc = box.getCentre(); const float k = 3.6f;
            juce::Path p; p.startNewSubPath (cc.x - k, cc.y); p.lineTo (cc.x - k * 0.25f, cc.y + k * 0.8f); p.lineTo (cc.x + k, cc.y - k * 0.8f);
            g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        tr.removeFromLeft (4);
        if (sub)
        {
            const float cx = (float) tr.getRight() - 6.0f, cy = (float) tr.getCentreY(), k = 3.4f;
            juce::Path p; p.startNewSubPath (cx - k * 0.5f, cy - k); p.lineTo (cx + k * 0.5f, cy); p.lineTo (cx - k * 0.5f, cy + k);
            g.setColour (hi && active ? col::accent : c.withMultipliedAlpha (0.6f));
            g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            tr.removeFromRight (18);
        }
        juce::String main, hint; splitMenuHint (text, main, hint);
        if (shortcut.isNotEmpty()) hint = shortcut;
        if (hint.isNotEmpty())
        {
            g.setFont (uiFont (11.5f));
            const int hw = juce::jmin (tr.getWidth() / 2, juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), hint) + 4);
            auto hr = tr.removeFromRight (hw);
            g.setColour (juce::Colour (0xff9ba9b9).withMultipliedAlpha (active ? 0.9f : 0.45f));
            g.drawFittedText (hint, hr, juce::Justification::centredRight, 1, 0.8f);
            tr.removeFromRight (12);
        }
        g.setFont (getPopupMenuFont());
        g.setColour (c);
        g.drawFittedText (main, tr, juce::Justification::centredLeft, 1, 0.85f);
    }
    void drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& name) override
    {
        g.setFont (uiFont (10.5f, true));
        auto r = area.reduced (14, 0).withTrimmedTop (4);
        const auto txt = name.toUpperCase();
        g.setColour (col::accent.withAlpha (0.85f));
        g.drawFittedText (txt, r, juce::Justification::centredLeft, 1);
        const int tw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), txt) + 10;
        if (tw < r.getWidth() - 10)
        {
            g.setColour (juce::Colour (0xff303a45));
            g.fillRect (r.getX() + tw, r.getCentreY(), r.getWidth() - tw, 1);
        }
    }

    // ---- scrollbars: thin, overlay style, widen on hover ------------------------------
    int getDefaultScrollbarWidth() override { return 10; }
    void drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical,
                        int thumbStart, int thumbSize, bool over, bool down) override
    {
        const float t = (over || down) ? 6.0f : 4.0f;
        juce::Rectangle<float> th;
        if (vertical) th = { (float) (x + w) - t - 2.0f, (float) thumbStart + 2.0f, t, (float) thumbSize - 4.0f };
        else          th = { (float) thumbStart + 2.0f, (float) (y + h) - t - 2.0f, (float) thumbSize - 4.0f, t };
        if (th.getWidth() <= 0.0f || th.getHeight() <= 0.0f) return;
        g.setColour (down ? col::accent.withAlpha (0.7f) : col::textDim.withAlpha (over ? 0.55f : 0.3f));
        g.fillRoundedRectangle (th, t * 0.5f);
    }

    // ---- sliders ------------------------------------------------------------------
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (4.0f);
        const bool bipolar = s.getMinimum() < 0.0 && s.getMaximum() > 0.0;
        const float zero = bipolar ? (float) s.valueToProportionOfLength (0.0) : 0.0f;
        drawRotaryControl (g, bounds, pos, zero, a0, a1, s.findColour (juce::Slider::rotarySliderFillColourId),
                           s.isMouseOverOrDragging(), s.isEnabled());
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle style, juce::Slider& s) override
    {
        if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical
            && style != juce::Slider::LinearBar && style != juce::Slider::LinearBarVertical)
        {
            LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
            return;
        }
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
        const auto fill = s.findColour (juce::Slider::trackColourId).withMultipliedAlpha (s.isEnabled() ? 1.0f : 0.35f);
        if (style == juce::Slider::LinearBar || style == juce::Slider::LinearBarVertical)
        {
            g.setColour (col::panel2); g.fillRoundedRectangle (r, 4.0f);
            auto f = style == juce::Slider::LinearBar ? r.withRight (pos) : r.withTop (pos);
            g.setColour (fill.withAlpha (0.35f)); g.fillRoundedRectangle (f, 4.0f);
            return;
        }
        const bool horiz = style == juce::Slider::LinearHorizontal;
        const float t = 4.0f;
        auto trk = horiz ? juce::Rectangle<float> (r.getX() + 6.0f, r.getCentreY() - t * 0.5f, r.getWidth() - 12.0f, t)
                         : juce::Rectangle<float> (r.getCentreX() - t * 0.5f, r.getY() + 6.0f, t, r.getHeight() - 12.0f);
        g.setColour (col::outline); g.fillRoundedRectangle (trk, t * 0.5f);
        auto val = horiz ? trk.withRight (pos) : trk.withTop (pos);
        g.setColour (fill); g.fillRoundedRectangle (val, t * 0.5f);
        const float d = s.isMouseOverOrDragging() ? 14.0f : 12.0f;
        const auto tc = horiz ? juce::Point<float> (pos, r.getCentreY()) : juce::Point<float> (r.getCentreX(), pos);
        auto th = juce::Rectangle<float> (d, d).withCentre (tc);
        g.setColour (fill.withAlpha (0.18f)); g.fillEllipse (th.expanded (4.0f));
        g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillEllipse (th.translated (0.0f, 1.0f));
        g.setColour (col::text); g.fillEllipse (th);
    }

    juce::Label* createSliderTextBox (juce::Slider& s) override
    {
        auto* l = LookAndFeel_V4::createSliderTextBox (s);
        l->setFont (uiFont (12.0f));
        l->setJustificationType (juce::Justification::centred);
        return l;
    }

    // ---- text editors ---------------------------------------------------------------
    void fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor& e) override
    {
        if (dynamic_cast<juce::AlertWindow*> (e.getParentComponent()) != nullptr) { g.fillAll (col::bg); return; }
        g.setColour (e.findColour (juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h), 6.0f);
    }
    void drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& e) override
    {
        if (! e.isEnabled()) return;
        auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (0.5f);
        if (e.hasKeyboardFocus (true) && ! e.isReadOnly()) glowRing (g, r.reduced (1.0f), 6.0f, e.findColour (juce::TextEditor::focusedOutlineColourId));
        else { g.setColour (e.findColour (juce::TextEditor::outlineColourId)); g.drawRoundedRectangle (r, 6.0f, 1.0f); }
    }

    // ---- tabs -----------------------------------------------------------------------
    void drawTabButton (juce::TabBarButton& b, juce::Graphics& g, bool over, bool) override
    {
        auto r = b.getLocalBounds().toFloat();
        const bool front = b.isFrontTab();
        g.setColour (col::panel); g.fillRect (r);
        auto pill = r.reduced (3.0f, 4.0f);
        if (front)
        {
            g.setColour (col::panel2.brighter (0.08f)); g.fillRoundedRectangle (pill, 6.0f);
            g.setColour (col::accent); g.fillRoundedRectangle (pill.removeFromBottom (2.0f).reduced (pill.getWidth() * 0.3f, 0.0f), 1.0f);
        }
        else if (over) { g.setColour (col::panel2.withAlpha (0.6f)); g.fillRoundedRectangle (pill, 6.0f); }
        g.setColour (front ? col::text : (over ? col::text.withAlpha (0.8f) : col::textDim));
        g.setFont (uiFont (13.0f, front));
        g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred);
    }
    void drawTabbedButtonBarBackground (juce::TabbedButtonBar&, juce::Graphics& g) override { g.fillAll (col::panel); }
    void drawTabAreaBehindFrontButton (juce::TabbedButtonBar& bar, juce::Graphics& g, int w, int h) override
    {
        g.setColour (col::outline.withAlpha (0.6f));
        if (bar.isVertical()) g.fillRect (w - 1, 0, 1, h); else g.fillRect (0, h - 1, w, 1);
    }

    // ---- misc surfaces --------------------------------------------------------------
    void drawTooltip (juce::Graphics& g, const juce::String& text, int w, int h) override
    {
        auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h);
        g.fillAll (col::panel2);
        g.setColour (col::outline.brighter (0.15f)); g.drawRect (r, 1.0f);
        g.setColour (col::text); g.setFont (uiFont (12.5f));
        g.drawFittedText (text, r.reduced (8.0f, 4.0f).toNearestInt(), juce::Justification::centredLeft, 6);
    }

    void drawProgressBar (juce::Graphics& g, juce::ProgressBar& p, int w, int h, double progress, const juce::String& txt) override
    {
        auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h);
        const float rad = juce::jmin (6.0f, r.getHeight() * 0.5f);
        g.setColour (p.findColour (juce::ProgressBar::backgroundColourId)); g.fillRoundedRectangle (r, rad);
        if (progress >= 0.0 && progress <= 1.0)
        {
            auto f = r.withWidth (juce::jmax (rad * 2.0f, r.getWidth() * (float) progress));
            g.setGradientFill (juce::ColourGradient (col::accent.darker (0.2f), f.getX(), 0.0f, col::accent, f.getRight(), 0.0f, false));
            g.fillRoundedRectangle (f, rad);
        }
        else
        {
            // indeterminate: a sliding highlight
            const float t = (float) (juce::Time::getMillisecondCounter() % 1400) / 1400.0f;
            auto f = r.withWidth (r.getWidth() * 0.3f).withX (-r.getWidth() * 0.3f + t * r.getWidth() * 1.3f);
            g.setColour (col::accent.withAlpha (0.7f)); g.fillRoundedRectangle (f.getIntersection (r), rad);
        }
        if (txt.isNotEmpty()) { g.setColour (col::text); g.setFont (uiFont (12.0f, true)); g.drawText (txt, r, juce::Justification::centred, false); }
    }

    void drawGroupComponentOutline (juce::Graphics& g, int w, int, const juce::String& text, const juce::Justification&, juce::GroupComponent& gc) override
    {
        drawSectionHeading (g, { 8.0f, 0.0f, juce::jmax (0.0f, (float) w - 16.0f), 20.0f }, text,
                            gc.findColour (juce::GroupComponent::textColourId),
                            gc.findColour (juce::GroupComponent::outlineColourId));
    }

    void drawCornerResizer (juce::Graphics& g, int w, int h, bool over, bool dragging) override
    {
        g.setColour ((dragging ? col::accent : col::textDim).withAlpha (over || dragging ? 0.9f : 0.4f));
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j <= i; ++j)
                g.fillEllipse ((float) w - 4.0f - (float) j * 4.5f, (float) h - 4.0f - (float) (i - j) * 4.5f, 2.2f, 2.2f);
    }

    void drawDocumentWindowTitleBar (juce::DocumentWindow& win, juce::Graphics& g, int w, int h, int, int, const juce::Image*, bool) override
    {
        g.setGradientFill (juce::ColourGradient (col::panel2, 0.0f, 0.0f, col::panel, 0.0f, (float) h, false));
        g.fillAll();
        g.setColour (col::outline); g.fillRect (0, h - 1, w, 1);
        g.setColour (win.isActiveWindow() ? col::text : col::textDim);
        g.setFont (uiFont ((float) h * 0.48f, true));
        g.drawText (win.getName(), 0, 0, w, h, juce::Justification::centred, true);
    }

    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g, const juce::Path& path, juce::Image&) override
    {
        juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 18, { 0, 6 }).drawForPath (g, path);
        g.setColour (col::panel); g.fillPath (path);
        g.setColour (col::outline.brighter (0.15f)); g.strokePath (path, juce::PathStrokeType (1.0f));
    }

    void drawAlertBox (juce::Graphics& g, juce::AlertWindow& a, const juce::Rectangle<int>& textArea, juce::TextLayout& layout) override
    {
        auto r = a.getLocalBounds().toFloat();
        g.setGradientFill (juce::ColourGradient (col::panel2, 0.0f, 0.0f, col::panel, 0.0f, r.getHeight(), false));
        g.fillAll();
        g.setColour (col::outline.brighter (0.15f)); g.drawRect (r, 1.0f);
        g.setColour (col::accent); g.fillRect (r.removeFromTop (2.0f));
        layout.draw (g, textArea.toFloat().withTrimmedLeft (4.0f));
    }
    int getAlertWindowButtonHeight() override { return 30; }
};

// Vertical splitter shared by every workspace (Grid, Panel, Build, Help): drag to resize the neighbouring panel,
// double-click to reset. It only reports movement; the owner clamps, lays out and stores the width.
struct PanelSplitter : juce::Component, juce::SettableTooltipClient
{
    std::function<void (int)> onDrag;              // live: every move;  ghost: once on release with the whole distance
    std::function<void()> onEnd, onDoubleClick;
    bool ghost = false;                            // ghost mode: only the splitter line follows the mouse; the layout changes on release
    PanelSplitter() { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); setTitle ("Panel splitter"); setRepaintsOnMouseActivity (true); }
    void paint (juce::Graphics& g) override
    {
        const bool hot = isMouseOverOrDragging();
        g.setColour (hot ? col::accent.withAlpha (dragging ? 0.9f : 0.6f) : col::outline);
        g.fillRect (getLocalBounds().withSizeKeepingCentre (hot ? 2 : 1, getHeight()));
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        lastX = downX = e.getScreenX(); homeX = getX(); dragging = true;
        if (ghost && getParentComponent() != nullptr) { homeZ = getParentComponent()->getIndexOfChildComponent (this); toFront (false); }   // the line stays visible over the panels
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (ghost)
        {
            const int maxX = getParentComponent() != nullptr ? getParentWidth() - getWidth() : homeX;
            setTopLeftPosition (juce::jlimit (0, juce::jmax (0, maxX), homeX + e.getScreenX() - downX), getY());
            return;
        }
        const int dx = e.getScreenX() - lastX;
        if (dx != 0 && onDrag) { lastX = e.getScreenX(); onDrag (dx); }
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        dragging = false;
        if (ghost)
        {
            const int dx = e.getScreenX() - downX;
            setTopLeftPosition (homeX, getY());
            if (auto* p = getParentComponent(); p != nullptr && homeZ >= 0) p->addChildComponent (this, homeZ);   // back to its own layer
            if (dx != 0 && onDrag) onDrag (dx);
        }
        if (onEnd) onEnd();
        repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent&) override { if (onDoubleClick) onDoubleClick(); }
private:
    int lastX = 0, downX = 0, homeX = 0, homeZ = -1;
    bool dragging = false;
};

} // namespace sgui
