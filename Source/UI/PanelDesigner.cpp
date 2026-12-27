#include "ModuleDisplay.h"
// =============================================================================
//  Spectra Grid - PANEL tab: front-panel designer / performance UI (v7)
// =============================================================================
#include <cstring>
#include "CodeView.h"
#include "PanelDesigner.h"
#include "../Core/SGPanelFFT.h"
#include "../Core/SGUiLab.h"
#include "BuildSystem.h"
#include "ModuleEditors.h"
#include "../Core/SGUiTarget.h"
#include "ModuleGraphs.h"
#include "../Core/SGCore.h"
#include "../Core/SGNodesV5.h"
#include "../Core/SGCppNode.h"
#include <complex>
#include <set>

namespace sgui
{
static juce::String& styleClipboard() { static juce::String s; return s; }   // v37: copied panel style

namespace
{
class PanelKeyboard final : public juce::MidiKeyboardComponent
{
public:
    explicit PanelKeyboard (juce::MidiKeyboardState& state)
        : juce::MidiKeyboardComponent (state, juce::MidiKeyboardComponent::horizontalKeyboard)
    { clearKeyMappings(); }

    std::function<bool (juce::Point<float>)> hitsBadge;

    bool hitTest (int x, int y) override
    {
        // Let the canvas handle the real, zoom-dependent padlock rectangle.
        if (hitsBadge && hitsBadge ((getPosition() + juce::Point<int> (x, y)).toFloat())) return false;
        return juce::MidiKeyboardComponent::hitTest (x, y);
    }
};
}

static const juce::uint32 kPalette[] = { 0xff5ee8d2, 0xffff9f43, 0xffff6b6b, 0xff54a0ff, 0xff9c88ff, 0xff1dd1a1, 0xfffeca57, 0xffff9ff3, 0xffc8d6e5, 0xff48dbfb };
static void drawPadlock (juce::Graphics&, juce::Rectangle<float>, bool locked, bool hot, float px);

//==============================================================================
// component types
const char* wTypeName (WType t)
{
    static const char* n[] = { "Knob", "Slider", "Fader", "Switch", "XY Pad", "Label", "Group", "Scope", "Keyboard", "Meter", "Value",
                               "Button", "LED", "Dropdown", "Number Box", "LCD Display", "Spectrum", "Module Editor", "Wheel", "Rectangle", "Line",
                               "Pad", "Image", "Page Tabs", "Snapshots", "Wave Draw" };
    return (int) t >= 0 && (int) t < (int) WType::Num ? n[(int) t] : "?";
}

const char* wTypeHelp (WType t)
{
    switch (t)
    {
        case WType::Knob:       return "Rotary control (4 styles)";
        case WType::SliderH:    return "Horizontal slider";
        case WType::SliderV:    return "Vertical fader";
        case WType::Toggle:     return "On / off switch";
        case WType::XYPad:      return "Two parameters on one pad";
        case WType::Label:      return "Text";
        case WType::Group:      return "Titled section box";
        case WType::Scope:      return "Output oscilloscope";
        case WType::WaveDraw:   return "Draw one cycle of a Code module's wave table (ui wavedraw NAME): the code reads it as buffer NAME";
        case WType::Keyboard:   return "Playable keyboard";
        case WType::Meter:      return "Level meter (output or module)";
        case WType::Value:      return "Value readout";
        case WType::Button:     return "Momentary or latching button";
        case WType::LED:        return "Indicator lit by a value or module output";
        case WType::Dropdown:   return "Menu for choice parameters";
        case WType::NumberBox:  return "Drag-to-edit number";
        case WType::LCD:        return "Retro LCD readout";
        case WType::Spectrum:   return "Output spectrum analyser";
        case WType::ModuleView: return "Graphical editor of a module (envelope, filter, oscillator...)";
        case WType::Wheel:      return "Mod / pitch wheel";
        case WType::Rect:       return "Background shape";
        case WType::Line:       return "Divider line";
        case WType::Pad:        return "Drum / trigger pad: plays a note, or sets a value while held";
        case WType::Image:      return "Your own picture (PNG / JPG) - backgrounds, logos, skins";
        case WType::PageTabs:   return "Tabbed interface: make named tabs and place controls on each tab";
        case WType::Snapshot:   return "8 slots: click to recall, Shift / right-click to store all control values (glides)";
        default: return "";
    }
}

int wTypeNumStyles (WType t)
{
    switch (t)
    {
        case WType::Knob: return 8;
        case WType::Dropdown: return 2;
        case WType::Value: return 2;
        case WType::Pad: return 2;
        case WType::Image: return 3;
        case WType::SliderH: case WType::SliderV: return 4;
        case WType::Toggle: return 5;
        case WType::Button: return 4;
        case WType::LED: return 3;
        case WType::Wheel: return 2;
        case WType::Rect: return 6;
        case WType::Meter: return 4;
        case WType::Label: return 6;
        case WType::Keyboard: return 2;
        default: return 1;
    }
}

const char* wTypeStyleName (WType t, int s)
{
    switch (t)
    {
        case WType::Knob:    { static const char* n[] = { "Modern", "Arc", "Vintage", "Mini", "Image strip", "Ring", "Stepped", "Flat pointer" }; return n[juce::jlimit (0, 7, s)]; }
        case WType::Dropdown: { static const char* n[] = { "Menu", "Segmented" }; return n[juce::jlimit (0, 1, s)]; }
        case WType::Value:   { static const char* n[] = { "Readout", "Progress bar" }; return n[juce::jlimit (0, 1, s)]; }
        case WType::Pad:     { static const char* n[] = { "Note", "Value (momentary)" }; return n[juce::jlimit (0, 1, s)]; }
        case WType::Image:   { static const char* n[] = { "Fit", "Fill", "Stretch" }; return n[juce::jlimit (0, 2, s)]; }
        case WType::SliderH: case WType::SliderV: { static const char* n[] = { "Modern", "Thin", "Bar", "Scale" }; return n[juce::jlimit (0, 3, s)]; }
        case WType::Toggle:  { static const char* n[] = { "Switch", "Checkbox", "Push", "Power", "LED button" }; return n[juce::jlimit (0, 4, s)]; }
        case WType::Button:  { static const char* n[] = { "Momentary", "Latching", "Outline (momentary)", "Pill (momentary)" }; return n[juce::jlimit (0, 3, s)]; }
        case WType::LED:     { static const char* n[] = { "Round", "Square", "Bar" }; return n[juce::jlimit (0, 2, s)]; }
        case WType::Wheel:   { static const char* n[] = { "Mod (stays)", "Pitch (springs back)" }; return n[juce::jlimit (0, 1, s)]; }
        case WType::Rect:    { static const char* n[] = { "Filled", "Outline", "Gradient", "Card", "Inset well", "Glass" }; return n[juce::jlimit (0, 5, s)]; }
        case WType::Meter:   { static const char* n[] = { "Gradient", "Segments", "VU needle", "Thin" }; return n[juce::jlimit (0, 3, s)]; }
        case WType::Label:   { static const char* n[] = { "Left", "Centre", "Right", "Heading", "Caption", "Badge" }; return n[juce::jlimit (0, 5, s)]; }
        case WType::Keyboard: { static const char* n[] = { "Keybed (wheels + voices)", "Keys only" }; return n[juce::jlimit (0, 1, s)]; }
        default: return "Default";
    }
}

static bool isControl (WType t)
{
    return t == WType::Knob || t == WType::SliderH || t == WType::SliderV || t == WType::Toggle || t == WType::XYPad || t == WType::Button
        || t == WType::Dropdown || t == WType::NumberBox || t == WType::Wheel || t == WType::Pad;
}
// a module the Module editor widget can show: a graph, or a Code module's own display (v16.9)
static bool hasEditorView (const sg::Node& n)
{
    return ! n.spec.editor.empty() || graphs::graphFor (n.spec).kind != graphs::Kind::None
        || codeview::displayHeight (n) > 0 || n.numParams() > 0;
}
static bool needsBinding (WType t) { return isControl (t) || t == WType::Value || t == WType::LED || t == WType::LCD || t == WType::ModuleView || t == WType::WaveDraw; }
static bool singleValue (WType t) { return isControl (t) && t != WType::XYPad && t != WType::Dropdown; }   // can have a second link

static juce::Rectangle<int> defaultSize (WType t)
{
    switch (t)
    {
        case WType::Knob: return { 0, 0, 72, 88 };
        case WType::SliderH: return { 0, 0, 200, 44 };
        case WType::SliderV: return { 0, 0, 48, 176 };
        case WType::Toggle: return { 0, 0, 136, 32 };
        case WType::XYPad: return { 0, 0, 200, 200 };
        case WType::Label: return { 0, 0, 200, 32 };
        case WType::Group: return { 0, 0, 264, 160 };
        case WType::Scope: return { 0, 0, 280, 120 };
        case WType::WaveDraw: return { 0, 0, 240, 110 };
        case WType::Keyboard: return { 0, 0, 560, 80 };
        case WType::Meter: return { 0, 0, 16, 136 };
        case WType::Value: return { 0, 0, 136, 56 };
        case WType::Button: return { 0, 0, 96, 32 };
        case WType::LED: return { 0, 0, 88, 24 };
        case WType::Dropdown: return { 0, 0, 152, 44 };
        case WType::NumberBox: return { 0, 0, 96, 44 };
        case WType::LCD: return { 0, 0, 200, 64 };
        case WType::Spectrum: return { 0, 0, 280, 120 };
        case WType::ModuleView: return { 0, 0, 216, 112 };
        case WType::Wheel: return { 0, 0, 40, 136 };
        case WType::Rect: return { 0, 0, 200, 120 };
        case WType::Line: return { 0, 0, 200, 8 };
        case WType::Pad: return { 0, 0, 72, 72 };
        case WType::Image: return { 0, 0, 160, 120 };
        case WType::PageTabs: return { 0, 0, 360, 32 };
        case WType::Snapshot: return { 0, 0, 336, 40 };
        default: return { 0, 0, 80, 40 };
    }
}

//==============================================================================
// link mapping (range / curve / invert / steps)
float linkToTarget (const Binding& b, float c) noexcept
{
    c = juce::jlimit (0.0f, 1.0f, c);
    if (b.steps > 1) c = std::round (c * (float) (b.steps - 1)) / (float) (b.steps - 1);
    if (b.curve != 0.0f) c = std::pow (c, std::exp2 (-b.curve * 2.0f));
    if (b.inv) c = 1.0f - c;
    return juce::jlimit (0.0f, 1.0f, b.lo + (b.hi - b.lo) * c);
}

float linkToControl (const Binding& b, float t) noexcept
{
    float c = std::abs (b.hi - b.lo) > 1.0e-6f ? (t - b.lo) / (b.hi - b.lo) : 0.0f;
    c = juce::jlimit (0.0f, 1.0f, c);
    if (b.inv) c = 1.0f - c;
    if (b.curve != 0.0f) c = std::pow (c, std::exp2 (b.curve * 2.0f));
    return c;
}

//==============================================================================
// serialisation
void PanelModel::widgetToXml (const PanelWidget& wd, juce::XmlElement& e)
{
    e.setAttribute ("id", wd.id); e.setAttribute ("t", (int) wd.type);
    if (wd.moduleCardNode >= 0) e.setAttribute ("moduleCardNode", wd.moduleCardNode);
    e.setAttribute ("x", wd.r.getX()); e.setAttribute ("y", wd.r.getY()); e.setAttribute ("w", wd.r.getWidth()); e.setAttribute ("h", wd.r.getHeight());
    e.setAttribute ("label", wd.label); e.setAttribute ("col", wd.colour.toString()); e.setAttribute ("sv", wd.showValue ? 1 : 0);
    e.setAttribute ("tcol", wd.textColour.toString()); e.setAttribute ("st", wd.style); e.setAttribute ("fs", wd.fontSize);
    e.setAttribute ("sl", wd.showLabel ? 1 : 0); e.setAttribute ("lk", wd.locked ? 1 : 0);
    if (wd.tooltip.isNotEmpty()) e.setAttribute ("tip", wd.tooltip);
    for (int i = 0; i < 2; ++i)
    {
        const auto& b = wd.b[i];
        const juce::String k = "b" + juce::String (i);
        e.setAttribute (k + "k", b.kind); e.setAttribute (k + "m", b.macro); e.setAttribute (k + "n", b.node); e.setAttribute (k + "p", b.param);
        if (b.mapped()) { e.setAttribute (k + "lo", b.lo); e.setAttribute (k + "hi", b.hi); e.setAttribute (k + "cv", b.curve); e.setAttribute (k + "inv", b.inv ? 1 : 0); e.setAttribute (k + "stp", b.steps); }
    }
    if (wd.page != 0) e.setAttribute ("pg", wd.page);
    if (wd.tabGroup != 0) e.setAttribute ("tg", wd.tabGroup);
    if (wd.tabIndex != 0) e.setAttribute ("ti", wd.tabIndex);
    if (wd.type == WType::PageTabs && ! wd.tabNames.isEmpty()) e.setAttribute ("tabs", wd.tabNames.joinIntoString ("|"));
    if (wd.anchorX != 0) e.setAttribute ("ax", wd.anchorX);
    if (wd.anchorY != 0) e.setAttribute ("ay", wd.anchorY);
    if (wd.minWidth != 8) e.setAttribute ("minw", wd.minWidth);
    if (wd.minHeight != 6) e.setAttribute ("minh", wd.minHeight);
    if (wd.maxWidth != 2400) e.setAttribute ("maxw", wd.maxWidth);
    if (wd.maxHeight != 1600) e.setAttribute ("maxh", wd.maxHeight);
    if (wd.type == WType::Pad) e.setAttribute ("note", wd.note);
    if (wd.frames != 0) e.setAttribute ("fr", wd.frames);
    if (wd.type == WType::Snapshot) e.setAttribute ("gl", wd.glideMs);
    if (wd.imageData.isNotEmpty()) e.setAttribute ("img", wd.imageData);
}

PanelWidget PanelModel::widgetFromXml (const juce::XmlElement& e)
{
    PanelWidget wd;
    wd.id = e.getIntAttribute ("id"); wd.type = (WType) juce::jlimit (0, (int) WType::Num - 1, e.getIntAttribute ("t"));
    wd.moduleCardNode = e.getIntAttribute ("moduleCardNode", -1);
    wd.r = { e.getIntAttribute ("x"), e.getIntAttribute ("y"), e.getIntAttribute ("w"), e.getIntAttribute ("h") };
    wd.label = e.getStringAttribute ("label"); wd.colour = juce::Colour::fromString (e.getStringAttribute ("col", "ff4fd1c5"));
    wd.showValue = e.getIntAttribute ("sv", 1) != 0;
    wd.textColour = juce::Colour::fromString (e.getStringAttribute ("tcol", "ffd8dde4"));
    wd.style = e.getIntAttribute ("st", 0);
    wd.fontSize = (float) e.getDoubleAttribute ("fs", 12.0);
    wd.showLabel = e.getIntAttribute ("sl", 1) != 0;
    wd.locked = e.getIntAttribute ("lk", 0) != 0;
    wd.tooltip = e.getStringAttribute ("tip");
    for (int i = 0; i < 2; ++i)
    {
        const juce::String k = "b" + juce::String (i);
        wd.b[i].kind = e.getIntAttribute (k + "k"); wd.b[i].macro = e.getIntAttribute (k + "m");
        wd.b[i].node = e.getIntAttribute (k + "n", -1); wd.b[i].param = e.getIntAttribute (k + "p");
        wd.b[i].lo = (float) e.getDoubleAttribute (k + "lo", 0.0); wd.b[i].hi = (float) e.getDoubleAttribute (k + "hi", 1.0);
        wd.b[i].curve = (float) e.getDoubleAttribute (k + "cv", 0.0); wd.b[i].inv = e.getIntAttribute (k + "inv", 0) != 0;
        wd.b[i].steps = e.getIntAttribute (k + "stp", 0);
    }
    wd.page = e.getIntAttribute ("pg", 0);
    wd.tabGroup = juce::jmax (0, e.getIntAttribute ("tg", 0));
    wd.tabIndex = juce::jmax (0, e.getIntAttribute ("ti", 0));
    if (wd.type == WType::PageTabs && e.hasAttribute ("tabs")) wd.tabNames.addTokens (e.getStringAttribute ("tabs"), "|", "");
    for (auto& tabName : wd.tabNames) tabName = tabName.trim();
    wd.tabNames.removeEmptyStrings();
    if (wd.type == WType::PageTabs && ! wd.tabNames.isEmpty()) wd.tabIndex = juce::jlimit (0, wd.tabNames.size() - 1, wd.tabIndex);
    wd.anchorX = juce::jlimit (0, 3, e.getIntAttribute ("ax", 0));
    wd.anchorY = juce::jlimit (0, 3, e.getIntAttribute ("ay", 0));
    wd.minWidth = juce::jlimit (8, 2400, e.getIntAttribute ("minw", 8));
    wd.minHeight = juce::jlimit (6, 1600, e.getIntAttribute ("minh", 6));
    wd.maxWidth = juce::jlimit (wd.minWidth, 2400, e.getIntAttribute ("maxw", 2400));
    wd.maxHeight = juce::jlimit (wd.minHeight, 1600, e.getIntAttribute ("maxh", 1600));
    wd.note = e.getIntAttribute ("note", 36);
    wd.frames = e.getIntAttribute ("fr", 0);
    wd.glideMs = e.getIntAttribute ("gl", 250);
    wd.imageData = e.getStringAttribute ("img");
    if (wd.type == WType::Label && ! e.hasAttribute ("fs")) wd.fontSize = juce::jlimit (10.0f, 64.0f, (float) wd.r.getHeight() * 0.7f);
    return wd;
}

std::set<int> PanelModel::placedModules() const
{
    std::set<int> result;
    for (const auto& widget : widgets)
    {
        if (widget.moduleCardNode < 0) continue;
        if (widget.type == WType::Group) result.insert (widget.moduleCardNode);
        if (widget.type == WType::ModuleView && widget.b[0].kind == 2 && widget.b[0].node >= 0)
            result.insert (widget.b[0].node);
    }
    return result;
}

bool PanelModel::layoutLocked (const PanelWidget& widget) const noexcept
{
    if (widget.locked) return true;
    if (widget.type == WType::Group) return false;
    // Module cards use geometric membership, as in the code-badge lookup.
    for (const auto& group : widgets)
        if (group.type == WType::Group && group.locked && group.r.contains (widget.r.getCentre()) && onPage (group))
            return true;
    return false;
}

bool PanelModel::onPage (const PanelWidget& panelWidget) const noexcept
{
    const PanelWidget* current = &panelWidget;
    for (size_t depth = 0; depth <= widgets.size(); ++depth)
    {
        if (current->page > 0 && ! pages.isEmpty() && current->page != currentPage + 1) return false;
        if (current->tabGroup <= 0) return true;
        const auto* tabs = find (current->tabGroup);
        if (tabs == nullptr || tabs->type != WType::PageTabs) return true; // stale tab assignment: keep controls visible
        if (current->tabIndex != tabs->tabIndex) return false;
        current = tabs;
    }
    return true; // break accidental cyclic tab nesting safely
}

std::unique_ptr<juce::XmlElement> PanelModel::toXml() const
{
    auto x = std::make_unique<juce::XmlElement> ("SGPanel");
    x->setAttribute ("cardLinks", true);
    x->setAttribute ("w", w); x->setAttribute ("h", h); x->setAttribute ("grid", grid);
    x->setAttribute ("bg", bg.toString()); x->setAttribute ("title", title); x->setAttribute ("next", nextId);
    if (observedModules)
    {
        juce::StringArray ids;
        for (int id : *observedModules) ids.add (juce::String (id));
        x->setAttribute ("observedModules", ids.joinIntoString (","));
    }
    for (auto& wd : widgets) widgetToXml (wd, *x->createNewChildElement ("W"));
    if (! pages.isEmpty()) { x->setAttribute ("pages", pages.joinIntoString ("|")); x->setAttribute ("page", currentPage); }
    if (theme != 0) x->setAttribute ("theme", theme);
    for (auto& [slot, vals] : snapshots)
    {
        auto* se = x->createNewChildElement ("SNAP");
        se->setAttribute ("slot", slot);
        juce::String v;
        for (auto& [id, a] : vals) v << id << ":" << a[0] << ":" << a[1] << " ";
        se->setAttribute ("v", v.trim());
    }
    return x;
}

void PanelModel::fromXml (const juce::XmlElement& x)
{
    w = x.getIntAttribute ("w", 960); h = x.getIntAttribute ("h", 560); grid = juce::jlimit (2, 64, x.getIntAttribute ("grid", 8));
    bg = juce::Colour::fromString (x.getStringAttribute ("bg", "ff15181e"));
    title = x.getStringAttribute ("title"); nextId = x.getIntAttribute ("next", 1);
    widgets.clear();
    observedModules.reset();
    if (x.hasAttribute ("observedModules"))
    {
        observedModules.emplace();
        juce::StringArray ids;
        ids.addTokens (x.getStringAttribute ("observedModules"), ",", {});
        for (const auto& id : ids) if (id.getIntValue() > 0) observedModules->insert (id.getIntValue());
    }
    pages.clear(); snapshots.clear();
    theme = juce::jlimit (0, 4, x.getIntAttribute ("theme", 0));
    if (x.hasAttribute ("pages")) pages.addTokens (x.getStringAttribute ("pages"), "|", "");
    pages.removeEmptyStrings();
    currentPage = juce::jlimit (0, juce::jmax (0, pages.size() - 1), x.getIntAttribute ("page", 0));
    for (auto* se : x.getChildWithTagNameIterator ("SNAP"))
    {
        auto& m = snapshots[se->getIntAttribute ("slot")];
        juce::StringArray toks; toks.addTokens (se->getStringAttribute ("v"), " ", "");
        for (auto& t : toks)
        {
            juce::StringArray q; q.addTokens (t, ":", "");
            if (q.size() == 3) m[q[0].getIntValue()] = { (float) q[1].getDoubleValue(), (float) q[2].getDoubleValue() };
        }
    }
    for (auto* e : x.getChildWithTagNameIterator ("W"))
    {
        widgets.push_back (widgetFromXml (*e));
        nextId = std::max (nextId, widgets.back().id + 1);
    }
    if (x.getBoolAttribute ("cardLinks", false)) return;
    // Older generated cards put the first bound control immediately after the frame.
    for (auto& card : widgets)
    {
        if (card.moduleCardNode >= 0) continue;
        if (card.type == WType::ModuleView && card.showLabel && card.b[0].kind == 2)
            card.moduleCardNode = card.b[0].node;
        if (card.type != WType::Group || card.label.isEmpty()) continue;
        if (const auto* first = find (card.id + 1); first && first->page == card.page
            && first->tabGroup == card.tabGroup && first->b[0].kind == 2
            && first->colour == card.colour && card.r.contains (first->r)
            && first->r.getX() == card.r.getX() + 8
            && (first->r.getY() == card.r.getY() + 29 || first->r.getY() == card.r.getY() + 30))
            card.moduleCardNode = first->b[0].node;
    }
}

//==============================================================================
// drawing
static void drawKnobStyle (juce::Graphics& g, juce::Rectangle<float> r, float norm, juce::Colour c, bool bip, int style)
{
    const float d = std::min (r.getWidth(), r.getHeight());
    auto k = r.withSizeKeepingCentre (d, d).reduced (d * 0.06f);
    const auto ctr = k.getCentre();
    const float rad = k.getWidth() * 0.5f;
    const float a0 = -2.4f, a1 = 2.4f;
    const float ang = a0 + (a1 - a0) * norm;
    const float start = bip ? 0.0f : a0;
    auto arcPath = [&] (float rr, float from, float to) { juce::Path p; p.addCentredArc (ctr.x, ctr.y, rr, rr, 0, from, to, true); return p; };
    const juce::PathStrokeType::JointStyle js = juce::PathStrokeType::curved;
    const auto cap = juce::PathStrokeType::rounded;
    switch (style)
    {
        case 1:   // arc: thin ring, value text lives in the centre area
        {
            g.setColour (juce::Colour (0xff252a35)); g.strokePath (arcPath (rad * 0.88f, a0, a1), juce::PathStrokeType (rad * 0.16f, js, cap));
            g.setColour (c); g.strokePath (arcPath (rad * 0.88f, std::min (start, ang), std::max (start, ang)), juce::PathStrokeType (rad * 0.16f, js, cap));
            g.setColour (juce::Colours::white);
            g.fillEllipse (juce::Rectangle<float> (rad * 0.2f, rad * 0.2f).withCentre ({ ctr.x + std::sin (ang) * rad * 0.88f, ctr.y - std::cos (ang) * rad * 0.88f }));
            break;
        }
        case 2:   // vintage: ticks + skirted cap with a pointer dot
        {
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            for (int i = 0; i <= 10; ++i)
            {
                const float a = a0 + (a1 - a0) * (float) i / 10.0f;
                const float r0 = rad * 0.86f, r1 = rad * (i % 5 == 0 ? 1.0f : 0.95f);
                g.drawLine (ctr.x + std::sin (a) * r0, ctr.y - std::cos (a) * r0, ctr.x + std::sin (a) * r1, ctr.y - std::cos (a) * r1, 1.0f);
            }
            auto cap0 = k.reduced (rad * 0.2f);
            g.setColour (juce::Colours::black.withAlpha (0.45f)); g.fillEllipse (cap0.translated (0, rad * 0.05f));
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff4a4f58), cap0.getX(), cap0.getY(), juce::Colour (0xff17191d), cap0.getRight(), cap0.getBottom(), false));
            g.fillEllipse (cap0);
            auto cap1 = cap0.reduced (rad * 0.12f);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3f48), cap1.getX(), cap1.getY(), juce::Colour (0xff22252b), cap1.getRight(), cap1.getBottom(), false));
            g.fillEllipse (cap1);
            g.setColour (c);
            g.fillEllipse (juce::Rectangle<float> (rad * 0.14f, rad * 0.14f).withCentre ({ ctr.x + std::sin (ang) * rad * 0.48f, ctr.y - std::cos (ang) * rad * 0.48f }));
            break;
        }
        case 5:   // ring: thin outline ring, glowing value arc, dot
        {
            g.setColour (juce::Colour (0xff303a45)); g.strokePath (arcPath (rad * 0.9f, a0, a1), juce::PathStrokeType (rad * 0.05f, js, cap));
            const auto arc = arcPath (rad * 0.9f, std::min (start, ang), std::max (start, ang));
            g.setColour (c.withAlpha (0.18f)); g.strokePath (arc, juce::PathStrokeType (rad * 0.22f, js, cap));
            g.setColour (c); g.strokePath (arc, juce::PathStrokeType (rad * 0.07f, js, cap));
            g.setColour (juce::Colour (0xff151a22)); g.fillEllipse (k.reduced (rad * 0.3f));
            g.setColour (c);
            g.fillEllipse (juce::Rectangle<float> (rad * 0.16f, rad * 0.16f).withCentre ({ ctr.x + std::sin (ang) * rad * 0.52f, ctr.y - std::cos (ang) * rad * 0.52f }));
            break;
        }
        case 6:   // stepped: 11 detent marks, lit up to the value, bold pointer
        {
            for (int i = 0; i <= 10; ++i)
            {
                const float a = a0 + (a1 - a0) * (float) i / 10.0f;
                const bool lit = (float) i / 10.0f <= norm + 0.001f;
                g.setColour (lit ? c : juce::Colour (0xff3a4450));
                g.fillEllipse (juce::Rectangle<float> (rad * 0.12f, rad * 0.12f).withCentre ({ ctr.x + std::sin (a) * rad * 0.94f, ctr.y - std::cos (a) * rad * 0.94f }));
            }
            auto capR = k.reduced (rad * 0.24f);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2e3540), capR.getX(), capR.getY(), juce::Colour (0xff181c23), capR.getX(), capR.getBottom(), false));
            g.fillEllipse (capR);
            g.setColour (juce::Colour (0xff303a45)); g.drawEllipse (capR, 1.0f);
            g.setColour (juce::Colours::white);
            g.drawLine (ctr.x, ctr.y, ctr.x + std::sin (ang) * rad * 0.66f, ctr.y - std::cos (ang) * rad * 0.66f, std::max (2.0f, rad * 0.1f));
            break;
        }
        case 7:   // flat pointer: solid flat disc in the accent tint, a thick pointer
        {
            g.setColour (juce::Colour (0xff202731)); g.fillEllipse (k.reduced (rad * 0.08f));
            g.setColour (c.withAlpha (0.18f)); g.fillEllipse (k.reduced (rad * 0.08f));
            g.setColour (c.withAlpha (0.6f)); g.drawEllipse (k.reduced (rad * 0.08f), 1.2f);
            g.setColour (c);
            g.drawLine (ctr.x + std::sin (ang) * rad * 0.2f, ctr.y - std::cos (ang) * rad * 0.2f, ctr.x + std::sin (ang) * rad * 0.8f, ctr.y - std::cos (ang) * rad * 0.8f, std::max (2.5f, rad * 0.14f));
            break;
        }
        case 3:   // mini: flat disc
        {
            g.setColour (juce::Colour (0xff22262e)); g.fillEllipse (k.reduced (rad * 0.1f));
            g.setColour (c); g.strokePath (arcPath (rad * 0.9f, std::min (start, ang), std::max (start, ang)), juce::PathStrokeType (rad * 0.1f, js, cap));
            g.setColour (juce::Colours::white);
            g.drawLine (ctr.x, ctr.y, ctr.x + std::sin (ang) * rad * 0.7f, ctr.y - std::cos (ang) * rad * 0.7f, std::max (1.2f, rad * 0.08f));
            break;
        }
        default:
            drawRotaryControl (g, k, norm, bip ? 0.5f : 0.0f, a0, a1, c, false);
            break;
    }
}

static float outputLevel (const PanelDesigner& d, const juce::Rectangle<float>&)
{
    float buf[1024]; d.proc.engine.outputRing.readLatest (buf, 1024);
    float pk = 0; for (float v : buf) pk = std::max (pk, std::abs (v));
    return pk;
}

void PanelCanvas::drawWidget (juce::Graphics& g, const PanelWidget& w, bool selected) const
{
    auto r = w.r.toFloat();
    const auto c = w.colour;
    const auto tc = w.textColour;
    const float n0 = w.b[0].kind == 3 ? owner.getNorm (w.b[0]) : owner.ctrlGet (w, 0);
    const float fs = juce::jlimit (6.0f, 96.0f, w.fontSize);
    const bool lab = w.showLabel && w.label.isNotEmpty();
    g.setFont (uiFont (fs, true));
    switch (w.type)
    {
        case WType::Knob:
        {
            auto rr = r;
            juce::Rectangle<float> labR, val;
            if (lab) labR = rr.removeFromBottom (fs + 6.0f);
            if (w.showValue && w.style != 1) val = rr.removeFromBottom (fs + 3.0f);
            if (w.style == 4)
            {
                // image strip skin: the frames of a vertical (or horizontal) filmstrip, picked by the value
                const auto img = owner.imageFor (w);
                if (img.isValid())
                {
                    const bool vertical = img.getHeight() >= img.getWidth();
                    const int fw = vertical ? img.getWidth() : (w.frames > 0 ? img.getWidth() / w.frames : img.getHeight());
                    const int fh = vertical ? (w.frames > 0 ? img.getHeight() / w.frames : img.getWidth()) : img.getHeight();
                    const int nf = juce::jmax (1, vertical ? img.getHeight() / juce::jmax (1, fh) : img.getWidth() / juce::jmax (1, fw));
                    const int f = juce::jlimit (0, nf - 1, juce::roundToInt (n0 * (float) (nf - 1)));
                    const auto dst = rr.withSizeKeepingCentre (juce::jmin (rr.getWidth(), rr.getHeight()), juce::jmin (rr.getWidth(), rr.getHeight()));
                    g.drawImage (img, (int) dst.getX(), (int) dst.getY(), (int) dst.getWidth(), (int) dst.getHeight(),
                                 vertical ? 0 : f * fw, vertical ? f * fh : 0, fw, fh);
                }
                else
                {
                    drawKnobStyle (g, rr, n0, c, owner.isBipolar (w.b[0]), 0);
                    g.setColour (col::warn); g.setFont (uiFont (9.0f)); g.drawText ("no image", rr, juce::Justification::topRight);
                }
            }
            else drawKnobStyle (g, rr, n0, c, owner.isBipolar (w.b[0]), w.style);
            if (lab) { g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centred, true); }
            if (w.showValue)
            {
                g.setColour (c); g.setFont (monoFont (std::max (8.0f, fs - 1.0f)));
                g.drawText (owner.valueText (w.b[0]), w.style == 1 ? rr : val, juce::Justification::centred, true);
            }
            break;
        }
        case WType::SliderH:
        case WType::SliderV:
        {
            const bool h = w.type == WType::SliderH;
            auto rr = r;
            juce::Rectangle<float> labR;
            if (lab || w.showValue) labR = h ? rr.removeFromTop (fs + 5.0f) : rr.removeFromBottom (fs + 5.0f);
            const float th = w.style == 1 ? 3.0f : w.style == 2 ? std::min (h ? rr.getHeight() : rr.getWidth(), 22.0f) : w.style == 3 ? 4.0f : 8.0f;
            if (w.style == 3)   // scale: tick marks along the travel
            {
                auto tr0 = h ? rr.withSizeKeepingCentre (rr.getWidth() - 8.0f, rr.getHeight()) : rr.withSizeKeepingCentre (rr.getWidth(), rr.getHeight() - 8.0f);
                for (int i = 0; i <= 10; ++i)
                {
                    const float t = (float) i / 10.0f, len = i % 5 == 0 ? 7.0f : 4.0f;
                    g.setColour (juce::Colour (0xff9ba9b9).withAlpha (i % 5 == 0 ? 0.6f : 0.35f));
                    if (h) g.fillRect (tr0.getX() + tr0.getWidth() * t - 0.5f, tr0.getCentreY() + 7.0f, 1.0f, len);
                    else   g.fillRect (tr0.getCentreX() + 7.0f, tr0.getBottom() - tr0.getHeight() * t - 0.5f, len, 1.0f);
                }
            }
            auto track = h ? rr.withSizeKeepingCentre (rr.getWidth() - 8.0f, th) : rr.withSizeKeepingCentre (th, rr.getHeight() - 8.0f);
            const bool bip = owner.isBipolar (w.b[0]);
            g.setColour (juce::Colour (0xff22262e)); g.fillRoundedRectangle (track, th * 0.5f);
            juce::Rectangle<float> fill;
            if (bip)
            {
                if (h) { const float cx = track.getCentreX(), x = track.getX() + track.getWidth() * n0; fill = { std::min (cx, x), track.getY(), std::abs (x - cx), track.getHeight() }; }
                else   { const float cy = track.getCentreY(), y = track.getBottom() - track.getHeight() * n0; fill = { track.getX(), std::min (cy, y), track.getWidth(), std::abs (y - cy) }; }
            }
            else fill = h ? track.withWidth (track.getWidth() * n0) : track.withTop (track.getBottom() - track.getHeight() * n0);
            g.setGradientFill (juce::ColourGradient (c.darker (0.4f), track.getX(), track.getBottom(), c, track.getRight(), track.getY(), false));
            g.fillRoundedRectangle (fill, th * 0.5f);
            const auto thumb = h ? juce::Point<float> (track.getX() + track.getWidth() * n0, track.getCentreY()) : juce::Point<float> (track.getCentreX(), track.getBottom() - track.getHeight() * n0);
            if (w.style == 0) { g.setColour (c.withAlpha (0.3f)); g.fillEllipse (thumb.x - 10, thumb.y - 10, 20, 20); g.setColour (juce::Colours::white); g.fillEllipse (thumb.x - 6, thumb.y - 6, 12, 12); }
            else if (w.style == 3)
            {
                auto capR = h ? juce::Rectangle<float> (12.0f, 20.0f).withCentre (thumb) : juce::Rectangle<float> (24.0f, 12.0f).withCentre (thumb);
                g.setColour (juce::Colour (0xff202731)); g.fillRoundedRectangle (capR, 3.0f);
                g.setColour (c); g.drawRoundedRectangle (capR, 3.0f, 1.4f);
                h ? g.fillRect (capR.withSizeKeepingCentre (2.0f, capR.getHeight() - 6.0f)) : g.fillRect (capR.withSizeKeepingCentre (capR.getWidth() - 6.0f, 2.0f));
            }
            else if (w.style == 1)
            {
                auto cap = h ? juce::Rectangle<float> (10.0f, 22.0f).withCentre (thumb) : juce::Rectangle<float> (26.0f, 12.0f).withCentre (thumb);
                g.setColour (juce::Colour (0xff3a3f48)); g.fillRoundedRectangle (cap, 3.0f);
                g.setColour (c); h ? g.fillRect (cap.withSizeKeepingCentre (2.0f, cap.getHeight() - 4.0f)) : g.fillRect (cap.withSizeKeepingCentre (cap.getWidth() - 4.0f, 2.0f));
            }
            else if (w.showValue)
            {
                g.setColour (juce::Colours::white); g.setFont (monoFont (std::max (8.0f, fs - 1.0f)));
                g.drawText (owner.valueText (w.b[0]), track, juce::Justification::centred, true);
            }
            g.setFont (uiFont (fs, true));
            if (lab) { g.setColour (tc); g.drawText (w.label, labR, h ? juce::Justification::centredLeft : juce::Justification::centred, true); }
            if (w.showValue && w.style != 2)
            {
                g.setColour (c); g.setFont (monoFont (std::max (8.0f, fs - 1.0f)));
                g.drawText (owner.valueText (w.b[0]), labR, h ? juce::Justification::centredRight : (lab ? juce::Justification::centredTop : juce::Justification::centred), true);
            }
            break;
        }
        case WType::Toggle:
        {
            auto rr = r;
            const bool on = n0 > 0.5f;
            if (w.style == 1)
            {
                auto box = rr.removeFromLeft (rr.getHeight()).reduced (rr.getHeight() * 0.18f);
                g.setColour (on ? c : juce::Colour (0xff22262e)); g.fillRoundedRectangle (box, 3.0f);
                g.setColour (c.withAlpha (0.7f)); g.drawRoundedRectangle (box, 3.0f, 1.2f);
                if (on) { juce::Path tick; tick.startNewSubPath (box.getX() + box.getWidth() * 0.22f, box.getCentreY()); tick.lineTo (box.getX() + box.getWidth() * 0.42f, box.getBottom() - box.getHeight() * 0.25f); tick.lineTo (box.getRight() - box.getWidth() * 0.2f, box.getY() + box.getHeight() * 0.25f);
                          g.setColour (juce::Colours::black.withAlpha (0.8f)); g.strokePath (tick, juce::PathStrokeType (2.0f)); }
                if (lab) { g.setColour (tc); g.drawText (w.label, rr.reduced (6.0f, 0.0f), juce::Justification::centredLeft, true); }
            }
            else if (w.style == 3)   // power button: round, power symbol, glows when on
            {
                const float d = std::min (rr.getHeight(), rr.getWidth()) - 2.0f;
                auto b = rr.removeFromLeft (d + 2.0f).withSizeKeepingCentre (d, d);
                if (on) { g.setColour (c.withAlpha (0.22f)); g.fillEllipse (b.expanded (3.0f)); }
                g.setColour (juce::Colour (0xff202731)); g.fillEllipse (b);
                g.setColour (on ? c : juce::Colour (0xff303a45)); g.drawEllipse (b, 1.4f);
                juce::Path pw; const float pr = d * 0.24f;
                pw.addCentredArc (b.getCentreX(), b.getCentreY(), pr, pr, 0.0f, 0.6f, juce::MathConstants<float>::twoPi - 0.6f, true);
                pw.startNewSubPath (b.getCentreX(), b.getCentreY() - pr * 1.25f); pw.lineTo (b.getCentreX(), b.getCentreY() - pr * 0.2f);
                g.setColour (on ? c : juce::Colour (0xff9ba9b9)); g.strokePath (pw, juce::PathStrokeType (std::max (1.5f, d * 0.07f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                if (lab) { g.setColour (tc); g.drawText (w.label, rr.reduced (8.0f, 0.0f), juce::Justification::centredLeft, true); }
            }
            else if (w.style == 4)   // LED button: flat key with an LED strip at the top
            {
                auto b = rr.reduced (1.0f);
                g.setColour (juce::Colour (0xff202731)); g.fillRoundedRectangle (b, 5.0f);
                g.setColour (on ? c.withAlpha (0.6f) : juce::Colour (0xff303a45)); g.drawRoundedRectangle (b, 5.0f, 1.0f);
                auto led = b.reduced (8.0f, 0.0f).removeFromTop (4.0f).translated (0.0f, 4.0f);
                if (on) { g.setColour (c.withAlpha (0.3f)); g.fillRoundedRectangle (led.expanded (2.0f), 3.0f); }
                g.setColour (on ? c : juce::Colour (0xff3a4450)); g.fillRoundedRectangle (led, 2.0f);
                g.setColour (on ? col::text : tc.withAlpha (0.8f)); g.drawText (w.label, b.withTrimmedTop (6.0f), juce::Justification::centred, true);
            }
            else if (w.style == 2)
            {
                g.setColour (on ? c : juce::Colour (0xff262a32)); g.fillRoundedRectangle (rr.reduced (1.0f), 6.0f);
                g.setColour (on ? c.brighter (0.3f) : col::outline); g.drawRoundedRectangle (rr.reduced (1.0f), 6.0f, 1.2f);
                g.setColour (on ? juce::Colours::black : tc); g.drawText (w.label, rr, juce::Justification::centred, true);
            }
            else
            {
                const float pw = std::min (46.0f, rr.getWidth() * 0.5f), ph = std::min (22.0f, rr.getHeight());
                auto pill = rr.removeFromLeft (pw).withSizeKeepingCentre (pw, ph);
                g.setColour (on ? c : juce::Colour (0xff252a35)); g.fillRoundedRectangle (pill, ph * 0.5f);
                g.setColour (juce::Colours::white); g.fillEllipse (on ? pill.getRight() - ph + 2.0f : pill.getX() + 2.0f, pill.getY() + 2.0f, ph - 4.0f, ph - 4.0f);
                if (lab) { g.setColour (tc); g.drawText (w.label, rr.reduced (8.0f, 0.0f), juce::Justification::centredLeft, true); }
            }
            break;
        }
        case WType::Button:
        {
            const bool on = n0 > 0.5f;
            auto rr = r.reduced (1.0f);
            if (w.style == 2 || w.style == 3)   // outline / pill
            {
                const float cr = w.style == 3 ? rr.getHeight() * 0.5f : 5.0f;
                g.setColour (on ? c.withAlpha (0.28f) : juce::Colours::transparentBlack); g.fillRoundedRectangle (rr, cr);
                if (w.style == 3 && ! on) { g.setColour (juce::Colour (0xff202731)); g.fillRoundedRectangle (rr, cr); }
                g.setColour (on ? c : c.withAlpha (0.65f)); g.drawRoundedRectangle (rr, cr, 1.3f);
                g.setColour (on ? col::text : c); g.drawText (w.label, rr, juce::Justification::centred, true);
                break;
            }
            g.setGradientFill (juce::ColourGradient (on ? c.brighter (0.2f) : juce::Colour (0xff30353e), rr.getX(), rr.getY(), on ? c.darker (0.3f) : juce::Colour (0xff1d2026), rr.getX(), rr.getBottom(), false));
            g.fillRoundedRectangle (rr, 5.0f);
            g.setColour (on ? c.brighter (0.4f) : juce::Colours::black.withAlpha (0.6f)); g.drawRoundedRectangle (rr, 5.0f, 1.0f);
            if (on) { g.setColour (c.withAlpha (0.25f)); g.drawRoundedRectangle (rr.expanded (2.0f), 7.0f, 2.0f); }
            g.setColour (on ? juce::Colours::black : tc); g.drawText (w.label, rr, juce::Justification::centred, true);
            break;
        }
        case WType::LED:
        {
            float v = n0;
            if (w.b[0].kind == 3) v = juce::jlimit (0.0f, 1.0f, v * 4.0f);
            auto rr = r;
            const float d = std::min (rr.getHeight(), 18.0f);
            juce::Rectangle<float> led;
            if (w.style == 2) led = rr.removeFromLeft (std::max (d, rr.getWidth() * 0.4f)).withSizeKeepingCentre (std::max (d, rr.getWidth() * 0.4f) - 4.0f, d * 0.5f);
            else led = rr.removeFromLeft (d + 4.0f).withSizeKeepingCentre (d, d);
            const auto lit = c.withMultipliedBrightness (0.25f + 0.75f * v);
            if (v > 0.05f) { g.setGradientFill (juce::ColourGradient (c.withAlpha (0.55f * v), led.getCentreX(), led.getCentreY(), c.withAlpha (0.0f), led.getCentreX() + d * 1.4f, led.getCentreY(), true)); g.fillEllipse (led.expanded (d * 0.9f)); }
            g.setColour (v > 0.05f ? lit : juce::Colour (0xff2a2d33));
            if (w.style == 0) g.fillEllipse (led); else g.fillRoundedRectangle (led, 2.0f);
            g.setColour (juce::Colours::white.withAlpha (0.25f + 0.4f * v));
            if (w.style == 0) g.fillEllipse (led.reduced (d * 0.3f).translated (-d * 0.1f, -d * 0.1f));
            g.setColour (juce::Colours::black.withAlpha (0.6f));
            if (w.style == 0) g.drawEllipse (led, 1.0f); else g.drawRoundedRectangle (led, 2.0f, 1.0f);
            if (lab) { g.setColour (tc); g.drawText (w.label, rr.reduced (6.0f, 0.0f), juce::Justification::centredLeft, true); }
            break;
        }
        case WType::Dropdown:
        {
            auto rr = r;
            juce::Rectangle<float> labR;
            if (lab) labR = rr.removeFromTop (fs + 5.0f);
            if (w.style == 1)   // segmented: one segment per choice, the current one lit
            {
                const auto items = owner.choicesFor (w.b[0]);
                const int n = juce::jmax (1, items.size());
                const int cur = juce::roundToInt (n0 * (float) juce::jmax (1, n - 1));
                auto box = rr.reduced (0.0f, 1.0f);
                g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (box, 5.0f);
                g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (box, 5.0f, 1.0f);
                const float sw = box.getWidth() / (float) n;
                g.setFont (uiFont (fs));
                for (int i = 0; i < n; ++i)
                {
                    auto seg = juce::Rectangle<float> (box.getX() + sw * (float) i, box.getY(), sw, box.getHeight()).reduced (2.0f);
                    if (i == cur) { g.setColour (c.withAlpha (0.25f)); g.fillRoundedRectangle (seg, 4.0f); g.setColour (c); g.drawRoundedRectangle (seg, 4.0f, 1.0f); }
                    else if (i > 0) { g.setColour (juce::Colour (0xff303a45)); g.fillRect (seg.getX() - 2.0f, seg.getY() + 4.0f, 1.0f, seg.getHeight() - 8.0f); }
                    g.setColour (i == cur ? col::text : juce::Colour (0xff9ba9b9));
                    g.drawFittedText (items.isEmpty() ? juce::String ("--") : items[i], seg.toNearestInt(), juce::Justification::centred, 1, 0.7f);
                }
                if (lab) { g.setFont (uiFont (fs, true)); g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centredLeft, true); }
                break;
            }
            auto box = rr.reduced (0.0f, 1.0f);
            g.setColour (juce::Colour (0xff1c1f25)); g.fillRoundedRectangle (box, 5.0f);
            g.setColour (c.withAlpha (0.6f)); g.drawRoundedRectangle (box, 5.0f, 1.0f);
            juce::Path tri; const float ax = box.getRight() - 14.0f, ay = box.getCentreY();
            tri.addTriangle (ax - 5.0f, ay - 3.0f, ax + 5.0f, ay - 3.0f, ax, ay + 3.0f);
            g.setColour (c); g.fillPath (tri);
            g.setColour (col::text); g.setFont (uiFont (fs + 1.0f));
            g.drawText (owner.valueText (w.b[0]), box.reduced (10.0f, 0.0f).withTrimmedRight (16.0f), juce::Justification::centredLeft, true);
            if (lab) { g.setFont (uiFont (fs, true)); g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centredLeft, true); }
            break;
        }
        case WType::NumberBox:
        {
            auto rr = r;
            juce::Rectangle<float> labR;
            if (lab) labR = rr.removeFromTop (fs + 5.0f);
            g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (rr, 4.0f);
            g.setColour (c.withAlpha (0.35f)); g.drawRoundedRectangle (rr, 4.0f, 1.0f);
            g.setColour (c.withAlpha (0.18f)); g.fillRect (rr.withWidth (rr.getWidth() * n0).reduced (0.0f, rr.getHeight() * 0.42f).withY (rr.getBottom() - 3.0f).withHeight (2.0f));
            g.setColour (c); g.setFont (monoFont (juce::jlimit (9.0f, 40.0f, rr.getHeight() * 0.5f)));
            g.drawText (owner.valueText (w.b[0]), rr, juce::Justification::centred, true);
            if (lab) { g.setFont (uiFont (fs, true)); g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centred, true); }
            break;
        }
        case WType::LCD:
        {
            auto rr = r;
            g.setColour (juce::Colour (0xff0a0d0b)); g.fillRoundedRectangle (rr, 6.0f);
            auto scr = rr.reduced (5.0f);
            g.setGradientFill (juce::ColourGradient (c.withMultipliedBrightness (0.18f), scr.getX(), scr.getY(), c.withMultipliedBrightness (0.08f), scr.getX(), scr.getBottom(), false));
            g.fillRoundedRectangle (scr, 3.0f);
            g.setColour (juce::Colours::black.withAlpha (0.18f));
            for (float y = scr.getY(); y < scr.getBottom(); y += 3.0f) g.drawHorizontalLine ((int) y, scr.getX(), scr.getRight());
            auto top = scr.reduced (8.0f, 4.0f);
            if (lab) { g.setColour (c.withAlpha (0.75f)); g.setFont (monoFont (fs)); g.drawText (w.label.toUpperCase(), top.removeFromTop (fs + 4.0f), juce::Justification::centredLeft, true); }
            const auto txt = w.b[0].kind == 0 ? juce::String ("--") : owner.valueText (w.b[0]);
            g.setFont (monoFont (juce::jlimit (10.0f, 60.0f, top.getHeight() * 0.8f)));
            g.setColour (c.withAlpha (0.25f)); g.drawText (txt, top.translated (1.0f, 1.0f), juce::Justification::centredRight, true);
            g.setColour (c); g.drawText (txt, top, juce::Justification::centredRight, true);
            break;
        }
        case WType::XYPad:
        {
            auto rr = r;
            juce::Rectangle<float> labR;
            if (lab || w.showValue) labR = rr.removeFromBottom (fs + 5.0f);
            g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (rr, 8.0f);
            g.setColour (c.withAlpha (0.12f));
            for (int i = 1; i < 4; ++i)
            {
                g.drawVerticalLine ((int) (rr.getX() + rr.getWidth() * (float) i / 4.0f), rr.getY(), rr.getBottom());
                g.drawHorizontalLine ((int) (rr.getY() + rr.getHeight() * (float) i / 4.0f), rr.getX(), rr.getRight());
            }
            const float x = rr.getX() + n0 * rr.getWidth(), y = rr.getBottom() - owner.ctrlGet (w, 1) * rr.getHeight();
            g.setColour (c.withAlpha (0.35f)); g.drawVerticalLine ((int) x, rr.getY(), rr.getBottom()); g.drawHorizontalLine ((int) y, rr.getX(), rr.getRight());
            g.setGradientFill (juce::ColourGradient (c.withAlpha (0.6f), x, y, c.withAlpha (0.0f), x + 30.0f, y, true));
            g.fillEllipse (x - 30, y - 30, 60, 60);
            g.setColour (juce::Colours::white); g.fillEllipse (x - 7, y - 7, 14, 14);
            g.setColour (c); g.drawRoundedRectangle (rr, 8.0f, 1.2f);
            if (lab) { g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centredLeft, true); }
            if (w.showValue) { g.setColour (c); g.setFont (monoFont (std::max (8.0f, fs - 1.5f))); g.drawText (owner.valueText (w.b[0]) + " / " + owner.valueText (w.b[1]), labR, juce::Justification::centredRight, true); }
            break;
        }
        case WType::Wheel:
        {
            auto rr = r;
            juce::Rectangle<float> labR;
            if (lab) labR = rr.removeFromBottom (fs + 5.0f);
            g.setColour (juce::Colour (0xff0e1013)); g.fillRoundedRectangle (rr, 6.0f);
            auto wh = rr.reduced (5.0f);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1b1e23), wh.getX(), wh.getY(), juce::Colour (0xff1b1e23), wh.getX(), wh.getBottom(), false));
            g.fillRoundedRectangle (wh, 4.0f);
            // ridges scroll with the value (cylinder illusion)
            const float off = n0 * 40.0f;
            for (float yy = -1.0f; yy <= 1.0f; yy += 0.08f)
            {
                const float t = yy + std::fmod (off, 8.0f) * 0.01f;
                if (t < -1.0f || t > 1.0f) continue;
                const float py = wh.getCentreY() + std::sin (t * 1.4f) * wh.getHeight() * 0.5f;
                g.setColour (juce::Colours::white.withAlpha (0.05f + 0.12f * std::cos (t * 1.4f)));
                g.drawHorizontalLine ((int) py, wh.getX() + 2.0f, wh.getRight() - 2.0f);
            }
            const float py = wh.getBottom() - n0 * wh.getHeight();
            g.setColour (c); g.fillRoundedRectangle (wh.getX() + 1.0f, py - 2.0f, wh.getWidth() - 2.0f, 4.0f, 2.0f);
            g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.6f), wh.getX(), wh.getY(), juce::Colours::transparentBlack, wh.getX(), wh.getY() + wh.getHeight() * 0.3f, false));
            g.fillRoundedRectangle (wh, 4.0f);
            g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.6f), wh.getX(), wh.getBottom(), juce::Colours::transparentBlack, wh.getX(), wh.getBottom() - wh.getHeight() * 0.3f, false));
            g.fillRoundedRectangle (wh, 4.0f);
            if (lab) { g.setColour (tc); g.drawText (w.label, labR, juce::Justification::centred, true); }
            break;
        }
        case WType::Label:
            if (w.style == 3)   // heading: large caps with an accent bar
            {
                g.setColour (c); g.fillRoundedRectangle (r.getX(), r.getCentreY() - fs * 0.6f, 3.0f, fs * 1.2f, 1.5f);
                g.setColour (tc); g.setFont (uiFont (fs * 1.35f, true));
                g.drawText (w.label.toUpperCase(), r.withTrimmedLeft (10.0f), juce::Justification::centredLeft, true);
                break;
            }
            if (w.style == 4)   // caption: small, muted
            {
                g.setColour (juce::Colour (0xff9ba9b9)); g.setFont (uiFont (std::max (8.0f, fs * 0.85f)));
                g.drawText (w.label, r, juce::Justification::centredLeft, true);
                break;
            }
            if (w.style == 5)   // badge: tinted pill
            {
                g.setFont (uiFont (fs * 0.9f, true));
                const float bw = std::min (r.getWidth(), (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), w.label) + fs * 1.6f);
                auto pill = r.withWidth (bw).withSizeKeepingCentre (bw, std::min (r.getHeight(), fs * 1.8f));
                g.setColour (c.withAlpha (0.18f)); g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
                g.setColour (c.withAlpha (0.6f)); g.drawRoundedRectangle (pill, pill.getHeight() * 0.5f, 1.0f);
                g.setColour (c); g.drawText (w.label, pill, juce::Justification::centred, true);
                break;
            }
            g.setColour (tc == juce::Colour (0xffe9edf3) && c != juce::Colour (0xff5ee8d2) ? c : tc);
            g.setFont (uiFont (fs, true));
            g.drawText (w.label, r, w.style == 1 ? juce::Justification::centred : w.style == 2 ? juce::Justification::centredRight : juce::Justification::centredLeft, true);
            break;
        case WType::Group:
            if (w.moduleCardNode < 0)
            {
                g.setColour (juce::Colours::white.withAlpha (0.03f)); g.fillRoundedRectangle (r, 10.0f);
                g.setColour (c.withAlpha (0.55f)); g.drawRoundedRectangle (r, 10.0f, 1.2f);
                g.setColour (c); g.fillRoundedRectangle (r.getX() + 12.0f, r.getY() - 1.0f, 26.0f, 3.0f, 1.5f);
            }
            if (lab) { g.setFont (uiFont (fs, true)); g.setColour (tc); g.drawText (w.label.toUpperCase(), r.reduced (12.0f, 6.0f).removeFromTop (fs + 4.0f), juce::Justification::centredLeft, true); }
            break;
        case WType::Rect:
        {
            const float cr = juce::jlimit (0.0f, 40.0f, fs * 0.5f);
            if (w.style == 1) { g.setColour (c); g.drawRoundedRectangle (r.reduced (0.5f), cr, 1.5f); }
            else if (w.style == 2) { g.setGradientFill (juce::ColourGradient (c.withAlpha (0.35f), r.getX(), r.getY(), c.withAlpha (0.05f), r.getX(), r.getBottom(), false)); g.fillRoundedRectangle (r, cr); }
            else if (w.style == 3)   // card: drop shadow, surface, hairline border, accent top edge
            {
                const float rc = std::max (cr, 8.0f);
                g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillRoundedRectangle (r.translated (0.0f, 3.0f).expanded (1.0f), rc + 1.0f);
                g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (r, rc);
                g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (r.reduced (0.5f), rc, 1.0f);
                g.setColour (c.withAlpha (0.8f)); g.fillRoundedRectangle (r.getX() + rc, r.getY(), r.getWidth() - 2.0f * rc, 2.0f, 1.0f);
            }
            else if (w.style == 4)   // inset well: recessed area for displays
            {
                g.setColour (juce::Colour (0xff0b0e13)); g.fillRoundedRectangle (r, cr);
                g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.5f), r.getX(), r.getY(), juce::Colours::transparentBlack, r.getX(), r.getY() + 10.0f, false));
                g.fillRoundedRectangle (r, cr);
                g.setColour (juce::Colours::white.withAlpha (0.06f)); g.drawRoundedRectangle (r.reduced (0.5f), cr, 1.0f);
            }
            else if (w.style == 5)   // glass: translucent with a highlight
            {
                g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillRoundedRectangle (r, cr);
                g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.10f), r.getX(), r.getY(), juce::Colours::transparentWhite, r.getX(), r.getY() + r.getHeight() * 0.5f, false));
                g.fillRoundedRectangle (r, cr);
                g.setColour (juce::Colours::white.withAlpha (0.14f)); g.drawRoundedRectangle (r.reduced (0.5f), cr, 1.0f);
            }
            else { g.setColour (c.withAlpha (0.18f)); g.fillRoundedRectangle (r, cr); }
            break;
        }
        case WType::Line:
            g.setColour (c.withAlpha (0.7f));
            if (r.getWidth() >= r.getHeight()) g.fillRect (r.withSizeKeepingCentre (r.getWidth(), 1.5f));
            else g.fillRect (r.withSizeKeepingCentre (1.5f, r.getHeight()));
            break;
        case WType::Scope:
        {
            g.setColour (juce::Colour (0xff0e1014)); g.fillRoundedRectangle (r, 8.0f);
            float buf[1024]; owner.proc.engine.outputRing.readLatest (buf, 1024);
            int start = 0; for (int i = 1; i < 512; ++i) if (buf[i - 1] <= 0 && buf[i] > 0) { start = i; break; }
            juce::Path p;
            for (int i = 0; i < 512; ++i)
            {
                const float x = r.getX() + 6.0f + (r.getWidth() - 12.0f) * (float) i / 511.0f;
                const float y = r.getCentreY() - juce::jlimit (-1.0f, 1.0f, buf[start + i]) * r.getHeight() * 0.42f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (c.withAlpha (0.25f)); g.strokePath (p, juce::PathStrokeType (4.0f));
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.5f));
            if (lab) { g.setColour (tc.withAlpha (0.7f)); g.setFont (uiFont (fs - 2.0f, true)); g.drawText (w.label, r.reduced (8.0f, 4.0f), juce::Justification::topLeft); }
            break;
        }
        case WType::Spectrum:
        {
            g.setColour (juce::Colour (0xff0e1014)); g.fillRoundedRectangle (r, 8.0f);
            const int N = owner.fftWorker ? 4096 : 2048;
            float buf[4096]; owner.proc.engine.outputRing.readLatest (buf, N);
            std::vector<std::complex<float>> f (N);
            for (int i = 0; i < N; ++i) f[(size_t) i] = { buf[i] * (0.5f - 0.5f * std::cos (6.2831853f * (float) i / (float) N)), 0.0f };
            if (! owner.fftWorker || owner.fftWorker->submit (nullptr, (uint64_t) owner.proc.engine.blockStamp.load(), f)
                                         != sg::vulkan::PanelWorker::Status::ready)
                sg::FFT::get (N).perform (f.data(), false);
            auto gr = r.reduced (6.0f, 6.0f);
            g.setColour (juce::Colours::white.withAlpha (0.05f));
            for (float fq : { 100.0f, 1000.0f, 10000.0f }) g.drawVerticalLine ((int) graphs::freqToX (fq, gr), gr.getY(), gr.getBottom());
            juce::Path p; p.startNewSubPath (gr.getX(), gr.getBottom());
            const float sr = (float) std::max (1.0, owner.proc.getSampleRate());
            for (int x = 0; x <= (int) gr.getWidth(); x += 2)
            {
                const float fq = graphs::xToFreq (gr.getX() + (float) x, gr);
                const int bin = juce::jlimit (1, N / 2 - 1, (int) (fq / sr * (float) N));
                const float db = 20.0f * std::log10 (std::abs (f[(size_t) bin]) * 4.0f / (float) N + 1.0e-6f) + 3.0f * std::log2 (fq / 1000.0f);
                p.lineTo (gr.getX() + (float) x, gr.getBottom() - juce::jlimit (0.0f, 1.0f, (db + 90.0f) / 90.0f) * gr.getHeight());
            }
            p.lineTo (gr.getRight(), gr.getBottom()); p.closeSubPath();
            g.setGradientFill (juce::ColourGradient (c.withAlpha (0.55f), gr.getX(), gr.getY(), c.withAlpha (0.08f), gr.getX(), gr.getBottom(), false));
            g.fillPath (p);
            g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.2f));
            if (lab) { g.setColour (tc.withAlpha (0.7f)); g.setFont (uiFont (fs - 2.0f, true)); g.drawText (w.label, r.reduced (8.0f, 4.0f), juce::Justification::topLeft); }
            break;
        }
        case WType::Meter:
        {
            float pk = 0.0f;
            if (w.b[0].kind == 3) pk = owner.getNorm (w.b[0]);
            else pk = outputLevel (owner, r);
            const float db = juce::jlimit (-60.0f, 6.0f, sg::gainToDb (std::max (pk, 1.0e-6f)));
            const float t = (db + 60.0f) / 66.0f;
            g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (r, 4.0f);
            const bool vert = r.getHeight() > r.getWidth();
            if (w.style == 2)   // VU needle: analogue arc scale and a needle
            {
                auto face = r.reduced (3.0f);
                g.setColour (juce::Colour (0xff1a2027)); g.fillRoundedRectangle (face, 4.0f);
                const juce::Point<float> pivot (face.getCentreX(), face.getBottom() - 4.0f);
                const float len = std::min (face.getWidth() * 0.48f, face.getHeight() - 8.0f);
                for (int i = 0; i <= 10; ++i)
                {
                    const float a = -0.9f + 1.8f * (float) i / 10.0f;
                    g.setColour (i >= 8 ? col::error : juce::Colour (0xff9ba9b9).withAlpha (0.7f));
                    g.drawLine (pivot.x + std::sin (a) * len * 0.82f, pivot.y - std::cos (a) * len * 0.82f, pivot.x + std::sin (a) * len, pivot.y - std::cos (a) * len, i % 5 == 0 ? 1.6f : 1.0f);
                }
                const float a = -0.9f + 1.8f * juce::jlimit (0.0f, 1.0f, t);
                g.setColour (c); g.drawLine (pivot.x, pivot.y, pivot.x + std::sin (a) * len * 0.95f, pivot.y - std::cos (a) * len * 0.95f, 1.6f);
                g.fillEllipse (pivot.x - 3.0f, pivot.y - 3.0f, 6.0f, 6.0f);
                break;
            }
            if (w.style == 3)   // thin: a slim modern bar with a peak tick
            {
                auto tr = vert ? r.withSizeKeepingCentre (juce::jmin (6.0f, r.getWidth()), r.getHeight()) : r.withSizeKeepingCentre (r.getWidth(), juce::jmin (6.0f, r.getHeight()));
                g.setColour (juce::Colour (0xff202731)); g.fillRoundedRectangle (tr, 3.0f);
                auto f = vert ? tr.withTop (tr.getBottom() - tr.getHeight() * t) : tr.withWidth (tr.getWidth() * t);
                g.setColour (db > -3.0f ? col::error : db > -12.0f ? col::warn : c); g.fillRoundedRectangle (f, 3.0f);
                break;
            }
            if (w.style == 1)
            {
                const int segs = 16;
                for (int i = 0; i < segs; ++i)
                {
                    const float a = (float) i / segs, b2 = (float) (i + 1) / segs;
                    auto s = vert ? juce::Rectangle<float> (r.getX() + 2.0f, r.getBottom() - r.getHeight() * b2 + 1.0f, r.getWidth() - 4.0f, r.getHeight() / segs - 2.0f)
                                  : juce::Rectangle<float> (r.getX() + r.getWidth() * a + 1.0f, r.getY() + 2.0f, r.getWidth() / segs - 2.0f, r.getHeight() - 4.0f);
                    const auto sc = a > 0.85f ? col::error : a > 0.7f ? col::warn : c;
                    g.setColour (a < t ? sc : sc.withAlpha (0.12f)); g.fillRoundedRectangle (s, 1.5f);
                }
            }
            else
            {
                auto f = vert ? r.withTop (r.getBottom() - r.getHeight() * t) : r.withWidth (r.getWidth() * t);
                g.setGradientFill (juce::ColourGradient (c, r.getX(), r.getBottom(), db > -3.0f ? col::error : col::warn, vert ? r.getX() : r.getRight(), vert ? r.getY() : r.getBottom(), false));
                g.fillRoundedRectangle (f, 4.0f);
            }
            break;
        }
        case WType::Value:
        {
            if (w.style == 1)   // progress bar with the value text
            {
                auto rr = r;
                juce::Rectangle<float> labR;
                if (lab) labR = rr.removeFromTop (fs + 5.0f);
                auto bar = rr.withSizeKeepingCentre (rr.getWidth(), std::min (rr.getHeight(), 18.0f));
                g.setColour (juce::Colour (0xff202731)); g.fillRoundedRectangle (bar, bar.getHeight() * 0.5f);
                g.setColour (c); g.fillRoundedRectangle (bar.withWidth (std::max (bar.getHeight(), bar.getWidth() * n0)), bar.getHeight() * 0.5f);
                g.setColour (col::text); g.setFont (monoFont (std::max (8.0f, std::min (fs, bar.getHeight() - 4.0f))));
                g.drawText (owner.valueText (w.b[0]), bar, juce::Justification::centred, true);
                if (lab) { g.setColour (tc); g.setFont (uiFont (fs, true)); g.drawText (w.label, labR, juce::Justification::centredLeft, true); }
                break;
            }
            g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (r, 6.0f);
            g.setColour (c); g.setFont (monoFont (juce::jlimit (10.0f, 40.0f, r.getHeight() * 0.45f)));
            g.drawText (owner.valueText (w.b[0]), r.reduced (6.0f, 0.0f).withTrimmedTop (lab ? r.getHeight() * 0.2f : 0.0f), juce::Justification::centred, true);
            if (lab) { g.setColour (tc.withAlpha (0.7f)); g.setFont (uiFont (fs - 2.0f, true)); g.drawText (w.label, r.reduced (6.0f, 3.0f), juce::Justification::topLeft, true); }
            break;
        }
        case WType::ModuleView:
        {
            auto rr = r;
            g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (rr, 6.0f);
            juce::Rectangle<float> labR;
            if (lab) labR = rr.removeFromTop (fs + 6.0f);
            bool drawn = false;
            {
                const juce::ScopedLock sl (owner.proc.patchLock);
                if (auto* n = owner.proc.patch.find (w.b[0].node))
                {
                    const auto& gd = graphs::graphFor (n->node->spec);
                    if (modern::handles (n->node->spec.editor))
                    {
                        // v46: the module's own modern face (Mod Matrix, XYZH, Neural Net, Analyzer ...), big layout when there is room
                        const auto ga = rr.reduced (4.0f, 2.0f).withTrimmedBottom (2.0f);
                        modern::draw (g, *n->node, ga, ga.getWidth() >= 360.0f && ga.getHeight() >= 200.0f);
                        drawn = true;
                    }
                    else if (codeview::displayHeight (*n->node) > 0)
                        drawn = codeview::paint (g, rr.reduced (4.0f, 2.0f).withTrimmedBottom (2.0f), *n->node, c);
                    else if (gd.kind != graphs::Kind::None)
                    {
                        const int hot = (op == Op::Graph && active == w.id) ? handle : -1;
                        const auto plot = graphArea (w);
                        graphs::draw (g, plot, *n->node, gd, c, hot, 1.0f, owner.fftWorker.get());
                        auto extra = rr.reduced (4.0f, 2.0f).withTrimmedBottom (2.0f);
                        if (owner.gridDisplay && extra.getBottom() > plot.getBottom() + 8.0f)
                            owner.gridDisplay (g, *n, extra.withTop (plot.getBottom() + 4.0f));
                        drawn = true;
                    }
                    else if (owner.gridDisplay && ((n->node->fxAudio && (n->node->spec.editor.empty() || n->node->spec.editor == "juce_dsp")) || graphs::hasSecondaryDisplay(n->node->spec.editor,gd.kind)))
                    {
                        owner.gridDisplay (g, *n, rr.reduced (4.0f, 2.0f));
                        drawn = true;
                    }
                    else if (hasEditorView (*n->node))
                    {
                        const auto name = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
                        auto tile = rr.reduced (8.0f, 4.0f);
                        g.setColour (c);
                        g.setFont (uiFont (12.0f, true));
                        g.drawFittedText (name, tile.removeFromTop (tile.getHeight() * 0.55f).toNearestInt(),
                                          juce::Justification::centred, 1);
                        g.setColour (col::textDim);
                        g.setFont (uiFont (11.0f));
                        g.drawText ("Double-click to open", tile, juce::Justification::centred);
                        drawn = true;
                    }
                }
            }
            if (! drawn) { g.setColour (col::textDim); g.setFont (uiFont (11.0f)); g.drawFittedText ("Bind to a module with a graph\n(envelope, filter, oscillator, FX)", rr.toNearestInt(), juce::Justification::centred, 2); }
            if (lab) { g.setColour (tc); g.setFont (uiFont (fs, true)); g.drawText (w.label, labR.reduced (8.0f, 0.0f), juce::Justification::centredLeft, true); }
            break;
        }
        case WType::Keyboard:
            g.setColour (juce::Colour (0xff0e1014)); g.fillRoundedRectangle (r, 4.0f);
            break;
        case WType::Pad:
        {
            // lit while held / bound value high; a hit flashes and fades out over 0.4 s
            const double now = juce::Time::getMillisecondCounterHiRes();
            float flash = 0.0f;
            if (auto it = owner.padHits.find (w.id); it != owner.padHits.end()) flash = (float) juce::jlimit (0.0, 1.0, 1.0 - (now - it->second) / 400.0);
            const float lit = juce::jmax (flash, w.style == 1 ? n0 : 0.0f);
            auto rr = r.reduced (2.0f);
            g.setColour (juce::Colour (0xff1b1f26)); g.fillRoundedRectangle (rr, 6.0f);
            g.setGradientFill (juce::ColourGradient (c.withAlpha (0.15f + 0.75f * lit), rr.getCentreX(), rr.getCentreY(),
                                                     c.withAlpha (0.05f + 0.35f * lit), rr.getX(), rr.getY(), true));
            g.fillRoundedRectangle (rr, 6.0f);
            g.setColour (c.withAlpha (0.4f + 0.6f * lit)); g.drawRoundedRectangle (rr, 6.0f, 1.0f + lit * 1.5f);
            if (lit > 0.01f) { g.setColour (c.withAlpha (0.25f * lit)); g.drawRoundedRectangle (rr.expanded (3.0f), 8.0f, 3.0f); }
            g.setColour (tc); g.setFont (uiFont (fs, true));
            g.drawText (w.label.isNotEmpty() ? w.label : (w.style == 0 ? juce::MidiMessage::getMidiNoteName (w.note, true, true, 4) : juce::String ("PAD")),
                        rr.reduced (4.0f), juce::Justification::centredBottom, true);
            break;
        }
        case WType::Image:
        {
            const auto img = owner.imageFor (w);
            if (img.isValid())
            {
                const auto place = w.style == 0 ? juce::RectanglePlacement::centred
                                 : w.style == 1 ? juce::RectanglePlacement (juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination)
                                                : juce::RectanglePlacement::stretchToFit;
                juce::Graphics::ScopedSaveState ss (g);
                g.reduceClipRegion (r.toNearestInt());
                g.drawImage (img, r, place);
            }
            else
            {
                g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillRoundedRectangle (r, 4.0f);
                g.setColour (col::textDim); g.setFont (uiFont (11.0f));
                g.drawFittedText ("Image\n(Properties > Load image...)", r.toNearestInt(), juce::Justification::centred, 2);
            }
            break;
        }
        case WType::PageTabs:
        {
            const bool namedTabs = ! w.tabNames.isEmpty();
            const auto& pg = owner.model.pages;
            const int n = juce::jmax (1, namedTabs ? w.tabNames.size() : pg.size());
            const float tw = r.getWidth() / (float) n;
            for (int i = 0; i < n; ++i)
            {
                auto t = juce::Rectangle<float> (r.getX() + tw * (float) i, r.getY(), tw, r.getHeight()).reduced (1.5f, 1.0f);
                const bool on = i == (namedTabs ? w.tabIndex : owner.model.currentPage);
                g.setColour (on ? c : juce::Colour (0xff22262e)); g.fillRoundedRectangle (t, 5.0f);
                g.setColour (on ? juce::Colours::black : tc); g.setFont (uiFont (fs, true));
                const auto text = namedTabs ? w.tabNames[i] : (pg.isEmpty() ? juce::String ("Page 1 (add pages in the panel settings)") : pg[i]);
                g.drawText (text, t, juce::Justification::centred, true);
            }
            break;
        }
        case WType::WaveDraw:
        {
            auto a = r;
            if (lab) { g.setColour (tc); g.setFont (uiFont (fs, true)); g.drawText (w.label, a.removeFromTop (fs + 4.0f), juce::Justification::centredLeft, true); }
            g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (a, 5.0f);
            g.setColour (c.withAlpha (0.35f)); g.drawRoundedRectangle (a.reduced (0.5f), 5.0f, 1.0f);
            g.setColour (juce::Colours::white.withAlpha (0.07f)); g.drawHorizontalLine ((int) a.getCentreY(), a.getX(), a.getRight());
            const auto t = (op == Op::WaveDraw && active == w.id) ? waveEdit : owner.waveTable (w.b[0]);
            if (! t.empty())
            {
                juce::Path p, fill;
                for (size_t i = 0; i <= t.size(); ++i)
                {
                    const float x = a.getX() + a.getWidth() * (float) i / (float) t.size();
                    const float y = a.getCentreY() - t[i % t.size()] * a.getHeight() * 0.45f;
                    if (i == 0) { p.startNewSubPath (x, y); fill.startNewSubPath (x, a.getCentreY()); fill.lineTo (x, y); } else { p.lineTo (x, y); fill.lineTo (x, y); }
                }
                fill.lineTo (a.getRight(), a.getCentreY()); fill.closeSubPath();
                g.setColour (c.withAlpha (0.15f)); g.fillPath (fill);
                g.setColour (c); g.strokePath (p, juce::PathStrokeType (1.8f));
            }
            else { g.setColour (col::textDim); g.setFont (uiFont (10.0f)); g.drawText ("bind to a Code module's wavedraw table", a, juce::Justification::centred, true); }
            break;
        }
        case WType::Snapshot:
        {
            const float sw = r.getWidth() / 8.0f;
            for (int i = 0; i < 8; ++i)
            {
                auto t = juce::Rectangle<float> (r.getX() + sw * (float) i, r.getY(), sw, r.getHeight()).reduced (2.0f);
                const bool has = owner.hasSnapshot (i), last = owner.lastSnapshot == i;
                g.setColour (has ? c.withAlpha (last ? 0.85f : 0.35f) : juce::Colour (0xff1f232a)); g.fillRoundedRectangle (t, 4.0f);
                g.setColour (has ? c : col::outline); g.drawRoundedRectangle (t, 4.0f, last ? 2.0f : 1.0f);
                g.setColour (last ? juce::Colours::black : (has ? tc : col::textDim)); g.setFont (uiFont (fs, true));
                g.drawText (juce::String (i + 1), t, juce::Justification::centred);
            }
            break;
        }
        default: break;
    }
    if (owner.editMode && ! owner.previewing)
    {
        g.setColour (selected ? col::select : juce::Colours::white.withAlpha (0.07f));
        if (selected || (w.moduleCardNode < 0 && w.type != WType::ModuleView))
            g.drawRect (r, selected ? 1.5f : 1.0f);
        if (needsBinding (w.type) && w.b[0].kind == 0 && (selected || w.type != WType::ModuleView))
        {
            g.setColour (col::warn.withAlpha (selected ? 1.0f : 0.6f)); g.setFont (uiFont (9.5f));
            g.drawText ("unbound", r.reduced (3.0f), juce::Justification::topRight);
        }
    }
}


//==============================================================================
// canvas
static bool isBackgroundType (WType t) { return t == WType::Group || t == WType::Rect || t == WType::Line; }

class PanelWidgetAccessibilityProxy : public juce::Component
{
public:
    PanelWidgetAccessibilityProxy (PanelCanvas& c, int widgetId) : canvas (c), id (widgetId)
    {
        setInterceptsMouseClicks (false, false);
        setWantsKeyboardFocus (true);
    }
    int widgetId() const noexcept { return id; }
    void update (const PanelWidget& w, bool visible)
    {
        setBounds (w.r);
        setVisible (visible);
        const auto label = w.label.isNotEmpty() ? w.label : juce::String (wTypeName (w.type));
        setName (label);
        setTitle (label);
        const auto& owner = canvas.owner;
        setDescription (juce::String (wTypeName (w.type)) + (w.b[0].kind ? ", " + owner.bindName (w.b[0]) : ", unbound"));
        setHelpText (w.tooltip.isNotEmpty() ? w.tooltip : "Panel control. Use the accessibility value to adjust it.");
        invalidateAccessibilityHandler();
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        auto* w = canvas.owner.model.find (id);
        const auto role = w == nullptr ? juce::AccessibilityRole::group
                         : w->type == WType::Toggle ? juce::AccessibilityRole::toggleButton
                         : w->type == WType::Button || w->type == WType::Pad ? juce::AccessibilityRole::button
                         : w->type == WType::Dropdown ? juce::AccessibilityRole::comboBox
                         : isControl (w->type) ? juce::AccessibilityRole::slider
                         : w->type == WType::Image ? juce::AccessibilityRole::image : juce::AccessibilityRole::staticText;
        juce::AccessibilityActions actions;
        actions.addAction (juce::AccessibilityActionType::focus, [this] { canvas.owner.select (id); canvas.grabKeyboardFocus(); });
        if (w != nullptr && (w->type == WType::Button || w->type == WType::Toggle || w->type == WType::Pad))
            actions.addAction (juce::AccessibilityActionType::press, [this] { press(); });
        juce::AccessibilityHandler::Interfaces interfaces;
        if (w != nullptr && (isControl (w->type) || w->type == WType::Value || w->type == WType::LCD || w->type == WType::Meter || w->type == WType::LED))
            interfaces.value = std::make_unique<Value> (*this);
        return std::make_unique<juce::AccessibilityHandler> (*this, role, std::move (actions), std::move (interfaces));
    }
private:
    struct Value : juce::AccessibilityValueInterface
    {
        explicit Value (PanelWidgetAccessibilityProxy& p) : proxy (p) {}
        bool isReadOnly() const override
        {
            const auto* w = proxy.canvas.owner.model.find (proxy.id);
            return w == nullptr || ! isControl (w->type) || w->b[0].kind == 3;
        }
        double getCurrentValue() const override
        {
            const auto* w = proxy.canvas.owner.model.find (proxy.id);
            return w ? proxy.canvas.owner.ctrlGet (*w, 0) : 0.0;
        }
        juce::String getCurrentValueAsString() const override
        {
            const auto* w = proxy.canvas.owner.model.find (proxy.id);
            return w ? proxy.canvas.owner.valueText (w->b[0]) : juce::String();
        }
        void setValue (double value) override
        {
            auto& owner = proxy.canvas.owner;
            if (auto* w = owner.model.find (proxy.id); w && ! isReadOnly())
            { owner.ctrlBegin (*w, 0); owner.ctrlSet (*w, 0, (float) value); owner.ctrlEnd (*w, 0); proxy.canvas.repaint(); }
        }
        void setValueAsString (const juce::String& text) override { setValue (text.getDoubleValue()); }
        juce::AccessibilityValueInterface::AccessibleValueRange getRange() const override { return { { 0.0, 1.0 }, 0.01 }; }
        PanelWidgetAccessibilityProxy& proxy;
    };
    void press()
    {
        auto& owner = canvas.owner;
        auto* w = owner.model.find (id);
        if (! w) return;
        owner.select (id); canvas.grabKeyboardFocus();
        if (w->type == WType::Pad) { owner.triggerPad (*w, true, 1.0f); owner.triggerPad (*w, false, 1.0f); }
        else if (w->type == WType::Button) { owner.ctrlBegin (*w, 0); owner.ctrlSet (*w, 0, 1.0f); owner.ctrlSet (*w, 0, 0.0f); owner.ctrlEnd (*w, 0); }
        else if (w->type == WType::Toggle) { owner.ctrlBegin (*w, 0); owner.ctrlSet (*w, 0, owner.ctrlGet (*w, 0) < 0.5f ? 1.0f : 0.0f); owner.ctrlEnd (*w, 0); }
        canvas.repaint();
    }
    PanelCanvas& canvas;
    int id;
};

void PanelCanvas::syncAccessibilityWidgets()
{
    for (int i = accessibilityWidgets.size(); --i >= 0;)
    {
        auto* proxy = dynamic_cast<PanelWidgetAccessibilityProxy*> (accessibilityWidgets[i]);
        if (! proxy || owner.model.find (proxy->widgetId()) == nullptr) accessibilityWidgets.remove (i);
    }
    for (const auto& w : owner.model.widgets)
    {
        PanelWidgetAccessibilityProxy* proxy = nullptr;
        for (auto* c : accessibilityWidgets)
            if (auto* p = dynamic_cast<PanelWidgetAccessibilityProxy*> (c); p && p->widgetId() == w.id) { proxy = p; break; }
        if (! proxy)
        {
            proxy = new PanelWidgetAccessibilityProxy (*this, w.id);
            accessibilityWidgets.add (proxy);
        }
        proxy->update (w, owner.model.onPage (w));
        if (proxy->getParentComponent() == nullptr) addAndMakeVisible (proxy);
    }
}

void PanelCanvas::paint (juce::Graphics& g)
{
    owner.moduleDisplayAnimated = false;
    graphs::setBlockStamp (owner.proc.engine.blockStamp.load (std::memory_order_relaxed));
    auto& m = owner.model;
    auto b = getLocalBounds().toFloat();
    g.setGradientFill (juce::ColourGradient (m.bg.brighter (0.08f), 0, 0, m.bg.darker (0.25f), 0, b.getBottom(), false));
    g.fillRoundedRectangle (b, 12.0f);
    if (owner.editMode && owner.showGrid)
    {
        const int gs = std::max (2, m.grid);
        const int step = gs * std::max (1, (int) std::ceil (5.0f / (owner.viewScale() * (float) gs)));
        g.setColour (juce::Colours::white.withAlpha (0.045f));
        for (int x = step; x < getWidth(); x += step) for (int y = step; y < getHeight(); y += step) g.fillRect ((float) x, (float) y, 1.0f, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.03f));
        g.drawVerticalLine (getWidth() / 2, 0.0f, (float) getHeight());
        g.drawHorizontalLine (getHeight() / 2, 0.0f, (float) getWidth());
    }
    for (auto& w : m.widgets) if (isBackgroundType (w.type) && m.onPage (w)) drawWidget (g, w, owner.isSelected (w.id));
    for (auto& w : m.widgets) if (! isBackgroundType (w.type) && m.onPage (w)) drawWidget (g, w, owner.isSelected (w.id));
    const auto panelEdge = owner.model.theme == 3 ? juce::Colours::white.withAlpha (0.85f) : juce::Colours::white.withAlpha (0.06f);
    g.setColour (panelEdge); g.drawRoundedRectangle (b.reduced (0.5f), 12.0f, owner.model.theme == 3 ? 2.0f : 1.0f);
    if (hasKeyboardFocus (true)) { g.setColour (owner.model.theme == 3 ? juce::Colours::yellow : col::accent); g.drawRoundedRectangle (b.reduced (2.0f), 10.0f, 1.5f); }
}

std::unique_ptr<juce::AccessibilityHandler> PanelCanvas::createAccessibilityHandler()
{
    juce::AccessibilityActions actions;
    actions.addAction (juce::AccessibilityActionType::focus, [this] { grabKeyboardFocus(); });
    actions.addAction (juce::AccessibilityActionType::showMenu, [this] { owner.showQuickAdd (getLocalBounds().getCentre()); });
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::group, std::move (actions));
}

void PanelCanvas::paintOverChildren (juce::Graphics& g)
{
    if (! owner.editMode) return;
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    for (int id : owner.sel)
        if (auto* w = owner.model.find (id); w && w->b[0].kind != 0)
        {
            auto tag = juce::Rectangle<float> (juce::jmin (260.0f * px, juce::jmax (120.0f * px, w->r.getWidth() * 1.6f)), 19.0f * px)
                           .withCentre ({ (float) w->r.getCentreX(), (float) w->r.getY() - 13.0f * px });
            g.setColour (juce::Colour (0xff101318).withAlpha (0.94f)); g.fillRoundedRectangle (tag, 4.0f * px);
            g.setColour (col::accent); g.drawRoundedRectangle (tag, 4.0f * px, px);
            g.setColour (col::text); g.setFont (uiFont (10.5f * px, true));
            g.drawFittedText (owner.bindName (w->b[0]), tag.reduced (5.0f * px, 0.0f).toNearestInt(), juce::Justification::centred, 1);
        }
    // keyboards are child components: outline them on top
    for (auto& w : owner.model.widgets)
        if (w.type == WType::Keyboard && owner.isSelected (w.id)) { g.setColour (col::select); g.drawRect (w.r.toFloat(), 1.5f * px); }
    // resize handles
    if (owner.sel.size() == 1)
        if (auto* w = owner.model.find (*owner.sel.begin()))
            if (! owner.model.layoutLocked (*w))
            {
                const auto r = w->r.toFloat();
                const float hs = 7.0f * px;
                const juce::Point<float> pts[8] = { r.getTopLeft(), { r.getCentreX(), r.getY() }, r.getTopRight(), { r.getRight(), r.getCentreY() },
                                                    r.getBottomRight(), { r.getCentreX(), r.getBottom() }, r.getBottomLeft(), { r.getX(), r.getCentreY() } };
                for (auto& p : pts)
                {
                    auto hr = juce::Rectangle<float> (hs, hs).withCentre (p);
                    g.setColour (juce::Colours::white); g.fillRect (hr);
                    g.setColour (col::select); g.drawRect (hr, px);
                }
                // size readout while resizing / moving
                if (op == Op::Resize || op == Op::Move)
                {
                    const juce::String t = op == Op::Resize ? juce::String (w->r.getWidth()) + " x " + juce::String (w->r.getHeight())
                                                            : juce::String (w->r.getX()) + ", " + juce::String (w->r.getY());
                    g.setFont (uiFont (11.0f * px, true));
                    auto tr = juce::Rectangle<float> (70.0f * px, 16.0f * px).withCentre ({ r.getCentreX(), r.getBottom() + 14.0f * px });
                    g.setColour (col::select); g.fillRoundedRectangle (tr, 3.0f * px);
                    g.setColour (juce::Colours::black); g.drawText (t, tr, juce::Justification::centred);
                }
            }
    // padlocks
    {
        const auto mouse = getMouseXYRelative().toFloat();
        for (auto& w : owner.model.widgets)
            if (lockBadgeVisible (w)) { const auto lb = lockBadge (w); drawPadlock (g, lb, w.locked, lb.contains (mouse), px); }
        // v40: code icons, drawn like the grid's
        updateCodeBadges();
        for (auto& w : owner.model.widgets)
            if (codeBadgeVisible (w))
            {
                const auto cr = codeBadge (w);
                const bool hot = cr.contains (mouse);
                g.setColour (juce::Colours::black.withAlpha (hot ? 0.75f : 0.45f)); g.fillRoundedRectangle (cr, 3.0f * px);
                g.setColour (w.colour.withAlpha (hot ? 0.9f : 0.5f)); g.drawRoundedRectangle (cr, 3.0f * px, px);
                g.setColour (hot ? juce::Colours::white : juce::Colours::white.withAlpha (0.85f));
                g.setFont (monoFont (9.5f * px));
                g.drawText ("</>", cr, juce::Justification::centred);
            }
    }
    for (int id : owner.sel)
        if (auto* w = owner.model.find (id); w && w->type == WType::PageTabs && ! w->tabNames.isEmpty())
        {
            const auto plus = tabAddBadge (*w);
            g.setColour (plus.contains (getMouseXYRelative().toFloat()) ? col::accent.brighter (0.25f) : col::accent);
            g.fillEllipse (plus);
            g.setColour (juce::Colours::black);
            g.drawLine (plus.getCentreX(), plus.getY() + plus.getHeight() * 0.28f, plus.getCentreX(), plus.getBottom() - plus.getHeight() * 0.28f, 1.8f * px);
            g.drawLine (plus.getX() + plus.getWidth() * 0.28f, plus.getCentreY(), plus.getRight() - plus.getWidth() * 0.28f, plus.getCentreY(), 1.8f * px);
            const auto xb = tabCloseBadge (*w);
            const bool hot = xb.contains (getMouseXYRelative().toFloat());
            g.setColour (hot ? juce::Colour (0xffff3b3b) : juce::Colour (0xffd64545)); g.fillEllipse (xb);
            g.setColour (juce::Colours::white); g.drawLine (xb.getX() + xb.getWidth() * 0.34f, xb.getY() + xb.getHeight() * 0.34f,
                                                            xb.getX() + xb.getWidth() * 0.66f, xb.getY() + xb.getHeight() * 0.66f, 1.8f * px);
            g.drawLine (xb.getX() + xb.getWidth() * 0.66f, xb.getY() + xb.getHeight() * 0.34f,
                        xb.getX() + xb.getWidth() * 0.34f, xb.getY() + xb.getHeight() * 0.66f, 1.8f * px);
        }
    // the delete badge
    if (auto xb = deleteBadge(); ! xb.isEmpty())
    {
        const bool hot = xb.contains (getMouseXYRelative().toFloat());
        g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillEllipse (xb.translated (0, px));
        g.setColour (hot ? juce::Colour (0xffff3b3b) : juce::Colour (0xffd64545)); g.fillEllipse (xb);
        g.setColour (juce::Colours::white);
        const auto q = xb.reduced (xb.getWidth() * 0.3f);
        g.drawLine ({ q.getTopLeft(), q.getBottomRight() }, 1.8f * px); g.drawLine ({ q.getTopRight(), q.getBottomLeft() }, 1.8f * px);
    }
    // multi-selection bounding box
    if (owner.sel.size() > 1)
    {
        juce::Rectangle<int> bb;
        for (int id : owner.sel) if (auto* w = owner.model.find (id)) bb = bb.isEmpty() ? w->r : bb.getUnion (w->r);
        const float dl[] = { 4.0f * px, 3.0f * px };
        juce::Path pth; pth.addRectangle (bb.toFloat().expanded (3.0f * px));
        juce::Path dashed; juce::PathStrokeType (px).createDashedStroke (dashed, pth, dl, 2);
        g.setColour (col::select.withAlpha (0.8f)); g.fillPath (dashed);
    }
    // smart guides
    g.setColour (juce::Colour (0xffff4fa8));
    for (int x : guideX) g.fillRect ((float) x - 0.5f * px, 0.0f, px, (float) getHeight());
    for (int y : guideY) g.fillRect (0.0f, (float) y - 0.5f * px, (float) getWidth(), px);
    // marquee
    if (op == Op::Marquee && ! marquee.isEmpty())
    {
        g.setColour (col::select.withAlpha (0.12f)); g.fillRect (marquee);
        g.setColour (col::select); g.drawRect (marquee.toFloat(), px);
    }
    // library drop preview: show whether this drop will add a widget or bind to one.
    if (dropPos.x >= 0)
    {
        bool bindingPreviewDrawn = false;
        const bool bindingDrop = dropDesc.startsWith ("panel:p:") || dropDesc.startsWith ("panel:m:") || dropDesc.startsWith ("panel:o:");
        if (bindingDrop)
            if (auto* target = owner.model.find (widgetAt (dropPos)); target && needsBinding (target->type))
            {
                auto r = target->r.toFloat().expanded (3.0f * px);
                g.setColour (col::accent.withAlpha (0.18f)); g.fillRoundedRectangle (r, 5.0f * px);
                g.setColour (col::accent); g.drawRoundedRectangle (r, 5.0f * px, 2.0f * px);
                auto badge = juce::Rectangle<float> (76.0f * px, 18.0f * px).withCentre ({ r.getCentreX(), r.getY() - 11.0f * px });
                g.setColour (juce::Colour (0xff101318)); g.fillRoundedRectangle (badge, 4.0f * px);
                g.setColour (col::text); g.setFont (uiFont (10.0f * px, true)); g.drawText ("BIND PARAMETER", badge, juce::Justification::centred);
                bindingPreviewDrawn = true;
            }
        if (! bindingPreviewDrawn)
        {
            g.setColour (col::accent.withAlpha (0.2f));
            auto pr = juce::Rectangle<float> (60.0f, 40.0f).withCentre (dropPos.toFloat());
            g.fillRoundedRectangle (pr, 4.0f);
            g.setColour (col::accent); g.drawRoundedRectangle (pr, 4.0f, px * 1.5f);
        }
    }
}

int PanelCanvas::widgetAt (juce::Point<int> p) const
{
    const auto& ws = owner.model.widgets;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = (int) ws.size() - 1; i >= 0; --i)
        {
            const auto& w = ws[(size_t) i];
            if ((pass == 0) == isBackgroundType (w.type)) continue;
            if (! owner.model.onPage (w)) continue;
            auto hr = w.r;
            if (w.type == WType::Line) hr = hr.expanded (0, 3);
            if (hr.contains (p)) return w.id;
        }
    return -1;
}

static void drawPadlock (juce::Graphics& g, juce::Rectangle<float> r, bool locked, bool hot, float px)
{
    // a round badge with a padlock: closed amber when locked, open and dim when not
    const auto bg = locked ? juce::Colour (0xfff0a830) : juce::Colour (0xff2b3039);
    g.setColour (juce::Colours::black.withAlpha (0.35f)); g.fillEllipse (r.translated (0, px));
    g.setColour (hot ? bg.brighter (0.25f) : bg); g.fillEllipse (r);
    if (! locked) { g.setColour (juce::Colours::white.withAlpha (0.25f)); g.drawEllipse (r, px); }
    const auto ink = locked ? juce::Colour (0xff1a1206) : juce::Colours::white.withAlpha (hot ? 0.95f : 0.7f);
    const float s = r.getWidth();
    auto body = juce::Rectangle<float> (s * 0.46f, s * 0.34f).withCentre ({ r.getCentreX(), r.getCentreY() + s * 0.12f });
    g.setColour (ink); g.fillRoundedRectangle (body, s * 0.06f);
    juce::Path sh;
    const float sw = s * 0.30f, top = body.getY() - s * 0.24f;
    const float lift = locked ? 0.0f : s * 0.10f, shift = locked ? 0.0f : s * 0.12f;
    sh.startNewSubPath (body.getCentreX() - sw * 0.5f + shift, body.getY() - lift);
    sh.lineTo (body.getCentreX() - sw * 0.5f + shift, top + sw * 0.5f - lift);
    sh.addCentredArc (body.getCentreX() + shift, top + sw * 0.5f - lift, sw * 0.5f, sw * 0.5f, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi);
    sh.lineTo (body.getCentreX() + sw * 0.5f + shift, locked ? body.getY() : top + sw * 0.5f + s * 0.04f - lift);
    g.strokePath (sh, juce::PathStrokeType (s * 0.09f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (locked ? bg : juce::Colour (0xff2b3039)); g.fillEllipse (juce::Rectangle<float> (s * 0.08f, s * 0.08f).withCentre (body.getCentre()));
}

juce::Rectangle<float> PanelCanvas::lockBadge (const PanelWidget& w) const
{
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    const float d = 18.0f * px;
    const auto& bb = w.r;
    // to the left of the delete X (top-right inside the component; above it when the component is small)
    if ((float) bb.getWidth() < 60.0f * px || (float) bb.getHeight() < 44.0f * px)
        return juce::Rectangle<float> (d, d).withCentre ({ (float) bb.getRight() + 4.0f * px - 22.0f * px, (float) bb.getY() - 14.0f * px });
    return juce::Rectangle<float> (d, d).withCentre ({ (float) bb.getRight() - 38.0f * px, (float) bb.getY() + 16.0f * px });
}

int PanelCanvas::codeNodeFor (const PanelWidget& w) const
{
    auto isNode = [] (const Binding& b) { return b.kind >= 2 && b.kind <= 5 && b.node >= 0; };
    int id = -1;
    if (isNode (w.b[0])) id = w.b[0].node;
    else if (isNode (w.b[1])) id = w.b[1].node;
    else if (w.type == WType::Group)
    {
        // a module card: every bound component inside the frame belongs to the same module
        for (auto& o : owner.model.widgets)
        {
            if (o.id == w.id || ! w.r.contains (o.r.getCentre()) || ! owner.model.onPage (o)) continue;
            const int n = isNode (o.b[0]) ? o.b[0].node : isNode (o.b[1]) ? o.b[1].node : -1;
            if (n < 0) continue;
            if (id >= 0 && id != n) return -1;
            id = n;
        }
    }
    if (id < 0) return -1;
    const juce::ScopedLock sl (owner.proc.patchLock);
    auto* n = owner.proc.patch.find (id);
    if (n == nullptr || n->node == nullptr) return -1;
    const auto& sp = n->node->spec;                                     // same modules as the grid's code icon
    if (sp.id == "group" || sp.id == "group_in" || sp.id == "group_out" || sp.id == "vst_plugin" || sp.isAudioOut) return -1;
    return id;
}

juce::Rectangle<float> PanelCanvas::codeBadge (const PanelWidget& w) const
{
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    const auto lb = lockBadge (w);
    // v46: right after the name on module cards and module displays (titled components)
    if (w.showLabel && w.label.isNotEmpty() && (w.type == WType::Group || w.type == WType::ModuleView))
    {
        const float fs = juce::jlimit (6.0f, 96.0f, w.fontSize);
        const juce::String t = w.type == WType::Group ? w.label.toUpperCase() : w.label;
        const float tw = juce::GlyphArrangement::getStringWidth (uiFont (fs, true), t);
        const auto r = w.r.toFloat();
        const float x0 = r.getX() + (w.type == WType::Group ? 12.0f : 8.0f);
        const float cy = w.type == WType::Group ? r.getY() + 6.0f + (fs + 4.0f) * 0.5f : r.getY() + (fs + 6.0f) * 0.5f;
        const float cx = juce::jmin (x0 + tw + 6.0f * px + 12.0f * px, lb.getX() - 15.0f * px);
        return juce::Rectangle<float> (24.0f * px, 16.0f * px).withCentre ({ cx, cy });
    }
    return juce::Rectangle<float> (24.0f * px, 16.0f * px).withCentre ({ lb.getX() - 15.0f * px, lb.getCentreY() });   // to the left of the padlock
}

bool PanelCanvas::codeBadgeVisible (const PanelWidget& w) const
{
    return codeBadges.count (w.id) != 0;
}

// v41: which components show the </> icon. A module card (frame) shows ONE icon for everything inside it; a module
// display / drawn table outside a card always shows its own; other bound controls outside a card on hover / selection.
void PanelCanvas::updateCodeBadges()
{
    codeBadges.clear();
    if (! owner.editMode || owner.previewing || ! owner.onOpenCode) return;
    auto& ws = owner.model.widgets;
    std::set<int> codeable;
    {
        const juce::ScopedLock sl (owner.proc.patchLock);
        for (auto& n : owner.proc.patch.nodes)
        {
            if (n.node == nullptr) continue;
            const auto& sp = n.node->spec;
            if (sp.id == "group" || sp.id == "group_in" || sp.id == "group_out" || sp.id == "vst_plugin" || sp.isAudioOut) continue;
            codeable.insert (n.id);
        }
    }
    auto direct = [&codeable] (const PanelWidget& w)
    {
        for (auto& b : w.b) if (b.kind >= 2 && b.kind <= 5 && codeable.count (b.node)) return b.node;
        return -1;
    };
    // module cards first
    std::vector<std::pair<juce::Rectangle<int>, int>> cards;
    for (auto& g : ws)
    {
        if (g.type != WType::Group || ! owner.model.onPage (g)) continue;
        int id = direct (g);
        bool mixed = false;
        if (id < 0)
            for (auto& o : ws)
            {
                if (o.id == g.id || ! g.r.contains (o.r.getCentre()) || ! owner.model.onPage (o)) continue;
                const int n = direct (o);
                if (n < 0) continue;
                if (id >= 0 && id != n) { mixed = true; break; }
                id = n;
            }
        if (id >= 0 && ! mixed) { codeBadges[g.id] = id; cards.push_back ({ g.r, id }); }
    }
    for (auto& w : ws)
    {
        if (w.type == WType::Group || ! owner.model.onPage (w)) continue;
        const int id = direct (w);
        if (id < 0) continue;
        bool inCard = false;
        for (auto& [r, cid] : cards) if (cid == id && r.contains (w.r.getCentre())) { inCard = true; break; }
        if (inCard) continue;
        const bool always = w.type == WType::ModuleView || w.type == WType::WaveDraw;
        if (always || owner.isSelected (w.id) || w.id == hoverWidget) codeBadges[w.id] = id;
    }
}

bool PanelCanvas::lockBadgeVisible (const PanelWidget& w) const
{
    if (! owner.editMode || owner.previewing || ! owner.model.onPage (w)) return false;
    if (w.locked) return true;
    return (owner.isSelected (w.id) || w.id == hoverWidget) && ! owner.model.layoutLocked (w);
}

juce::Rectangle<int> PanelCanvas::headerArea (const PanelWidget& w) const
{
    const float fs = juce::jlimit (6.0f, 96.0f, w.fontSize);
    const auto r = w.r;
    switch (w.type)
    {
        case WType::Group:      return { r.getX() + 8, r.getY() + 1, juce::jmax (40, r.getWidth() - 60), (int) fs + 12 };
        case WType::ModuleView:
        case WType::Scope:
        case WType::Spectrum:   return { r.getX() + 2, r.getY(), juce::jmax (40, r.getWidth() - 60), (int) fs + 8 };
        case WType::Label:      return r;
        default:                return {};
    }
}

void PanelCanvas::startRename (int id)
{
    auto* w = owner.model.find (id);
    if (w == nullptr) return;
    auto area = headerArea (*w);
    if (area.isEmpty()) return;
    commitRename (true);
    renameId = id;
    renameEd = std::make_unique<juce::TextEditor>();
    auto& te = *renameEd;
    te.setFont (uiFont (juce::jlimit (8.0f, 96.0f, w->fontSize), true));
    te.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff0b0d11));
    te.setColour (juce::TextEditor::textColourId, w->textColour);
    te.setColour (juce::TextEditor::outlineColourId, col::select);
    te.setColour (juce::TextEditor::focusedOutlineColourId, col::select);
    te.setColour (juce::TextEditor::highlightColourId, col::select.withAlpha (0.35f));
    te.setIndents (4, 1);
    te.setText (w->label, false);
    te.selectAll();
    te.setBounds (area.withHeight (juce::jmax (area.getHeight(), (int) w->fontSize + 10)));
    juce::Component::SafePointer<PanelCanvas> safe (this);
    te.onReturnKey = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (true); }); };
    te.onEscapeKey = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (false); }); };
    te.onFocusLost = [safe] { if (safe) juce::MessageManager::callAsync ([safe] { if (safe) safe->commitRename (true); }); };
    addAndMakeVisible (te);
    te.grabKeyboardFocus();
}

void PanelCanvas::commitRename (bool keep)
{
    if (renameEd == nullptr) return;
    auto ed = std::move (renameEd);              // the editor goes away whatever happens next
    const auto text = ed->getText().trim();
    removeChildComponent (ed.get());
    if (keep)
        if (auto* w = owner.model.find (renameId))
            if (text != w->label)
            {
                owner.pushUndo();
                w->label = text;
                if (text.isNotEmpty()) w->showLabel = true;
                owner.changed (false);
            }
    renameId = -1;
    repaint();
}

juce::Rectangle<float> PanelCanvas::deleteBadge() const
{
    if (! owner.editMode || owner.sel.empty()) return {};
    juce::Rectangle<int> bb;
    bool anyUnlocked = false;
    for (int id : owner.sel) if (auto* w = owner.model.find (id)) { bb = bb.isEmpty() ? w->r : bb.getUnion (w->r); anyUnlocked |= ! owner.model.layoutLocked (*w); }
    if (bb.isEmpty() || ! anyUnlocked) return {};
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    const float d = 18.0f * px;
    // just inside the top-right corner, clear of the corner resize handle; above the selection when it is tiny
    auto r = juce::Rectangle<float> (d, d).withCentre ({ (float) bb.getRight() - 16.0f * px, (float) bb.getY() + 16.0f * px });
    if ((float) bb.getWidth() < 60.0f * px || (float) bb.getHeight() < 44.0f * px) r = r.withCentre ({ (float) bb.getRight() + 4.0f * px, (float) bb.getY() - 14.0f * px });
    return r.constrainedWithin (getLocalBounds().toFloat());
}

juce::Rectangle<float> PanelCanvas::tabCloseBadge (const PanelWidget& w) const
{
    if (! owner.editMode || w.type != WType::PageTabs || w.tabNames.isEmpty() || ! owner.isSelected (w.id)) return {};
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    const float d = 16.0f * px;
    const float tabWidth = (float) w.r.getWidth() / (float) w.tabNames.size();
    const float x = (float) w.r.getX() + (float) (w.tabIndex + 1) * tabWidth - d * 0.65f;
    const float y = (float) w.r.getY() + d * 0.65f;
    return juce::Rectangle<float> (d, d).withCentre ({ x, y });
}

juce::Rectangle<float> PanelCanvas::tabAddBadge (const PanelWidget& w) const
{
    if (! owner.editMode || w.type != WType::PageTabs || w.tabNames.isEmpty() || ! owner.isSelected (w.id)) return {};
    const float px = 1.0f / std::max (0.05f, owner.viewScale());
    const float d = 16.0f * px;
    auto centre = juce::Point<float> ((float) w.r.getRight() + d * 0.45f, (float) w.r.getY() + d * 0.65f);
    if (centre.x + d * 0.5f > (float) getWidth())
        centre = { (float) w.r.getRight() - d * 0.65f, (float) w.r.getBottom() - d * 0.65f };
    return juce::Rectangle<float> (d, d).withCentre (centre);
}

int PanelCanvas::handleAt (juce::Point<int> p) const
{
    if (owner.sel.size() != 1) return -1;
    auto* w = owner.model.find (*owner.sel.begin());
    if (! w || owner.model.layoutLocked (*w)) return -1;
    const auto r = w->r.toFloat();
    const float hs = 9.0f / std::max (0.05f, owner.viewScale());
    const juce::Point<float> pts[8] = { r.getTopLeft(), { r.getCentreX(), r.getY() }, r.getTopRight(), { r.getRight(), r.getCentreY() },
                                        r.getBottomRight(), { r.getCentreX(), r.getBottom() }, r.getBottomLeft(), { r.getX(), r.getCentreY() } };
    for (int i = 0; i < 8; ++i) if (juce::Rectangle<float> (hs, hs).withCentre (pts[i]).contains (p.toFloat())) return i;
    return -1;
}

juce::Rectangle<float> PanelCanvas::graphArea (const PanelWidget& w) const
{
    auto rr = w.r.toFloat();
    if (w.showLabel && w.label.isNotEmpty()) rr.removeFromTop (juce::jlimit (6.0f, 96.0f, w.fontSize) + 6.0f);
    auto plot = rr.reduced (4.0f, 2.0f).withTrimmedBottom (2.0f);
    // Keep graph drawing and handle hit testing in the same coordinates.
    if (owner.gridDisplay && plot.getHeight() >= 80.0f)
        if (auto* n = owner.proc.patch.find (w.b[0].node))
        {
            const auto& sp = n->node->spec;
            const auto& gd = graphs::graphFor (sp);
            if (gd.kind != graphs::Kind::None && graphs::hasSecondaryDisplay (sp.editor, gd.kind)
                && ! modern::handles (sp.editor) && codeview::displayHeight (*n->node) <= 0)
                plot.setHeight (juce::jlimit (0.35f * plot.getHeight(), 0.65f * plot.getHeight(), (float) graphs::graphHeight (gd)));
        }
    return plot;
}

void PanelCanvas::applySmartGuides (juce::Rectangle<int>& r, bool resize, int h)
{
    guideX.clear(); guideY.clear();
    if (! owner.smartGuides) return;
    const int thr = juce::jmax (2, (int) std::lround (6.0f / std::max (0.05f, owner.viewScale())));
    std::vector<int> cx { 0, owner.model.w / 2, owner.model.w }, cy { 0, owner.model.h / 2, owner.model.h };
    for (auto& w : owner.model.widgets)
    {
        if (owner.isSelected (w.id) || (! resize && startRects.count (w.id))) continue;
        cx.insert (cx.end(), { w.r.getX(), w.r.getCentreX(), w.r.getRight() });
        cy.insert (cy.end(), { w.r.getY(), w.r.getCentreY(), w.r.getBottom() });
    }
    // which edges of the rectangle may move
    const bool L = ! resize || h == 0 || h == 6 || h == 7, R = ! resize || h == 2 || h == 3 || h == 4, Cx = ! resize;
    const bool T = ! resize || h == 0 || h == 1 || h == 2, B = ! resize || h == 4 || h == 5 || h == 6, Cy = ! resize;
    auto best = [thr] (const std::vector<int>& cands, std::initializer_list<std::pair<int, bool>> edges, int& diff, int& at)
    {
        int bd = thr + 1;
        for (auto [e, ok] : edges)
            if (ok) for (int c : cands) if (std::abs (c - e) < bd) { bd = std::abs (c - e); diff = c - e; at = c; }
        return bd <= thr;
    };
    int dx = 0, ax = 0, dy = 0, ay = 0;
    if (best (cx, { { r.getX(), L }, { r.getCentreX(), Cx }, { r.getRight(), R } }, dx, ax))
    {
        if (! resize) r.translate (dx, 0);
        else if (h == 0 || h == 6 || h == 7) r.setLeft (r.getX() + dx);
        else r.setRight (r.getRight() + dx);
        guideX.push_back (ax);
    }
    if (best (cy, { { r.getY(), T }, { r.getCentreY(), Cy }, { r.getBottom(), B } }, dy, ay))
    {
        if (! resize) r.translate (0, dy);
        else if (h == 0 || h == 1 || h == 2) r.setTop (r.getY() + dy);
        else r.setBottom (r.getBottom() + dy);
        guideY.push_back (ay);
    }
}

void PanelCanvas::mouseDown (const juce::MouseEvent& e)
{
    if (choiceMenuOpen) { juce::PopupMenu::dismissAllActiveMenus(); return; }
    if (owner.quick.isVisible()) { owner.quick.dismiss(); if (! e.mods.isPopupMenu()) return; }
    grabKeyboardFocus();
    auto& m = owner.model;
    active = -1; op = Op::None; pushedUndo = false; handle = -1;
    movedSinceDown = false; clearOnClick = false;
    guideX.clear(); guideY.clear();
    startPos = e.getPosition();
    if (e.mods.isMiddleButtonDown() || (owner.editMode && e.mods.isAltDown() && widgetAt (e.getPosition()) < 0))
    {
        op = Op::Pan; panStart = owner.pan; owner.fit = false;
        startPos = e.getEventRelativeTo (&owner).getPosition();
        return;
    }
    if (owner.productOnly && ! owner.editMode && e.mods.isPopupMenu())
    {
        if (const auto* w = m.find (widgetAt (e.getPosition())))
        {
            const int id = w->moduleCardNode >= 0 ? w->moduleCardNode :
                ((w->b[0].kind == 2 || w->b[0].kind == 3) ? w->b[0].node : -1);
            if (id >= 0)
            {
                showRandomMenu (owner.proc, id, this, [safe = juce::Component::SafePointer<PanelCanvas> (this)]
                { if (safe) { safe->owner.proc.finishUndoEdit(); safe->repaint(); } });
                return;
            }
        }
    }
    if (owner.editMode)
    {
        if ((e.mods.isCtrlDown() || e.mods.isCommandDown()))
            if (auto* tabWidget = owner.model.find (widgetAt (e.getPosition())); tabWidget && tabWidget->type == WType::PageTabs && ! tabWidget->tabNames.isEmpty())
            {
                const int count = tabWidget->tabNames.size();
                const int next = juce::jlimit (0, count - 1, (int) ((e.position.x - (float) tabWidget->r.getX()) / ((float) tabWidget->r.getWidth() / (float) count)));
                tabWidget->tabIndex = next;
                owner.changed (false);
                return;
            }
        if (e.mods.isPopupMenu())
        {
            const int id = widgetAt (e.getPosition());
            if (id < 0) { owner.showQuickAdd (e.getPosition()); return; }       // like the GRID: right-click on empty space = add
            if (! owner.isSelected (id)) owner.select (id);
            juce::PopupMenu pm;
            const bool any = ! owner.sel.empty();
            pm.addSectionHeader ("Align selection");
            pm.addItem (20, "Align left", any); pm.addItem (21, "Align horizontal centres", any); pm.addItem (22, "Align right", any);
            pm.addItem (23, "Align top", any); pm.addItem (24, "Align vertical centres", any); pm.addItem (25, "Align bottom", any);
            pm.addSeparator();
            pm.addItem (1, "Cut", any); pm.addItem (2, "Copy", any); pm.addItem (3, "Paste"); pm.addItem (4, "Duplicate", any); pm.addItem (5, "Delete", any);
            pm.addSeparator();
            pm.addItem (6, "Bring to front", any); pm.addItem (7, "Send to back", any);
            pm.addItem (8, owner.primaryWidget() && owner.primaryWidget()->locked ? "Unlock" : "Lock", any);
            pm.addItem (10, "Duplicate as array...", any);
            {
                static const char* names[10] = { "Teal", "Orange", "Red", "Blue", "Violet", "Green", "Yellow", "Pink", "Grey", "Sky" };
                juce::PopupMenu tcm, ccm;
                for (int k = 0; k < 10; ++k) { tcm.addColouredItem (200 + k, names[k], juce::Colour (kPalette[k])); ccm.addColouredItem (220 + k, names[k], juce::Colour (kPalette[k])); }
                tcm.addItem (230, "White"); tcm.addItem (231, "Default");
                pm.addSubMenu ("Text / header colour", tcm, any);
                pm.addSubMenu ("Colour", ccm, any);
                if (auto* pw = owner.primaryWidget()) if (! headerArea (*pw).isEmpty()) pm.addItem (11, "Rename...");
            }
            pm.addSeparator();
            juce::PopupMenu add;
            for (int t = 0; t < (int) WType::Num; ++t) add.addItem (100 + t, wTypeName ((WType) t));
            pm.addSubMenu ("Add component here", add);
            pm.addItem (9, "Select all");
            juce::Component::SafePointer<PanelDesigner> safe (&owner);
            const auto at = e.getPosition();
            pm.showMenuAsync (juce::PopupMenu::Options(), [safe, at] (int r)
            {
                if (! safe || r <= 0) return;
                switch (r)
                {
                    case 1: safe->cutSelected(); break;   case 2: safe->copySelected(); break;  case 3: safe->paste(); break;
                    case 4: safe->duplicateSelected(); break; case 5: safe->deleteSelected(); break;
                    case 6: safe->zOrder (0); break;      case 7: safe->zOrder (1); break;      case 8: safe->toggleLock(); break;
                    case 9: safe->selectAll(); break;
                    case 10: safe->showArrayDialog(); break;
                    case 11: safe->canvas.startRename (safe->primary); break;
                    case 20: case 21: case 22: case 23: case 24: case 25: safe->align (r - 20); break;
                    default:
                        if (r >= 200 && r <= 231)
                        {
                            safe->pushUndo();
                            const juce::Colour c = r == 230 ? juce::Colours::white : r == 231 ? juce::Colour (0xffe9edf3) : juce::Colour (kPalette[(r - 200) % 10]);
                            for (int id : safe->sel) if (auto* w = safe->model.find (id)) (r >= 220 && r < 230 ? w->colour : w->textColour) = c;
                            safe->changed (false);
                        }
                        else if (r >= 100) safe->addWidget ((WType) (r - 100), at);
                        break;
                }
            });
            return;
        }
        for (int id : owner.sel)
            if (auto* tabs = owner.model.find (id); tabs && tabAddBadge (*tabs).contains (e.position))
            { owner.addTab (id); return; }
            else if (tabs && tabCloseBadge (*tabs).contains (e.position)) { owner.deleteTab (id, tabs->tabIndex); return; }
        {
            const auto& ws = owner.model.widgets;
            for (int i = (int) ws.size() - 1; i >= 0; --i)
            {
                const auto& w = ws[(size_t) i];
                if (codeBadgeVisible (w) && codeBadge (w).contains (e.position) && ! e.mods.isPopupMenu())   // v40
                {
                    if (const int nid = codeBadges[w.id]; nid >= 0 && owner.onOpenCode) owner.onOpenCode (nid);
                    return;
                }
                if (! lockBadgeVisible (w) || ! lockBadge (w).contains (e.position)) continue;
                const int id = w.id;
                const bool lockIt = ! w.locked;
                owner.pushUndo();
                if (owner.isSelected (id)) { for (int s : owner.sel) if (auto* x = owner.model.find (s)) x->locked = lockIt; }
                else if (auto* x = owner.model.find (id)) x->locked = lockIt;
                owner.changed (false);
                repaint();
                return;
            }
        }
        if (auto xb = deleteBadge(); ! xb.isEmpty() && xb.contains (e.position) && ! e.mods.isPopupMenu())
        {
            owner.deleteSelected();
            return;
        }
        if (auto* hit = m.find (widgetAt (e.getPosition())); hit && m.layoutLocked (*hit))
        {
            beginPlayGesture (e);
            return;
        }
        handle = handleAt (e.getPosition());
        if (handle >= 0)
        {
            active = *owner.sel.begin();
            startR = owner.model.find (active)->r;
            op = Op::Resize;
            return;
        }
        active = widgetAt (e.getPosition());
        if (active < 0)
        {
            const bool modifier = e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isCtrlDown();
            if (owner.leftDragPans && ! modifier)
            {
                // like the GRID: left-drag on empty space pans, a click without moving clears the selection
                op = Op::Pan; panStart = owner.pan; owner.fit = false; clearOnClick = true;
                startPos = e.getEventRelativeTo (&owner).getPosition();
                setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                return;
            }
            const bool additive = owner.leftDragPans ? (e.mods.isCommandDown() || e.mods.isCtrlDown()) : modifier;
            op = Op::Marquee; marquee = {};
            marqueeBase = additive ? owner.sel : std::set<int>();
            if (! additive) owner.selectSet ({});
            return;
        }
        if (e.mods.isShiftDown() || e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            if (owner.isSelected (active)) { auto s = owner.sel; s.erase (active); owner.selectSet (s); active = -1; return; }
            owner.select (active, true);
        }
        else if (! owner.isSelected (active)) owner.select (active);
        else { owner.primary = active; owner.refreshProps(); }
        // Capture membership once, before moving across other cards. Keep the
        // selection on the headers so modifier-click can toggle entire cards.
        auto moving = owner.sel;
        for (int id : owner.sel)
        {
            const auto* card = m.find (id);
            if (! card || card->type != WType::Group || card->moduleCardNode < 0 || card->locked) continue;
            for (const auto& child : m.widgets)
            {
                if (child.type == WType::Group || child.moduleCardNode >= 0
                    || child.page != card->page || child.tabGroup != card->tabGroup
                    || child.tabIndex != card->tabIndex || ! card->r.contains (child.r.getCentre())) continue;
                const auto& binding = child.b[0];
                if ((binding.kind == 2 || binding.kind == 3) && binding.node != card->moduleCardNode) continue;
                moving.insert (child.id);
            }
        }
        if (e.mods.isAltDown())
        {
            owner.selectSet (moving);
            owner.duplicateSelected();
            moving = owner.sel;
            pushedUndo = true;
        }
        startRects.clear();
        for (int id : moving) if (auto* w = m.find (id)) if (! m.layoutLocked (*w)) startRects[id] = w->r;
        op = startRects.empty() ? Op::None : Op::Move;
        return;
    }
    beginPlayGesture (e);
}

void PanelCanvas::beginPlayGesture (const juce::MouseEvent& e)
{
    auto& m = owner.model;
    active = widgetAt (e.getPosition());
    auto* w = m.find (active);
    if (! w) return;
    switch (w->type)
    {
        case WType::Knob: case WType::SliderH: case WType::SliderV: case WType::NumberBox: case WType::Wheel:
            owner.ctrlBegin (*w, 0);
            startNorm = owner.ctrlGet (*w, 0);
            op = Op::Value;
            if (e.getNumberOfClicks() > 1 || e.mods.isCommandDown()) { owner.ctrlSet (*w, 0, owner.ctrlDefault (*w, 0)); op = Op::None; owner.ctrlEnd (*w, 0); break; }
            if (w->type == WType::SliderH || w->type == WType::SliderV) mouseDrag (e);
            break;
        case WType::Toggle:
            owner.ctrlBegin (*w, 0);
            owner.ctrlSet (*w, 0, owner.ctrlGet (*w, 0) > 0.5f ? 0.0f : 1.0f);
            owner.ctrlEnd (*w, 0);
            break;
        case WType::Button:
            owner.ctrlBegin (*w, 0);
            if (w->style == 1) { owner.ctrlSet (*w, 0, owner.ctrlGet (*w, 0) > 0.5f ? 0.0f : 1.0f); owner.ctrlEnd (*w, 0); }
            else { owner.ctrlSet (*w, 0, 1.0f); op = Op::Value; }
            break;
        case WType::Dropdown:
        {
            const auto items = owner.choicesFor (w->b[0]);
            if (items.isEmpty()) break;
            if (w->style == 1)   // segmented: the clicked segment is the choice
            {
                const int n = items.size();
                const int idx = juce::jlimit (0, n - 1, (int) ((e.position.x - (float) w->r.getX()) / juce::jmax (1.0f, (float) w->r.getWidth() / (float) n)));
                owner.beginGesture (w->b[0]);
                owner.setNorm (w->b[0], n > 1 ? (float) idx / (float) (n - 1) : 0.0f);
                owner.endGesture (w->b[0]);
                break;
            }
            juce::PopupMenu pm;
            const int cur = juce::roundToInt (owner.getNorm (w->b[0]) * (float) std::max (1, items.size() - 1));
            for (int i = 0; i < items.size(); ++i) pm.addItem (i + 1, items[i], true, i == cur);
            juce::Component::SafePointer<PanelCanvas> safe (this);
            const auto b = w->b[0];
            const int n = items.size();
            choiceMenuOpen = true;
            pm.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withParentComponent (&owner)
                                .withTargetScreenArea (localAreaToGlobal (w->r)), [safe, b, n] (int r)
            {
                if (!safe) return;
                safe->choiceMenuOpen = false;
                if (r <= 0 || !safe->isShowing()) return;
                safe->owner.beginGesture (b);
                safe->owner.setNorm (b, n > 1 ? (float) (r - 1) / (float) (n - 1) : 0.0f);
                safe->owner.endGesture (b);
                safe->repaint();
            });
            break;
        }
        case WType::XYPad:
            owner.ctrlBegin (*w, 0); owner.ctrlBegin (*w, 1);
            op = Op::XY; mouseDrag (e);
            break;
        case WType::ModuleView:
        {
            if (e.getNumberOfClicks() > 1 && w->b[0].kind == 2 && owner.onOpenModuleEditor) break;
            const juce::ScopedLock sl (owner.proc.patchLock);
            if (auto* n = owner.proc.patch.find (w->b[0].node))
            {
                if (modern::handles (n->node->spec.editor))
                {
                    const auto a = graphArea (*w);
                    auto& pr = owner.proc;
                    modern::destinationPicker() = [&pr] (sg::Node& m, int slot) { pickModMatrixDestination (pr, m, slot); };
                    owner.proc.pushUndo (juce::String (n->node->spec.name).toLowerCase());
                    if (modern::begin (*n->node, a, e.position, a.getWidth() >= 360.0f && a.getHeight() >= 200.0f, modernSt)) op = Op::Modern;
                    break;
                }
                if (codeview::displayHeight (*n->node) > 0)
                {
                    const auto a = graphArea (*w);
                    codeview::mouse (*n->node, e.position - a.getTopLeft(), true, true);
                    op = Op::CodeView;
                    break;
                }
                const auto& gd = graphs::graphFor (n->node->spec);
                const int hh = graphs::hitHandle (graphArea (*w), *n->node, gd, e.position);
                if (hh >= 0)
                {
                    if (e.getNumberOfClicks() > 1) { owner.proc.pushUndo ("reset"); graphs::resetOwned (*n->node, gd); break; }
                    owner.proc.pushUndo ("panel graph");
                    handle = hh; op = Op::Graph;
                }
            }
            break;
        }
        case WType::WaveDraw:
            if (w->b[0].kind == 5)
            {
                owner.proc.pushUndo ("draw wave");
                waveEdit = owner.waveTable (w->b[0]);
                op = Op::WaveDraw;
                waveDrawAt (*w, e.position, true);
            }
            break;
        case WType::Pad:
        {
            // velocity from where the pad is hit: top = loud
            const float vel = juce::jlimit (0.3f, 1.0f, 1.0f - 0.7f * (e.position.y - w->r.toFloat().getY()) / juce::jmax (1.0f, w->r.toFloat().getHeight()));
            owner.triggerPad (*w, true, vel);
            op = Op::Value;
            break;
        }
        case WType::PageTabs:
        {
            if (! w->tabNames.isEmpty())
            {
                const int n = w->tabNames.size();
                w->tabIndex = juce::jlimit (0, n - 1, (int) ((e.position.x - (float) w->r.getX()) / ((float) w->r.getWidth() / (float) n)));
                owner.changed (false);
            }
            else
            {
                const int n = juce::jmax (1, m.pages.size());
                owner.setPage (juce::jlimit (0, n - 1, (int) ((e.position.x - (float) w->r.getX()) / ((float) w->r.getWidth() / (float) n))));
            }
            break;
        }
        case WType::Snapshot:
        {
            const int slot = juce::jlimit (0, 7, (int) ((e.position.x - (float) w->r.getX()) / ((float) w->r.getWidth() / 8.0f)));
            if (e.mods.isAltDown()) { m.snapshots.erase (slot); owner.changed (false); }
            else if (e.mods.isShiftDown() || e.mods.isPopupMenu() || ! owner.hasSnapshot (slot)) owner.storeSnapshot (slot);
            else owner.recallSnapshot (slot, w->glideMs);
            break;
        }
        default: break;
    }
    repaint();
}

void PanelCanvas::mouseDrag (const juce::MouseEvent& e)
{
    if (op == Op::WaveDraw) { if (auto* ww = owner.model.find (active)) waveDrawAt (*ww, e.position, false); repaint(); return; }
    if (e.getDistanceFromDragStart() > 3) movedSinceDown = true;
    if (op == Op::Pan)
    {
        const auto d = e.getEventRelativeTo (&owner).getPosition() - startPos;
        owner.pan = panStart + d.toFloat();
        owner.layoutCanvas();
        return;
    }
    if (op == Op::Marquee)
    {
        marquee = juce::Rectangle<int> (startPos, e.getPosition());
        auto s = marqueeBase;
        for (auto& w : owner.model.widgets) if (owner.model.onPage (w) && marquee.intersects (w.r)) s.insert (w.id);
        owner.selectSet (s);
        repaint();
        return;
    }
    const int grid = owner.snapGrid && ! e.mods.isCommandDown() ? std::max (1, owner.model.grid) : 1;
    auto snap = [grid] (int v) { return (int) std::lround ((double) v / grid) * grid; };
    if (op == Op::Move)
    {
        if (e.getDistanceFromDragStart() < 2 && ! pushedUndo) return;
        if (! pushedUndo) { owner.pushUndo(); pushedUndo = true; }
        auto d = e.getPosition() - startPos;
        if (e.mods.isShiftDown()) { if (std::abs (d.x) > std::abs (d.y)) d.y = 0; else d.x = 0; }   // constrain axis
        juce::Rectangle<int> bb;
        for (auto& [id, r0] : startRects) bb = bb.isEmpty() ? r0 : bb.getUnion (r0);
        auto moved = bb.translated (d.x, d.y);
        moved.setPosition (snap (moved.getX()), snap (moved.getY()));
        applySmartGuides (moved, false, -1);
        moved.setPosition (juce::jlimit (0, juce::jmax (0, owner.model.w - moved.getWidth()), moved.getX()),
                           juce::jlimit (0, juce::jmax (0, owner.model.h - moved.getHeight()), moved.getY()));
        const auto delta = moved.getPosition() - bb.getPosition();
        for (auto& [id, r0] : startRects) if (auto* w = owner.model.find (id)) w->r = r0.translated (delta.x, delta.y);
        owner.layoutCanvas();
        owner.refreshProps();
        repaint();
        return;
    }
    if (op == Op::Resize)
    {
        auto* w = owner.model.find (active);
        if (! w) return;
        if (! pushedUndo) { owner.pushUndo(); pushedUndo = true; }
        const auto d = e.getPosition() - startPos;
        auto r = startR;
        const int h = handle;
        if (h == 0 || h == 6 || h == 7) r.setLeft (snap (startR.getX() + d.x));
        if (h == 2 || h == 3 || h == 4) r.setRight (snap (startR.getRight() + d.x));
        if (h == 0 || h == 1 || h == 2) r.setTop (snap (startR.getY() + d.y));
        if (h == 4 || h == 5 || h == 6) r.setBottom (snap (startR.getBottom() + d.y));
        if (e.mods.isShiftDown() && startR.getHeight() > 0 && (h == 0 || h == 2 || h == 4 || h == 6))
        {   // keep aspect
            const float a = (float) startR.getWidth() / (float) startR.getHeight();
            const int nh = juce::roundToInt ((float) r.getWidth() / a);
            if (h == 0 || h == 2) r.setTop (r.getBottom() - nh); else r.setBottom (r.getY() + nh);
        }
        applySmartGuides (r, true, h);
        if (r.getWidth() < 8) { if (h == 0 || h == 6 || h == 7) r.setLeft (r.getRight() - 8); else r.setWidth (8); }
        if (r.getHeight() < 6) { if (h == 0 || h == 1 || h == 2) r.setTop (r.getBottom() - 6); else r.setHeight (6); }
        w->r = r;
        owner.layoutCanvas();
        owner.refreshProps();
        repaint();
        return;
    }
    auto* w = owner.model.find (active);
    if (! w) return;
    const auto r = w->r.toFloat();
    if (op == Op::Value)
    {
        float v = startNorm;
        const float sens = e.mods.isShiftDown() ? 900.0f : 200.0f;
        switch (w->type)
        {
            case WType::Knob: case WType::NumberBox:
                v = startNorm + ((float) (startPos.y - e.y) + (float) (e.x - startPos.x) * 0.3f) / sens; break;
            case WType::Wheel:
                v = startNorm + (float) (startPos.y - e.y) / (r.getHeight() * (e.mods.isShiftDown() ? 4.0f : 1.0f)); break;
            case WType::SliderH:
                v = (e.position.x - r.getX() - 4.0f) / (r.getWidth() - 8.0f); break;
            case WType::SliderV:
            {
                const float lh = (w->showLabel && w->label.isNotEmpty()) || w->showValue ? juce::jlimit (6.0f, 96.0f, w->fontSize) + 5.0f : 0.0f;
                v = (r.getBottom() - lh - 4.0f - e.position.y) / (r.getHeight() - lh - 8.0f); break;
            }
            default: return;
        }
        owner.ctrlSet (*w, 0, juce::jlimit (0.0f, 1.0f, v));
    }
    else if (op == Op::XY)
    {
        auto pad = r;
        if ((w->showLabel && w->label.isNotEmpty()) || w->showValue) pad.removeFromBottom (juce::jlimit (6.0f, 96.0f, w->fontSize) + 5.0f);
        owner.ctrlSet (*w, 0, juce::jlimit (0.0f, 1.0f, (e.position.x - pad.getX()) / pad.getWidth()));
        owner.ctrlSet (*w, 1, juce::jlimit (0.0f, 1.0f, (pad.getBottom() - e.position.y) / pad.getHeight()));
    }
    else if (op == Op::Modern)
    {
        const juce::ScopedLock sl (owner.proc.patchLock);
        if (modernSt.target >= 0 && modernSt.target != 100)
            if (auto* n = owner.proc.patch.find (w->b[0].node))
            {
                const auto a = graphArea (*w);
                modern::drag (*n->node, a, e.position, a.getWidth() >= 360.0f && a.getHeight() >= 200.0f, modernSt, e.mods.isShiftDown());
            }
    }
    else if (op == Op::CodeView)
    {
        const juce::ScopedLock sl (owner.proc.patchLock);
        if (auto* n = owner.proc.patch.find (w->b[0].node)) codeview::mouse (*n->node, e.position - graphArea (*w).getTopLeft(), true, true);
    }
    else if (op == Op::Graph)
    {
        const juce::ScopedLock sl (owner.proc.patchLock);
        if (auto* n = owner.proc.patch.find (w->b[0].node))
            graphs::dragHandle (graphArea (*w), *n->node, graphs::graphFor (n->node->spec), handle, e.position, e.mods.isShiftDown());
    }
    repaint();
}

void PanelCanvas::waveDrawAt (const PanelWidget& w, juce::Point<float> p, bool first)
{
    if (waveEdit.empty()) return;
    auto a = w.r.toFloat();
    if (w.showLabel && w.label.isNotEmpty()) a.removeFromTop (juce::jlimit (6.0f, 96.0f, w.fontSize) + 4.0f);
    const int N = (int) waveEdit.size();
    const float xn = juce::jlimit (0.0f, 0.9999f, (p.x - a.getX()) / juce::jmax (1.0f, a.getWidth()));
    const float yv = juce::jlimit (-1.0f, 1.0f, (a.getCentreY() - p.y) / juce::jmax (1.0f, a.getHeight() * 0.45f));
    auto put = [&] (float x, float v) { waveEdit[(size_t) juce::jlimit (0, N - 1, (int) (x * (float) N))] = v; };
    if (first || waveLastX < 0.0f) put (xn, yv);
    else
    {
        const int steps = juce::jmax (1, (int) (std::abs (xn - waveLastX) * (float) N) + 1);
        for (int i = 0; i <= steps; ++i) { const float t = (float) i / (float) steps; put (waveLastX + (xn - waveLastX) * t, waveLastY + (yv - waveLastY) * t); }
    }
    waveLastX = xn; waveLastY = yv;
    owner.setWaveTable (w.b[0], waveEdit);       // the sound follows while drawing
}

void PanelCanvas::mouseUp (const juce::MouseEvent& e)
{
    if (op == Op::Modern) modernSt = modern::DragState();
    if (op == Op::WaveDraw) { waveLastX = -1.0f; if (auto* ww = owner.model.find (active)) owner.setWaveTable (ww->b[0], waveEdit); }
    if (op == Op::CodeView)
        if (auto* cw = owner.model.find (active))
        {
            const juce::ScopedLock sl (owner.proc.patchLock);
            const auto a = graphArea (*cw);
            if (auto* n = owner.proc.patch.find (cw->b[0].node)) codeview::mouse (*n->node, e.position - a.getTopLeft(), false, a.contains (e.position));
        }
    if (op == Op::Pan)
    {
        if (clearOnClick && ! movedSinceDown) owner.selectSet ({});
        setMouseCursor (juce::MouseCursor::NormalCursor);
        clearOnClick = false;
    }
    auto* w = owner.model.find (active);
    if (w && (op == Op::Value || op == Op::XY))
    {
        if (w->type == WType::Button && w->style != 1) owner.ctrlSet (*w, 0, 0.0f);                       // momentary (all but Latching)
        if (w->type == WType::Wheel && w->style == 1) owner.ctrlSet (*w, 0, owner.ctrlDefault (*w, 0));  // pitch wheel springs back
        if (w->type == WType::Pad) owner.triggerPad (*w, false, 0.0f);
        else owner.ctrlEnd (*w, 0);
        if (op == Op::XY) owner.ctrlEnd (*w, 1);
    }
    const bool structural = (op == Op::Move || op == Op::Resize) && pushedUndo;
    op = Op::None; handle = -1;
    guideX.clear(); guideY.clear(); marquee = {};
    if (structural) owner.changed (true);
    repaint();
}

void PanelCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int id = widgetAt (e.getPosition());
    auto* w = owner.model.find (id);
    if (w == nullptr) { if (owner.editMode) owner.showQuickAdd (e.getPosition()); return; }
    const bool editing = owner.editMode && ! owner.model.layoutLocked (*w);
    if (editing)
        if (auto ha = headerArea (*w); !ha.isEmpty() && ha.contains (e.getPosition())) { startRename (w->id); return; }
    if (! owner.editMode && w->type == WType::Group && w->moduleCardNode >= 0 && owner.onOpenModuleEditor)
    {
        owner.onOpenModuleEditor (w->moduleCardNode);
        return;
    }
    if (w->type == WType::ModuleView && w->b[0].kind == 2 && owner.onOpenModuleEditor)
    {
        owner.onOpenModuleEditor (w->b[0].node);
        return;
    }
    if (editing && needsBinding (w->type)) owner.chooseBinding (0);
}

void PanelCanvas::mouseMove (const juce::MouseEvent& e)
{
    owner.hoverPos = e.getPosition();
    if (owner.editMode)
    {
        const int hw = widgetAt (e.getPosition());
        if (hw != hoverWidget) { hoverWidget = hw; updateCodeBadges(); repaint(); }
        for (auto& w : owner.model.widgets)
            if ((lockBadgeVisible (w) && lockBadge (w).contains (e.position)) || (codeBadgeVisible (w) && codeBadge (w).contains (e.position)))
            { setMouseCursor (juce::MouseCursor::PointingHandCursor); repaint(); return; }
    }
    if (auto xb = deleteBadge(); ! xb.isEmpty())
    {
        const bool over = xb.contains (e.position);
        if (over != overDelete) { overDelete = over; repaint (xb.expanded (4.0f).toNearestInt()); }
        if (over) { setMouseCursor (juce::MouseCursor::PointingHandCursor); return; }
    }
    auto* hovered = owner.model.find (widgetAt (e.getPosition()));
    if (! owner.editMode || (hovered && owner.model.layoutLocked (*hovered)))
    {
        auto* w = hovered;
        setMouseCursor (w && (isControl (w->type) || w->type == WType::ModuleView) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        return;
    }
    const int h = handleAt (e.getPosition());
    if (h >= 0)
    {
        static const juce::MouseCursor::StandardCursorType cs[8] = {
            juce::MouseCursor::TopLeftCornerResizeCursor, juce::MouseCursor::TopEdgeResizeCursor, juce::MouseCursor::TopRightCornerResizeCursor,
            juce::MouseCursor::RightEdgeResizeCursor, juce::MouseCursor::BottomRightCornerResizeCursor, juce::MouseCursor::BottomEdgeResizeCursor,
            juce::MouseCursor::BottomLeftCornerResizeCursor, juce::MouseCursor::LeftEdgeResizeCursor };
        setMouseCursor (cs[h]);
        return;
    }
    auto* w = owner.model.find (widgetAt (e.getPosition()));
    setMouseCursor (w && ! w->locked ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
}

void PanelCanvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    // Ctrl + wheel over a component: its text gets larger / smaller (all selected components if it is selected)
    if (owner.editMode && (e.mods.isCtrlDown() || e.mods.isCommandDown()))
    {
        const int id = widgetAt (e.getPosition());
        if (id >= 0)
        {
            const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
            if (dy == 0.0f) return;
            std::set<int> ids = owner.isSelected (id) ? owner.sel : std::set<int> { id };
            const double now = juce::Time::getMillisecondCounterHiRes();
            if (now - lastTextZoom > 800.0) owner.pushUndo();
            lastTextZoom = now;
            for (int wid : ids)
                if (auto* w = owner.model.find (wid))
                {
                    if (w->type == WType::Rect || owner.model.layoutLocked (*w)) continue;          // a rectangle's "font size" is its corner radius
                    const float f = juce::jlimit (6.0f, 96.0f, std::round ((w->fontSize * (dy > 0 ? 1.1f : 1.0f / 1.1f)) * 2.0f) * 0.5f);
                    w->fontSize = f;
                    // a label grows with its text so it never clips
                    if (w->type == WType::Label && (float) w->r.getHeight() < f * 1.35f)
                        w->r.setHeight ((int) std::ceil (f * 1.35f));
                }
            owner.changed (false);
            owner.refreshProps();
            repaint();
            return;
        }
    }
    owner.wheelLikeGrid (e.getEventRelativeTo (&owner), d);
}

void PanelCanvas::mouseMagnify (const juce::MouseEvent& e, float s)
{
    if (owner.editMode) owner.zoomBy (s, e.getEventRelativeTo (&owner).position);
}

bool PanelCanvas::keyPressed (const juce::KeyPress& k)
{
    if (choiceMenuOpen && k.isKeyCode (juce::KeyPress::escapeKey))
    {
        juce::PopupMenu::dismissAllActiveMenus();
        return true;
    }
    if (! owner.editMode) return false;
    const auto m = k.getModifiers();
    const int code = k.getKeyCode();
    if (k.isKeyCode (juce::KeyPress::deleteKey) || k.isKeyCode (juce::KeyPress::backspaceKey)) { owner.deleteSelected(); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey)) { owner.selectSet ({}); return true; }
    // the same keys as the GRID tab
    if (! m.isAnyModifierKeyDown() && (code == 'M' || code == 'm')) { owner.setShowMinimap (! owner.showMinimap); return true; }
    if (! m.isAnyModifierKeyDown() && (code == 'F' || code == 'f')) { owner.zoomFit(); return true; }
    if (m.isCommandDown() && code == 'Z') { if (m.isShiftDown()) owner.proc.redo(); else owner.proc.undo(); owner.loadFromPatch(); return true; }
    if (m.isCommandDown() && code == 'Y') { owner.proc.redo(); owner.loadFromPatch(); return true; }
    if (k.isKeyCode (juce::KeyPress::tabKey) || k.isKeyCode (juce::KeyPress::spaceKey) || (m.isCommandDown() && code == 'F'))
    {
        auto mp = getMouseXYRelative();
        if (! getLocalBounds().contains (mp)) mp = getLocalBounds().getCentre();
        owner.showQuickAdd (mp);
        return true;
    }
    if (! m.isCommandDown() && (k.getTextCharacter() == '+' || k.getTextCharacter() == '=')) { owner.zoomBy (1.15f, owner.stageArea().getCentre().toFloat()); return true; }
    if (! m.isCommandDown() && k.getTextCharacter() == '-') { owner.zoomBy (1.0f / 1.15f, owner.stageArea().getCentre().toFloat()); return true; }
    if (m.isCommandDown())
    {
        if (code == 'D') { owner.duplicateSelected(); return true; }
        if (code == 'C') { owner.copySelected(); return true; }
        if (code == 'X') { owner.cutSelected(); return true; }
        if (code == 'V') { owner.paste(); return true; }
        if (code == 'A') { owner.selectAll(); return true; }
        if (code == 'L') { owner.toggleLock(); return true; }
        if (code == ']') { owner.zOrder (m.isShiftDown() ? 0 : 2); return true; }
        if (code == '[') { owner.zOrder (m.isShiftDown() ? 1 : 3); return true; }
        if (code == '0') { owner.zoomFit(); return true; }
        if (code == '1') { owner.zoomTo (1.0f); return true; }
        if (code == '=' || code == '+') { owner.zoomBy (1.25f, owner.getLocalBounds().getCentre().toFloat()); return true; }
        if (code == '-') { owner.zoomBy (0.8f, owner.getLocalBounds().getCentre().toFloat()); return true; }
    }
    const int s = m.isShiftDown() ? std::max (1, owner.model.grid) : 1;
    juce::Point<int> d;
    if (k.isKeyCode (juce::KeyPress::leftKey)) d.x = -s;
    if (k.isKeyCode (juce::KeyPress::rightKey)) d.x = s;
    if (k.isKeyCode (juce::KeyPress::upKey)) d.y = -s;
    if (k.isKeyCode (juce::KeyPress::downKey)) d.y = s;
    if (d != juce::Point<int>()) { owner.nudge (d); return true; }
    return false;
}

bool PanelCanvas::isInterestedInDragSource (const SourceDetails& s)
{
    return owner.editMode && s.description.toString().startsWith ("panel:");
}
void PanelCanvas::itemDragEnter (const SourceDetails& s) { dropPos = s.localPosition; dropDesc = s.description.toString(); repaint(); }
void PanelCanvas::itemDragMove (const SourceDetails& s)  { dropPos = s.localPosition; dropDesc = s.description.toString(); repaint(); }
void PanelCanvas::itemDragExit (const SourceDetails&)    { dropPos = { -1, -1 }; dropDesc.clear(); repaint(); }
void PanelCanvas::itemDropped (const SourceDetails& s)
{
    dropPos = { -1, -1 };
    const auto desc = s.description.toString();
    dropDesc.clear();
    if (owner.quick.isVisible()) owner.quick.dismiss();
    if (const int targetId = widgetAt (s.localPosition); targetId >= 0 && (desc.startsWith ("panel:p:") || desc.startsWith ("panel:m:") || desc.startsWith ("panel:o:")))
    {
        auto* target = owner.model.find (targetId);
        juce::StringArray parts; parts.addTokens (desc, ":", "");
        const bool outputTarget = target && (target->type == WType::LED || target->type == WType::Meter || target->type == WType::Value || target->type == WType::LCD);
        if (target && needsBinding (target->type) && parts.size() >= 3 && (parts[1] != "o" || outputTarget))
        {
            Binding b;
            if (parts[1] == "m") { b.kind = 1; b.macro = parts[2].getIntValue(); }
            else if ((parts[1] == "p" || parts[1] == "o") && parts.size() >= 4)
            { b.kind = parts[1] == "p" ? 2 : 3; b.node = parts[2].getIntValue(); b.param = parts[3].getIntValue(); }
            if (b.kind != 0)
            {
                owner.pushUndo(); target->b[0] = b; owner.select (targetId); owner.changed (false); owner.refreshProps();
                grabKeyboardFocus(); repaint(); return;
            }
        }
    }
    owner.addFromDescription (desc, s.localPosition);
    grabKeyboardFocus();
}

juce::String PanelCanvas::getTooltipFor (juce::Point<int> p) const
{
    for (int id : owner.sel)
        if (auto* tabs = owner.model.find (id); tabs && tabAddBadge (*tabs).contains (p.toFloat())) return "Add a tab";
        else if (tabs && tabCloseBadge (*tabs).contains (p.toFloat())) return "Delete this tab";
    if (auto xb = deleteBadge(); ! xb.isEmpty() && xb.contains (p.toFloat())) return "Delete the selection (Del)";
    for (auto& w : owner.model.widgets)
        if (codeBadgeVisible (w) && codeBadge (w).contains (p.toFloat()))
        {
            juce::String sid;
            { const juce::ScopedLock sl (owner.proc.patchLock); if (auto* n = owner.proc.patch.find (codeBadges.count (w.id) ? codeBadges.at (w.id) : -1)) sid = juce::String (n->node->spec.id); }
            return sid == "script" || sid == "cpp_code" ? "Open the code editor (live: the module's UI and sound update as you type)"
                                                        : "Code: fork this module into an editable Code node, or view its C++ source";
        }
    for (auto& w : owner.model.widgets)
        if (lockBadgeVisible (w) && lockBadge (w).contains (p.toFloat()))
            return w.locked ? "Locked: position and size are fixed - click to unlock" : "Click to lock the position and size";
    if (auto* hw = owner.model.find (widgetAt (p)))
        if (auto ha = headerArea (*hw); ! ha.isEmpty() && ha.contains (p) && owner.editMode && ! owner.model.layoutLocked (*hw)) return "Double-click to rename";
    auto* w = owner.model.find (widgetAt (p));
    if (! w) return {};
    if (w->tooltip.isNotEmpty()) return w->tooltip;
    if (owner.editMode && ! owner.model.layoutLocked (*w)) return juce::String (wTypeName (w->type)) + (w->b[0].kind ? "  -  " + owner.bindName (w->b[0]) : juce::String());
    return w->b[0].kind ? owner.bindName (w->b[0]) + ": " + owner.valueText (w->b[0]) : juce::String();
}

//==============================================================================
// left side: component library + parameter browser (drag sources)
// component sections share the Grid category palette (one stable colour per section, the same in every browser)
static juce::Colour componentSectionColour (const juce::String& section)
{
    static const char* names[] = { "Knobs", "Sliders", "Buttons", "Indicators", "Displays", "Module editors", "Performance", "Layout", "Text" };
    static const sg::Category cats[] = { sg::Category::Osc, sg::Category::Filter, sg::Category::Envelope, sg::Category::LFO,
                                         sg::Category::FX, sg::Category::Spectral, sg::Category::Granular, sg::Category::Note, sg::Category::Shaper };
    for (size_t i = 0; i < std::size (names); ++i) if (section == names[i]) return categoryColour (cats[i]);
    return col::accent;
}

struct PanelDesigner::LibraryList : public juce::Component
{
    struct Item { juce::String section, name, help, desc; WType type = WType::Knob; int style = 0; juce::Colour dot; bool header = false; juce::String value; };
    explicit LibraryList (PanelDesigner& d) : owner (d) {}
    PanelDesigner& owner;
    std::vector<Item> items;
    int mode = 0, hover = -1, down = -1;
    juce::String pressedDescription, pressedName;
    int hiddenItems = 0;                 // components hidden because the patch has no module for them
    bool includeCollapsedRows = false;
    juce::String filter;
    std::set<std::string> collapsed;
    std::set<std::string> initializedGroups;
    float textScale = 1.0f;
    static constexpr int kRow = 36, kHead = 24, kParam = 22;

    int rowH (const Item& it) const { return juce::jmax (it.header ? kHead : (mode == 0 ? kRow : kParam), juce::roundToInt ((mode == 0 ? 31.0f : 22.0f) * textScale)); }
    void applyCollapsed()
    {
        if (includeCollapsedRows) return;
        for (const auto& item : items)
            if (item.header)
            {
                const auto key = item.name.toStdString();
                // v41: component categories start open (all collapsed looked like an empty browser);
                //      the per-module parameter groups still start closed
                // every group starts collapsed (components, module parameters and macros); a search shows everything
                if (initializedGroups.insert (key).second) collapsed.insert (key);
            }
        std::vector<Item> visible;
        bool hide = false;
        for (const auto& item : items)
        {
            if (item.header)
            {
                hide = filter.isEmpty() && collapsed.count (item.name.toStdString()) != 0;
                Item header = item;
                header.help = hide ? "Click to expand" : "Click to collapse";
                visible.push_back (header);
            }
            else if (! hide) visible.push_back (item);
        }
        items.swap (visible);
    }
    void rebuild()
    {
        items.clear();
        auto ok = [this] (const juce::String& a, const juce::String& b = {}) { return filter.isEmpty() || a.containsIgnoreCase (filter) || b.containsIgnoreCase (filter); };
        if (mode == 0)
        {
            struct E { const char* section; WType t; int style; const char* name; };
            static const E lib[] = {
                { "Knobs", WType::Knob, 0, "Knob" }, { "Knobs", WType::Knob, 1, "Arc knob" }, { "Knobs", WType::Knob, 2, "Vintage knob" }, { "Knobs", WType::Knob, 3, "Mini knob" },
                { "Sliders", WType::SliderH, 0, "Slider" }, { "Sliders", WType::SliderH, 2, "Bar slider" }, { "Sliders", WType::SliderV, 0, "Fader" }, { "Sliders", WType::SliderV, 1, "Thin fader" },
                { "Buttons", WType::Button, 0, "Button" }, { "Buttons", WType::Button, 1, "Latching button" }, { "Buttons", WType::Toggle, 0, "Switch" },
                { "Buttons", WType::Toggle, 1, "Checkbox" }, { "Buttons", WType::Toggle, 2, "Push toggle" }, { "Buttons", WType::Dropdown, 0, "Dropdown" },
                { "Indicators", WType::LED, 0, "LED" }, { "Indicators", WType::LED, 1, "Square LED" }, { "Indicators", WType::LED, 2, "Bar LED" },
                { "Indicators", WType::Meter, 0, "Meter" }, { "Indicators", WType::Meter, 1, "Segment meter" },
                { "Displays", WType::Value, 0, "Value" }, { "Displays", WType::NumberBox, 0, "Number box" }, { "Displays", WType::LCD, 0, "LCD display" },
                { "Displays", WType::Scope, 0, "Scope" }, { "Displays", WType::Spectrum, 0, "Spectrum" },
                { "Module editors", WType::ModuleView, 0, "Module editor" }, { "Module editors", WType::WaveDraw, 0, "Wave draw (Code module table)" },
                { "Performance", WType::XYPad, 0, "XY pad" }, { "Performance", WType::Keyboard, 0, "Keyboard" },
                { "Performance", WType::Wheel, 0, "Mod wheel" }, { "Performance", WType::Wheel, 1, "Pitch wheel" },
                { "Layout", WType::Label, 0, "Label" }, { "Layout", WType::Group, 0, "Group" }, { "Layout", WType::Rect, 0, "Rectangle" },
                { "Layout", WType::Rect, 2, "Gradient panel" }, { "Layout", WType::Line, 0, "Divider" },
                { "Performance", WType::Pad, 0, "Note pad" }, { "Performance", WType::Pad, 1, "Value pad" }, { "Performance", WType::Snapshot, 0, "Snapshots" },
                { "Knobs", WType::Knob, 4, "Image-strip knob" },
                { "Layout", WType::Image, 0, "Image" }, { "Layout", WType::PageTabs, 0, "Page tabs" },
                // v47 pro components
                { "Knobs", WType::Knob, 5, "Ring knob" }, { "Knobs", WType::Knob, 6, "Stepped knob" }, { "Knobs", WType::Knob, 7, "Flat pointer knob" },
                { "Sliders", WType::SliderH, 3, "Scale slider" }, { "Sliders", WType::SliderV, 3, "Scale fader" },
                { "Buttons", WType::Toggle, 3, "Power button" }, { "Buttons", WType::Toggle, 4, "LED button" },
                { "Buttons", WType::Button, 2, "Outline button" }, { "Buttons", WType::Button, 3, "Pill button" },
                { "Buttons", WType::Dropdown, 1, "Segmented selector" },
                { "Indicators", WType::Meter, 2, "VU meter" }, { "Indicators", WType::Meter, 3, "Thin meter" },
                { "Displays", WType::Value, 1, "Progress bar" },
                { "Text", WType::Label, 3, "Heading" }, { "Text", WType::Label, 4, "Caption" }, { "Text", WType::Label, 5, "Badge" }, { "Text", WType::Label, 1, "Centred label" },
                { "Layout", WType::Rect, 3, "Card" }, { "Layout", WType::Rect, 4, "Inset well" }, { "Layout", WType::Rect, 5, "Glass panel" },
            };
            // only what the patch can use: no keyboard / wheels / note pads without notes (Audio FX),
            // no module editor when no module has one, no snapshots without parameters
            bool notes = true, editors = false, anyParam = false, waveTables = false;
            {
                const juce::ScopedLock sl (owner.proc.patchLock);
                notes = owner.proc.patch.settings.gridMode != sg::GridMode::AudioFX;
                for (auto& n : owner.proc.patch.nodes)
                    if (n.node)
                    {
                        editors |= hasEditorView (*n.node);
                        if (auto* sn = dynamic_cast<sg::ScriptNode*> (n.node.get())) waveTables |= sn->numWaveDraws() > 0;
                        anyParam |= n.node->numParams() > 0;
                    }
            }
            hiddenItems = 0;
            juce::String last;
            // grouped by section (sections in order of first appearance), so later additions join their section
            std::vector<const E*> ordered;
            {
                juce::StringArray sections;
                for (auto& e : lib) sections.addIfNotAlreadyThere (e.section);
                for (auto& sec : sections) for (auto& e : lib) if (sec == e.section) ordered.push_back (&e);
            }
            for (auto* ep : ordered)
            {
                const auto& e = *ep;
                const bool needsNotes = e.t == WType::Keyboard || e.t == WType::Wheel || (e.t == WType::Pad && e.style == 0);
                if ((needsNotes && ! notes) || (e.t == WType::ModuleView && ! editors) || (e.t == WType::WaveDraw && ! waveTables) || (e.t == WType::Snapshot && ! anyParam)) { ++hiddenItems; continue; }
                if (! ok (e.name, e.section) && ! ok (wTypeHelp (e.t))) continue;
                if (last != e.section)
                {
                    // colour-coded with the shared Grid category palette
                    Item h; h.header = true; h.name = e.section;
                    h.dot = componentSectionColour (e.section);
                    items.push_back (h); last = e.section;
                }
                Item it; it.dot = componentSectionColour (e.section); it.section = e.section; it.name = e.name; it.help = wTypeHelp (e.t); it.type = e.t; it.style = e.style;
                it.desc = "panel:w:" + juce::String ((int) e.t) + ":" + juce::String (e.style);
                items.push_back (it);
            }
            applyCollapsed();
            return;
        }
        const auto placed = owner.model.placedModules();
        const juce::ScopedLock sl (owner.proc.patchLock);
        std::vector<const sg::PatchNode*> nodes;
        for (auto& n : owner.proc.patch.nodes) if (n.node && n.type != "group" && n.type != "group_in" && n.type != "group_out") nodes.push_back (&n);
        std::stable_sort (nodes.begin(), nodes.end(), [] (auto* a, auto* b) { return a->x < b->x || (a->x == b->x && a->y < b->y); });
        for (auto* n : nodes)
        {
            if (placed.count (n->id)) continue;
            const auto& sp = n->node->spec;
            const juce::String mname = n->label.empty() ? juce::String (sp.name) : juce::String (n->label);
            std::vector<Item> sub;
            // unison details only once the oscillator stacks voices
            const bool uniOn = n->node->pUniVoices >= 0 && n->node->pi (n->node->pUniVoices) > 1;
            for (int i = 0; i < (int) sp.params.size(); ++i)
            {
                const auto& ps = sp.params[(size_t) i];
                if (ps.name == "Unused" || ! ok (ps.name, mname)) continue;
                if (! uniOn && ps.name.rfind ("Uni ", 0) == 0 && ps.name != "Uni Voices" && ps.name != "Uni Drift") continue;
                Item it; it.name = ps.name; it.desc = "panel:p:" + juce::String (n->id) + ":" + juce::String (i);
                it.value = formatParam (ps, n->node->p (i)); it.dot = categoryColour (sp.cat);
                sub.push_back (it);
            }
            for (int o = 0; o < (int) sp.outs.size(); ++o)
                if (ok (sp.outs[(size_t) o].name, mname))
                {
                    Item it; it.name = juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92 ")) + juce::String (sp.outs[(size_t) o].name) + " (LED / meter)";
                    it.desc = "panel:o:" + juce::String (n->id) + ":" + juce::String (o); it.dot = signalColour (sp.outs[(size_t) o].type);
                    sub.push_back (it);
                }
            if (sub.empty() && ! ok (mname)) continue;
            Item h; h.header = true; h.name = mname + "  #" + juce::String (n->id); h.dot = categoryColour (sp.cat);
            if (! sp.params.empty() || hasEditorView (*n->node) || codeModuleHasUi (*n->node))
                h.desc = "panel:c:" + juce::String (n->id);
            items.push_back (h);
            const auto addEntry = [&] (const juce::String& name, const juce::String& kind, const juce::String& help)
            {
                Item item; item.name = name; item.desc = "panel:" + kind + ":" + juce::String (n->id);
                item.dot = categoryColour (sp.cat); item.help = help;
                items.push_back (std::move (item));
            };
            const bool hasView = hasEditorView (*n->node) || codeModuleHasUi (*n->node);
            if (! sp.params.empty() || hasView) addEntry ("Controls card", "c", "Place the live module display and all its controls.");
            if (hasView)
                addEntry ("Module view", "n", "Place just the module's interactive display.");
            items.insert (items.end(), sub.begin(), sub.end());
        }
        // Global macros: the macros the panel already uses, plus one "new macro knob" (the next free macro) - not all 1024
        {
            Item h; h.header = true; h.name = "Macros"; h.dot = col::accent; bool any = false;
            std::set<int> used;
            for (auto& w : owner.model.widgets) for (auto& b : w.b) if (b.kind == 1) used.insert (b.macro);
            int nextFree = 0; while (used.count (nextFree) && nextFree < sg::kNumMacros - 1) ++nextFree;
            auto addMacro = [&] (int i, const juce::String& nm)
            {
                if (! ok (nm, "macro")) return;
                if (! any) { items.push_back (h); any = true; }
                Item it; it.name = nm; it.desc = "panel:m:" + juce::String (i); it.dot = col::accent; items.push_back (it);
            };
            for (int i : used) addMacro (i, "Macro " + juce::String (i + 1));
            addMacro (nextFree, "New macro knob (Macro " + juce::String (nextFree + 1) + ")");
        }
        applyCollapsed();
    }
    int totalHeight() const { int h = 4; for (auto& it : items) h += rowH (it); return h + 8; }
    int rowAt (int y) const { int yy = 4; for (size_t i = 0; i < items.size(); ++i) { const int h = rowH (items[i]); if (y >= yy && y < yy + h) return (int) i; yy += h; } return -1; }

    void drawPreview (juce::Graphics& g, juce::Rectangle<float> box, const Item& it)
    {
        g.setColour (juce::Colour (0xff111318)); g.fillRoundedRectangle (box, 4.0f);
        if (it.type == WType::Keyboard)
        {
            auto kb = box.reduced (4.0f, 5.0f);
            const float kw = kb.getWidth() / 7.0f;
            g.setColour (juce::Colour (0xffe9ecf1)); g.fillRect (kb);
            g.setColour (juce::Colour (0xff6a717a));
            for (int i = 1; i < 7; ++i) g.drawVerticalLine ((int) (kb.getX() + kw * (float) i), kb.getY(), kb.getBottom());
            g.setColour (juce::Colour (0xff1a1d22));
            for (int i : { 0, 1, 3, 4, 5 }) g.fillRect (kb.getX() + kw * ((float) i + 0.65f), kb.getY(), kw * 0.7f, kb.getHeight() * 0.6f);
            return;
        }
        PanelWidget w; w.type = it.type; w.style = it.style; w.showLabel = it.type == WType::Button || it.type == WType::Toggle || it.type == WType::Label || it.type == WType::LED;
        w.showValue = false; w.label = it.type == WType::Label ? "Aa" : it.type == WType::LED ? "" : it.type == WType::Button ? "BTN" : "";
        w.r = defaultSize (it.type);
        if (it.type == WType::Group) w.label = "";
        if (it.type == WType::Rect) w.fontSize = 14.0f;
        w.colour = col::accent;
        auto inner = box.reduced (3.0f);
        const float sc = std::min (inner.getWidth() / (float) w.r.getWidth(), inner.getHeight() / (float) w.r.getHeight());
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (box.toNearestInt());
        g.addTransform (juce::AffineTransform::scale (sc).translated (inner.getCentreX() - (float) w.r.getWidth() * sc * 0.5f, inner.getCentreY() - (float) w.r.getHeight() * sc * 0.5f));
        owner.previewing = true;
        owner.canvas.drawWidget (g, w, false);
        owner.previewing = false;
    }

    void paint (juce::Graphics& g) override
    {
        int y = 4;
        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto& it = items[i];
            const int h = rowH (it);
            auto r = juce::Rectangle<int> (4, y, getWidth() - 8, h);
            y += h;
            if (it.header)
            {
                const bool hot = (int) i == hover && it.desc.isNotEmpty();
                const bool isColl = collapsed.count (it.name.toStdString()) != 0;
                if (! it.dot.isTransparent()) { g.setColour (it.dot.withAlpha (isColl ? 0.14f : 0.09f)); g.fillRoundedRectangle (r.toFloat().reduced (0.0f, 2.0f), 4.0f); }
                if (hot) drawBrowserSelection (g, r, it.dot);
                g.setColour (! it.dot.isTransparent() ? it.dot : (it.desc.isNotEmpty() ? col::text : col::textDim)); g.setFont (uiFont (11.0f * textScale, true));
                const bool isCollapsed = collapsed.count (it.name.toStdString()) != 0;
                const juce::String heading = (isCollapsed ? ">  " : "v  ") + (mode == 0 ? it.name.toUpperCase() : it.name);
                g.drawText (heading, r.reduced (8, 0), juce::Justification::centredLeft, true);
                if (hot && it.help.isNotEmpty()) { g.setColour (col::textDim); g.setFont (uiFont (9.5f * textScale)); g.drawText (it.help, r.reduced (6, 0), juce::Justification::centredRight); }
                continue;
            }
            if ((int) i == hover || (int) i == down) drawBrowserSelection (g, r, it.dot);
            if (mode == 0)
            {
                drawPreview (g, r.removeFromLeft (52).toFloat().reduced (3.0f, 3.0f), it);
                r.removeFromLeft (6);
                g.setColour (col::text); g.setFont (uiFont (12.0f * textScale, true));
                g.drawText (it.name, r.removeFromTop (h / 2 + 2).withTrimmedTop (2), juce::Justification::bottomLeft, true);
                g.setColour (col::textDim); g.setFont (uiFont (9.5f * textScale));
                g.drawText (it.help, r, juce::Justification::topLeft, true);
            }
            else
            {
                g.setColour (it.dot); g.fillEllipse (r.toFloat().removeFromLeft (16.0f).withSizeKeepingCentre (6.0f, 6.0f));
                r.removeFromLeft (16);
                g.setColour (col::text); g.setFont (uiFont (11.5f * textScale));
                g.drawText (it.name, r, juce::Justification::centredLeft, true);
                if (it.value.isNotEmpty()) { g.setColour (col::textDim); g.setFont (monoFont (10.0f * textScale)); g.drawText (it.value, r.reduced (4, 0), juce::Justification::centredRight, true); }
            }
        }
        if (items.empty())
        {
            g.setColour (col::textDim); g.setFont (uiFont (12.0f));
            g.drawFittedText (mode == 0 ? "No component matches" : "No modules in the patch yet", getLocalBounds().reduced (12).removeFromTop (60), juce::Justification::centred, 2);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        if (r != hover) { hover = r; repaint(); }
        const bool draggable = r >= 0 && items[(size_t) r].desc.isNotEmpty();
        setMouseCursor (draggable ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        // v41: a plain wheel scrolls the list again (it was swallowed, so only the first part of the list could be seen)
        if (! (e.mods.isCtrlDown() || e.mods.isCommandDown())) { juce::Component::mouseWheelMove (e, d); return; }
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        if (dy == 0.0f) return;
        textScale = juce::jlimit (0.75f, 2.0f, textScale * (dy > 0.0f ? 1.1f : 1.0f / 1.1f));
        setSize (getWidth(), totalHeight()); repaint();
    }
    void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        down = e.mods.isLeftButtonDown() ? rowAt (e.y) : -1;
        pressedDescription = down >= 0 ? items[(size_t) down].desc : juce::String();
        pressedName = down >= 0 ? items[(size_t) down].name : juce::String();
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int row = rowAt (e.y);
        if (down >= 0 && row >= 0 && items[(size_t) row].header && items[(size_t) row].name == pressedName
            && e.getDistanceFromDragStart() < 5)
        {
            const auto key = pressedName.toStdString();
            if (! collapsed.erase (key)) collapsed.insert (key);
            rebuild(); setSize (getWidth(), totalHeight()); repaint();
        }
        down = -1;
        pressedDescription.clear();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (down < 0 || pressedDescription.isEmpty() || e.getDistanceFromDragStart() < 5) return;
        if (auto* dc = juce::DragAndDropContainer::findParentDragContainerFor (this))
            if (! dc->isDragAndDropActive())
            {
                juce::Image img (juce::Image::ARGB, 120, 26, true);
                { juce::Graphics g (img); g.setColour (col::accent.withAlpha (0.85f)); g.fillRoundedRectangle (0, 0, 120, 26, 5.0f);
                  g.setColour (juce::Colours::black); g.setFont (uiFont (11.0f, true)); g.drawText (pressedName, 6, 0, 108, 26, juce::Justification::centredLeft, true); }
                dc->startDragging (pressedDescription, this, juce::ScaledImage (img), false);
                down = -1;
            }
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        if (r >= 0 && ! items[(size_t) r].header && items[(size_t) r].desc.isNotEmpty())
        {
            const auto description = items[(size_t) r].desc;
            owner.addFromDescription (description, { -1, -1 });
        }
    }
};

//==============================================================================
// minimap, as in the GRID tab: the panel, its components and the visible area; click / drag to jump
struct PanelDesigner::Minimap : public juce::Component
{
    explicit Minimap (PanelDesigner& d) : owner (d) { setRepaintsOnMouseActivity (false); }
    PanelDesigner& owner;
    juce::Rectangle<float> world;
    float sc = 1, ox = 0, oy = 0;
    bool dragging = false;
    juce::Image thumb;                     // the real panel, rendered small
    juce::uint32 thumbTime = 0;
    int renders = 0;                       // for tests
    juce::Rectangle<float> viewInPanel() const
    {
        const auto st = owner.stageArea().toFloat();
        return { owner.canvas.getLocalPoint (&owner, st.getTopLeft()), owner.canvas.getLocalPoint (&owner, st.getBottomRight()) };
    }
    void updateMapping()
    {
        // the map shows the panel only. It used to include the visible area, so zooming / panning rescaled the map
        // under the mouse (the jumps and the zoom bugs). Frozen while the map is being dragged.
        if (dragging && ! world.isEmpty()) return;
        auto b = getLocalBounds().toFloat();
        world = juce::Rectangle<float> (0, 0, (float) owner.model.w, (float) owner.model.h).expanded (12.0f);
        sc = juce::jmin ((b.getWidth() - 10.0f) / world.getWidth(), (b.getHeight() - 10.0f) / world.getHeight());
        ox = b.getCentreX() - world.getCentreX() * sc; oy = b.getCentreY() - world.getCentreY() * sc;
    }
    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (col::bg.withAlpha (0.92f)); g.fillRoundedRectangle (b, 6.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);
        updateMapping();
        const juce::Rectangle<float> panel (0, 0, (float) owner.model.w, (float) owner.model.h);
        auto map = [&] (juce::Rectangle<float> r) { return juce::Rectangle<float> (ox + r.getX() * sc, oy + r.getY() * sc, r.getWidth() * sc, r.getHeight() * sc); };
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (getLocalBounds().reduced (2));
        const auto pr = map (panel);
        // a real picture of the panel (the actual knobs, displays and colours), refreshed twice a second, not while dragging
        const auto now = juce::Time::getMillisecondCounter();
        if (! dragging && owner.canvas.getWidth() > 0 && (thumb.isNull() || now - thumbTime > 500))
        {
            const float f = juce::jlimit (0.05f, 1.0f, pr.getWidth() * 2.0f / (float) juce::jmax (1, owner.model.w));
            thumb = owner.canvas.createComponentSnapshot (owner.canvas.getLocalBounds(), false, f);
            thumbTime = now; ++renders;
        }
        g.setColour (owner.model.bg.isTransparent() ? col::panel : owner.model.bg); g.fillRect (pr);
        if (thumb.isValid()) g.drawImage (thumb, pr, juce::RectanglePlacement::stretchToFit);
        g.setColour (col::outline.brighter (0.2f)); g.drawRect (pr, 1.0f);
        for (auto& w : owner.model.widgets)
            if (owner.isSelected (w.id)) { g.setColour (col::select); g.drawRect (map (w.r.toFloat()).expanded (1.0f), 1.2f); }
        // the visible area, clipped to the map (a marker on the edge when it is off the panel)
        const auto v = map (viewInPanel());
        const auto inner = b.reduced (3.0f);
        const auto vc = v.getIntersection (inner);
        if (! vc.isEmpty())
        {
            g.setColour (col::select.withAlpha (0.12f)); g.fillRect (vc);
            g.setColour (col::select.withAlpha (0.9f)); g.drawRect (vc, 1.2f);
        }
        else
        {
            const auto c = v.getCentre();
            g.setColour (col::select);
            g.fillEllipse (juce::jlimit (inner.getX() + 4.0f, inner.getRight() - 4.0f, c.x) - 4.0f, juce::jlimit (inner.getY() + 4.0f, inner.getBottom() - 4.0f, c.y) - 4.0f, 8.0f, 8.0f);
        }
    }
    void jump (juce::Point<float> p)
    {
        // panel coordinates, kept on the panel so a fast drag cannot throw the view away
        const juce::Point<float> target (juce::jlimit (0.0f, (float) owner.model.w, (p.x - ox) / sc), juce::jlimit (0.0f, (float) owner.model.h, (p.y - oy) / sc));
        const auto st = owner.stageArea().getCentre().toFloat();
        owner.fit = false;
        owner.pan = st - target * owner.scale;
        owner.layoutCanvas();
    }
    void mouseDown (const juce::MouseEvent& e) override { updateMapping(); dragging = true; jump (e.position); }
    void mouseDrag (const juce::MouseEvent& e) override { jump (e.position); }
    void mouseUp (const juce::MouseEvent&) override { dragging = false; thumbTime = 0; repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        // wheel over the map zooms the panel around the point under the mouse (instead of doing nothing)
        updateMapping();
        const juce::Point<float> target ((e.position.x - ox) / sc, (e.position.y - oy) / sc);
        const auto st = owner.stageArea().getCentre().toFloat();
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        const float ns = juce::jlimit (0.1f, 4.0f, owner.scale * std::pow (1.15f, dy * 4.0f));
        owner.fit = false; owner.scale = ns;
        owner.pan = st - target * ns;
        owner.layoutCanvas();
    }
};

juce::Component* PanelDesigner::getMinimap() const { return minimap.get(); }
float PanelDesigner::minimapScale() const { return minimap ? minimap->sc : 0.0f; }
int PanelDesigner::minimapRenders() const { return minimap ? minimap->renders : 0; }
bool PanelDesigner::minimapHasPicture() const { return minimap && minimap->thumb.isValid(); }

void PanelDesigner::setShowMinimap (bool on)
{
    showMinimap = on;
    mapTg.setToggleState (on, juce::dontSendNotification);
    if (minimap) minimap->setVisible (editMode && on);
}

//==============================================================================
struct PanelDesigner::LayersList : public juce::Component
{
    explicit LayersList (PanelDesigner& d) : owner (d) {}
    PanelDesigner& owner;
    float textScale = 1.0f;
    int rowHeight() const { return juce::roundToInt (24.0f * textScale); }
    int lockWidth() const { return juce::roundToInt (24.0f * textScale); }
    void zoomLayers (float delta)
    {
        if (delta == 0.0f) return;
        const int oldHeight = rowHeight();
        const int oldY = owner.leftView.getViewPositionY();
        textScale = zoomStep (textScale, delta);
        setSize (getWidth(), totalHeight());
        owner.leftView.setViewPosition (0, oldY * rowHeight() / oldHeight);
        repaint();
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown()) zoomLayers (wheelOf (d));
        else juce::Component::mouseWheelMove (e, d);
    }
    int totalHeight() const { return (int) owner.model.widgets.size() * rowHeight() + 8; }
    void paint (juce::Graphics& g) override
    {
        const ScopedTextScale scaleText (textScale);
        const auto& ws = owner.model.widgets;
        int y = 4;
        for (int i = (int) ws.size() - 1; i >= 0; --i, y += rowHeight())
        {
            const auto& w = ws[(size_t) i];
            auto r = juce::Rectangle<int> (4, y, getWidth() - 8, rowHeight() - 2);
            const bool s = owner.isSelected (w.id);
            if (s) drawBrowserSelection (g, r, w.colour);
            else { g.setColour (i % 2 ? col::panel : col::panel2.withAlpha (0.4f)); g.fillRoundedRectangle (r.toFloat(), 3.0f); }
            g.setColour (w.colour); g.fillEllipse (r.removeFromLeft (16).toFloat().withSizeKeepingCentre (6.0f, 6.0f));
            auto lock = r.removeFromRight (lockWidth());
            g.setColour (w.locked ? col::warn : col::textDim.withAlpha (0.35f)); g.setFont (uiFont (10.0f, true));
            g.drawText (w.locked ? "LCK" : "lck", lock, juce::Justification::centred);
            g.setColour (col::textDim); g.setFont (uiFont (10.5f));
            g.drawText (wTypeName (w.type), r.removeFromLeft (juce::jmin (r.getWidth() / 2, juce::roundToInt (84.0f * textScale))), juce::Justification::centredLeft, true);
            g.setColour (col::text); g.setFont (uiFont (11.5f));
            g.drawText (w.label.isNotEmpty() ? w.label : owner.bindName (w.b[0]), r, juce::Justification::centredLeft, true);
        }
        if (ws.empty()) { g.setColour (col::textDim); g.setFont (uiFont (12.0f)); g.drawText ("No components yet", getLocalBounds().removeFromTop (40), juce::Justification::centred); }
    }
    int idAt (int y) const
    {
        const auto& ws = owner.model.widgets;
        if (y < 4) return -1;
        const int row = (y - 4) / rowHeight();
        const int i = (int) ws.size() - 1 - row;
        return i >= 0 && i < (int) ws.size() ? ws[(size_t) i].id : -1;
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int id = idAt (e.y);
        if (id < 0) { owner.selectSet ({}); return; }
        if (e.x >= getWidth() - 4 - lockWidth())
        {
            if (auto* w = owner.model.find (id)) { owner.pushUndo(); w->locked = ! w->locked; owner.changed (false); }
            return;
        }
        if (e.mods.isShiftDown() || e.mods.isCommandDown()) { auto s = owner.sel; if (s.count (id)) s.erase (id); else s.insert (id); owner.selectSet (s); }
        else owner.select (id);
        dragFrom = id;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        // drag to reorder
        const int to = idAt (e.y);
        if (dragFrom < 0 || to < 0 || to == dragFrom) return;
        auto& ws = owner.model.widgets;
        auto a = std::find_if (ws.begin(), ws.end(), [this] (auto& w) { return w.id == dragFrom; });
        auto b = std::find_if (ws.begin(), ws.end(), [to] (auto& w) { return w.id == to; });
        if (a == ws.end() || b == ws.end()) return;
        if (! reordered) { owner.pushUndo(); reordered = true; }
        std::iter_swap (a, b);
        owner.changed (false);
    }
    void mouseUp (const juce::MouseEvent&) override { dragFrom = -1; reordered = false; }
    int dragFrom = -1; bool reordered = false;
};

class PanelSizePreview : public juce::Component
{
public:
    explicit PanelSizePreview (PanelDesigner& d) : owner (d) { setSize (920, 470); }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (col::bg);
        const int sizes[][2] { { 640, 400 }, { 960, 560 }, { 1280, 720 } };
        const char* names[] { "Compact", "Standard", "Wide" };
        auto area = getLocalBounds().reduced (16, 18);
        const int gap = 12, cw = (area.getWidth() - gap * 2) / 3;
        for (int i = 0; i < 3; ++i)
        {
            auto card = juce::Rectangle<int> (area.getX() + i * (cw + gap), area.getY(), cw, area.getHeight());
            g.setColour (col::panel); g.fillRoundedRectangle (card.toFloat(), 8.0f);
            g.setColour (col::outline); g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 8.0f, 1.0f);
            g.setColour (col::text); g.setFont (uiFont (13.0f, true));
            g.drawText (juce::String (names[i]) + "  -  " + juce::String (sizes[i][0]) + " x " + juce::String (sizes[i][1]), card.removeFromTop (28).reduced (10, 0), juce::Justification::centredLeft);
            auto content = card.reduced (10, 6);
            const float s = juce::jmin ((float) content.getWidth() / (float) sizes[i][0], (float) content.getHeight() / (float) sizes[i][1]);
            auto origin = content.getCentre().toFloat() - juce::Point<float> ((float) sizes[i][0] * s * 0.5f, (float) sizes[i][1] * s * 0.5f);
            g.setColour (owner.model.bg); g.fillRoundedRectangle (origin.x, origin.y, sizes[i][0] * s, sizes[i][1] * s, 6.0f);
            juce::Graphics::ScopedSaveState state (g);
            g.addTransform (juce::AffineTransform::scale (s).translated (origin.x, origin.y));
            g.reduceClipRegion (juce::Rectangle<int> (0, 0, sizes[i][0], sizes[i][1]));
            const int dx = sizes[i][0] - owner.model.w, dy = sizes[i][1] - owner.model.h;
            const bool wasPreviewing = owner.previewing; owner.previewing = true;
            for (auto w : owner.model.widgets)
            {
                if (! owner.model.onPage (w)) continue;
                if (w.anchorX == 1) w.r.translate (dx, 0); else if (w.anchorX == 2) w.r.translate (dx / 2, 0); else if (w.anchorX == 3) w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth() + dx));
                if (w.anchorY == 1) w.r.translate (0, dy); else if (w.anchorY == 2) w.r.translate (0, dy / 2); else if (w.anchorY == 3) w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight() + dy));
                w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth()));
                w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight()));
                owner.canvas.drawWidget (g, w, false);
            }
            owner.previewing = wasPreviewing;
        }
    }
private:
    PanelDesigner& owner;
};

//==============================================================================
// property components driven by lambdas
namespace
{
void styleProp (juce::PropertyComponent& p)
{
    p.setColour (juce::PropertyComponent::backgroundColourId, col::panel2);
    p.setColour (juce::PropertyComponent::labelTextColourId, col::textDim);
    p.setColour (juce::TextPropertyComponent::backgroundColourId, col::bg);
    p.setColour (juce::TextPropertyComponent::textColourId, col::text);
    p.setColour (juce::TextPropertyComponent::outlineColourId, col::outline);
    p.setColour (juce::BooleanPropertyComponent::backgroundColourId, col::bg);
    p.setColour (juce::BooleanPropertyComponent::outlineColourId, col::outline);
    p.setPreferredHeight (24);
}

struct BindingCurveProperty : juce::PropertyComponent
{
    BindingCurveProperty (const juce::String& name, std::function<Binding()> getBinding)
        : juce::PropertyComponent (name, 50), get (std::move (getBinding)) { styleProp (*this); setPreferredHeight (54); }
    void refresh() override { repaint(); }
    void paint (juce::Graphics& g) override
    {
        juce::PropertyComponent::paint (g);
        auto r = getLookAndFeel().getPropertyComponentContentPosition (*this).toFloat().reduced (4.0f);
        g.setColour (juce::Colour (0xff111419)); g.fillRoundedRectangle (r, 3.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (r, 3.0f, 1.0f);
        const auto b = get ? get() : Binding();
        juce::Path p;
        for (int i = 0; i <= 64; ++i)
        {
            const float x = (float) i / 64.0f;
            const float y = linkToTarget (b, x);
            const juce::Point<float> pt { r.getX() + x * r.getWidth(), r.getBottom() - y * r.getHeight() };
            if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
        }
        g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.6f));
        g.setColour (juce::Colours::white.withAlpha (0.12f)); g.drawLine (r.getX(), r.getBottom(), r.getRight(), r.getY(), 1.0f);
    }
    std::function<Binding()> get;
};

struct PText : juce::TextPropertyComponent
{
    PText (const juce::String& n, std::function<juce::String()> g, std::function<void (const juce::String&)> s, bool editable = true)
        : juce::TextPropertyComponent (n, 200, false, editable), get (std::move (g)), set (std::move (s)) { styleProp (*this); }
    void setText (const juce::String& t) override { if (set) set (t); }
    juce::String getText() const override { return get ? get() : juce::String(); }
    std::function<juce::String()> get; std::function<void (const juce::String&)> set;
};

struct PSlider : juce::SliderPropertyComponent
{
    PSlider (const juce::String& n, double lo, double hi, double step, std::function<double()> g, std::function<void (double)> s, std::function<void()> begin = {})
        : juce::SliderPropertyComponent (n, lo, hi, step), get (std::move (g)), set (std::move (s)), onBegin (std::move (begin))
    { styleProp (*this); slider.setColour (juce::Slider::textBoxTextColourId, col::text); slider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 48, 20); slider.onDragStart = [this] { if (onBegin) onBegin(); }; }
    void setValue (double v) override { if (set) set (v); }
    double getValue() const override { return get ? get() : 0.0; }
    std::function<double()> get; std::function<void (double)> set; std::function<void()> onBegin;
};

struct PChoice : juce::ChoicePropertyComponent
{
    PChoice (const juce::String& n, const juce::StringArray& items, std::function<int()> g, std::function<void (int)> s)
        : juce::ChoicePropertyComponent (n), get (std::move (g)), set (std::move (s)) { choices = items; styleProp (*this); }
    void setIndex (int i) override { if (set) set (i); }
    int getIndex() const override { return get ? get() : 0; }
    std::function<int()> get; std::function<void (int)> set;
};

struct PBool : juce::BooleanPropertyComponent
{
    PBool (const juce::String& n, std::function<bool()> g, std::function<void (bool)> s)
        : juce::BooleanPropertyComponent (n, "On", "Off"), get (std::move (g)), set (std::move (s)) { styleProp (*this); }
    void setState (bool b) override { if (set) set (b); }
    bool getState() const override { return get ? get() : false; }
    std::function<bool()> get; std::function<void (bool)> set;
};

struct PButton : juce::ButtonPropertyComponent
{
    PButton (const juce::String& n, std::function<juce::String()> t, std::function<void()> c, juce::Colour swatch = {})
        : juce::ButtonPropertyComponent (n, false), text (std::move (t)), click (std::move (c)), sw (swatch) { styleProp (*this); }
    void buttonClicked() override { if (click) click(); }
    juce::String getButtonText() const override { return text ? text() : juce::String(); }
    std::function<juce::String()> text; std::function<void()> click; juce::Colour sw;
};

// one-click colour: the palette as swatches right in the properties, plus "..." for the full picker
struct PSwatches : juce::PropertyComponent
{
    PSwatches (const juce::String& n, std::function<juce::Colour()> g, std::function<void (juce::Colour)> s, std::function<void()> more)
        : juce::PropertyComponent (n, 26), get (std::move (g)), set (std::move (s)), openPicker (std::move (more)) { styleProp (*this); }
    void refresh() override { repaint(); }
    juce::Rectangle<float> cell (int i) const
    {
        auto r = getLookAndFeel().getPropertyComponentContentPosition (const_cast<PSwatches&> (*this)).toFloat().reduced (1.0f, 4.0f);
        const float w = r.getWidth() / 11.0f;
        return { r.getX() + w * (float) i, r.getY(), w, r.getHeight() };
    }
    void paint (juce::Graphics& g) override
    {
        juce::PropertyComponent::paint (g);
        const auto cur = get ? get() : juce::Colour();
        for (int i = 0; i < 10; ++i)
        {
            const auto c = juce::Colour (kPalette[i]);
            auto r = cell (i).reduced (1.5f);
            g.setColour (c); g.fillRoundedRectangle (r, 3.0f);
            if (cur == c) { g.setColour (juce::Colours::white); g.drawRoundedRectangle (r.expanded (1.0f), 3.0f, 2.0f); }
        }
        auto m = cell (10).reduced (1.5f);
        g.setColour (cur); g.fillRoundedRectangle (m, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (0.8f)); g.drawRoundedRectangle (m, 3.0f, 1.0f);
        g.setColour (cur.getPerceivedBrightness() > 0.6f ? juce::Colours::black : juce::Colours::white);
        g.setFont (uiFont (12.0f, true)); g.drawText ("...", m, juce::Justification::centred);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = 0; i < 10; ++i) if (cell (i).contains (e.position)) { if (set) set (juce::Colour (kPalette[i])); repaint(); return; }
        if (cell (10).contains (e.position) && openPicker) openPicker();
    }
    std::function<juce::Colour()> get; std::function<void (juce::Colour)> set; std::function<void()> openPicker;
};

struct ColourPop : public juce::ColourSelector, private juce::ChangeListener
{
    explicit ColourPop (juce::Colour c, std::function<void (juce::Colour)> f)
        : juce::ColourSelector (juce::ColourSelector::showColourAtTop | juce::ColourSelector::editableColour | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace | juce::ColourSelector::showAlphaChannel),
          onPick (std::move (f))
    {
        setCurrentColour (c, juce::dontSendNotification);
        for (int i = 0; i < 10; ++i) setSwatchColour (i, juce::Colour (kPalette[i]));
        setColour (juce::ColourSelector::backgroundColourId, col::panel);
        setSize (300, 380);
        addChangeListener (this);
    }
    int getNumSwatches() const override { return 10; }
    juce::Colour getSwatchColour (int i) const override { return juce::Colour (kPalette[juce::jlimit (0, 9, i)]); }
    void setSwatchColour (int, const juce::Colour&) override {}
    void changeListenerCallback (juce::ChangeBroadcaster*) override { if (onPick) onPick (getCurrentColour()); }
    std::function<void (juce::Colour)> onPick;
};

struct PageRenamePrompt final : juce::Component
{
    PageRenamePrompt (juce::String initialName, std::function<void (juce::String)> onSave)
        : saveName (std::move (onSave))
    {
        addAndMakeVisible (name);
        name.setText (initialName, juce::dontSendNotification);
        name.selectAll();
        name.setReturnKeyStartsNewLine (false);
        addAndMakeVisible (save);
        addAndMakeVisible (cancel);
        save.onClick = [this]
        {
            if (saveName) saveName (name.getText().trim());
            close();
        };
        cancel.onClick = [this] { close(); };
        setSize (340, 92);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        name.setBounds (r.removeFromTop (30));
        r.removeFromTop (10);
        cancel.setBounds (r.removeFromRight (90));
        r.removeFromRight (8);
        save.setBounds (r.removeFromRight (90));
    }

private:
    void close()
    {
        if (auto* window = findParentComponentOfClass<juce::DialogWindow>()) window->exitModalState (0);
    }

    juce::TextEditor name;
    juce::TextButton save { "Save" }, cancel { "Cancel" };
    std::function<void (juce::String)> saveName;
};
} // namespace

//==============================================================================
// designer
PanelDesigner::PanelDesigner (SpectraGridProcessor& p) : proc (p)
{
    // Products have no GridCanvas. They nevertheless use the identical native face renderer.
    gridDisplay = [this](juce::Graphics& g, const sg::PatchNode& node, juce::Rectangle<float> bounds)
    {
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(bounds.toNearestInt());
        drawModuleDisplay(proc,g,node,bounds,moduleDisplayAnimated);
    };
   #if SG_EMBEDDED_PATCH && SG_VULKAN_FFT
    fftWorker = std::make_unique<sg::vulkan::PanelWorker>();
   #endif
    leftW = toolchain::settings().getIntValue ("uiPanelLeftWidth", 248);
    rightW = toolchain::settings().getIntValue ("uiPanelRightWidth", 288);
    auto storeWidths = [this] { auto& st = toolchain::settings(); st.setValue ("uiPanelLeftWidth", leftW); st.setValue ("uiPanelRightWidth", rightW); st.saveIfNeeded(); };
    leftSplit.ghost = rightSplit.ghost = true;
    leftSplit.onDrag = [this] (int dx) { leftW += dx; resized(); repaint(); };
    rightSplit.onDrag = [this] (int dx) { rightW -= dx; resized(); repaint(); };
    leftSplit.onEnd = rightSplit.onEnd = storeWidths;
    leftSplit.onDoubleClick = rightSplit.onDoubleClick = [this, storeWidths] { leftW = 248; rightW = 288; storeWidths(); resized(); repaint(); };
    leftSplit.setTooltip ("Drag to resize the components panel (double-click resets)");
    rightSplit.setTooltip ("Drag to resize the properties panel (double-click resets)");
    addChildComponent (leftSplit); addChildComponent (rightSplit);
    setName ("Open Grid panel editor");
    canvas.setName ("Panel design canvas");
    props.setName ("Panel properties inspector");
    library = std::make_unique<LibraryList> (*this);
    layers = std::make_unique<LayersList> (*this);
    addAndMakeVisible (stageClip);
    stageClip.setInterceptsMouseClicks (false, true);    // empty stage clicks reach the designer (handled like the canvas)
    stageClip.addAndMakeVisible (canvas);
    minimap = std::make_unique<Minimap> (*this);
    addAndMakeVisible (*minimap);
    addChildComponent (quick);
    quick.onDismiss = [this] { canvas.grabKeyboardFocus(); };
    for (auto* b : { &panTg, &mapTg }) { addAndMakeVisible (b); b->setClickingTogglesState (true); }
    panTg.setToggleState (leftDragPans, juce::dontSendNotification);
    mapTg.setToggleState (showMinimap, juce::dontSendNotification);
    panTg.setTooltip ("Left-drag on empty space: ON = pan the view (Shift / Ctrl + drag = selection box), OFF = selection box  (same as the GRID tab)");
    mapTg.setTooltip ("Show the minimap (M)");
    panTg.onClick = [this] { leftDragPans = panTg.getToggleState(); };
    mapTg.onClick = [this] { setShowMinimap (mapTg.getToggleState()); };
    for (auto* b : { &modeBtn, &autoBtn, &undoBtn, &redoBtn, &snapBtn, &guideBtn, &gridBtn, &zoomOut, &zoomIn, &zoomFitBtn, &zoom100, &arrangeBtn, &clearBtn,
                     &tabComp, &tabParams, &tabLayers, &pageAddBtn, &pageDeleteBtn, &pageMenuBtn })
        addAndMakeVisible (b);
    const std::array<PanelAlignIconButton::Kind, 6> alignKinds { PanelAlignIconButton::Kind::Left, PanelAlignIconButton::Kind::HCentre,
        PanelAlignIconButton::Kind::Right, PanelAlignIconButton::Kind::Top, PanelAlignIconButton::Kind::VCentre, PanelAlignIconButton::Kind::Bottom };
    const char* alignNames[] { "Align left", "Align horizontal centres", "Align right", "Align top", "Align vertical centres", "Align bottom" };
    for (size_t i = 0; i < alignKinds.size(); ++i)
    {
        auto* b = alignButtons.add (new PanelAlignIconButton (alignKinds[i], alignNames[i]));
        b->setTooltip (alignNames[i]);
        b->onClick = [this, i] { align ((int) i); };
        addAndMakeVisible (b);
    }
    addAndMakeVisible (zoomLabel); zoomLabel.setJustificationType (juce::Justification::centred); zoomLabel.setFont (uiFont (11.0f));
    zoomLabel.setColour (juce::Label::textColourId, col::textDim);
    addAndMakeVisible (search);
    search.setTextToShowWhenEmpty ("Search components / parameters...", col::textDim);
    search.onTextChange = [this] { refreshLibrary(); };
    addAndMakeVisible (leftView);
    leftView.setScrollBarsShown (true, false);
    leftView.setViewedComponent (library.get(), false);
    addAndMakeVisible (propTitle);
    propTitle.setFont (uiFont (15.0f, true));
    addAndMakeVisible (props);
    props.addMouseListener (this, true);

    modeBtn.setTooltip ("Switch between designing (EDIT) and playing (PLAY) the panel");
    for (auto* b : { &snapBtn, &guideBtn, &gridBtn }) { b->setClickingTogglesState (true); b->setToggleState (true, juce::dontSendNotification); }
    // flat buttons inside the toolbar clusters; toggles light up in the accent colour
    for (auto* b : { &autoBtn, &undoBtn, &redoBtn, &snapBtn, &guideBtn, &gridBtn, &zoomOut, &zoomIn, &pageAddBtn, &pageDeleteBtn, &clearBtn })
    {
        b->setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        b->setColour (juce::TextButton::buttonOnColourId, col::accent.withAlpha (0.2f));
        b->setColour (juce::TextButton::textColourOffId, juce::Colour (0xffc5cdd7));
        b->setColour (juce::TextButton::textColourOnId, col::accent);
    }
    clearBtn.setColour (juce::TextButton::textColourOffId, col::error.withAlpha (0.85f));
    undoBtn.setTooltip ("Undo (Ctrl+Z)"); redoBtn.setTooltip ("Redo (Ctrl+Y)");
    zoomOut.setTooltip ("Zoom out"); zoomIn.setTooltip ("Zoom in");
    zoomLabel.setTooltip ("Click: fit the panel   Double-click: 100%");
    pageAddBtn.setTooltip ("Add a page"); pageDeleteBtn.setTooltip ("Delete the current page");
    clearBtn.setTooltip ("Remove every component from the panel (undoable)");
    gridBtn.setTooltip ("Show the layout grid");
    zoomLabel.setJustificationType (juce::Justification::centred);
    snapBtn.setTooltip ("Snap to the grid (hold Ctrl/Cmd while dragging to bypass)");
    guideBtn.setTooltip ("Smart guides: align to other components' edges and centres");
    snapBtn.onClick = [this] { snapGrid = snapBtn.getToggleState(); };
    guideBtn.onClick = [this] { smartGuides = guideBtn.getToggleState(); };
    gridBtn.onClick = [this] { showGrid = gridBtn.getToggleState(); canvas.repaint(); };
    modeBtn.onClick = [this] { setEditMode (! editMode); };
    autoBtn.setTooltip ("Start with just the keybed or generate a full layout from the patch");
    autoBtn.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Reset to starter layout");
        menu.addItem (2, "Generate all module controls");
        menu.addItem (8, "Resolve overlapping module cards");
        menu.addSectionHeader ("UI LAB");
        menu.addItem (3, "Autonomous design from scratch");
        menu.addItem (4, "Evolve current interface");
        menu.addItem (5, "Open discovery library");
        menu.addItem (6, "Stop UI Lab research", uiLabBusy);
        menu.addItem (7, "Continuous discovery from scratch", !uiLabBusy);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (autoBtn),
            [safe = juce::Component::SafePointer<PanelDesigner> (this)] (int action)
        {
            if (! safe || action == 0) return;
            if (action == 8) { safe->resolveCardOverlaps(); return; }
            if (action == 6) { safe->uiLabStop.store(true); return; }
            if (action == 7) { safe->runUiLab(true, true); return; }
            if (action == 3 || action == 4) { safe->runUiLab (action == 3); return; }
            if (action == 5) { safe->openUiLabLibrary(); return; }
            safe->pushUndo (action == 1 ? "Reset panel to starter" : "Generate panel layout");
            if (action == 1) safe->startLayout();
            else safe->autoBuild();
        });
    };
    undoBtn.onClick = [this] { proc.undo(); loadFromPatch(); };
    redoBtn.onClick = [this] { proc.redo(); loadFromPatch(); };
    zoomOut.onClick = [this] { zoomBy (0.8f, stageArea().getCentre().toFloat()); };
    zoomIn.onClick = [this] { zoomBy (1.25f, stageArea().getCentre().toFloat()); };
    zoomFitBtn.onClick = [this] { zoomFit(); };
    zoom100.onClick = [this] { zoomTo (1.0f); };
    arrangeBtn.onClick = [this]
    {
        juce::PopupMenu m;
        const bool any = ! sel.empty();
        const bool two = sel.size() >= 2, three = sel.size() >= 3;
        m.addSectionHeader ("Spacing and size");
        m.addItem (20, "Distribute horizontally", three); m.addItem (21, "Distribute vertically", three);
        m.addItem (22, "Match width", two); m.addItem (23, "Match height", two); m.addItem (24, "Match size", two);
        m.addSeparator();
        m.addItem (1, "Bring to front\tCtrl+Shift+]", any); m.addItem (2, "Bring forward\tCtrl+]", any);
        m.addItem (3, "Send backward\tCtrl+[", any); m.addItem (4, "Send to back\tCtrl+Shift+[", any);
        m.addSeparator();
        m.addItem (5, "Cut\tCtrl+X", any); m.addItem (6, "Copy\tCtrl+C", any); m.addItem (7, "Paste\tCtrl+V"); m.addItem (8, "Duplicate\tCtrl+D", any);
        m.addItem (9, "Delete\tDel", any);
        m.addSeparator();
        m.addItem (10, "Lock / unlock\tCtrl+L", any); m.addItem (11, "Select all\tCtrl+A");
        m.addSeparator();
        m.addItem (12, "Duplicate as array...", any);
        m.addItem (13, "Undo history...", proc.canUndo());
        m.addItem (14, "Panel background colour...");
        // v37: styles, templates, responsive anchoring
        m.addSeparator();
        juce::PopupMenu styles, tpl;
        styles.addItem (30, "Copy style", primary >= 0);
        styles.addItem (31, "Paste style", any && styleClipboard().isNotEmpty());
        styles.addItem (32, "Save style...", primary >= 0);
        const auto styleFiles = styleDir().findChildFiles (juce::File::findFiles, false, "*.ogstyle");
        if (! styleFiles.isEmpty()) styles.addSeparator();
        for (int i = 0; i < styleFiles.size() && i < 60; ++i) styles.addItem (400 + i, "Apply: " + styleFiles[i].getFileNameWithoutExtension(), any);
        m.addSubMenu ("Styles", styles);
        tpl.addItem (40, "Save selection as template...", any);
        const auto tplFiles = templateDir().findChildFiles (juce::File::findFiles, false, "*.ogtpl");
        if (! tplFiles.isEmpty()) tpl.addSeparator();
        for (int i = 0; i < tplFiles.size() && i < 60; ++i) tpl.addItem (500 + i, "Insert: " + tplFiles[i].getFileNameWithoutExtension());
        tpl.addSeparator();
        tpl.addItem (41, "Show templates folder");
        m.addSubMenu ("Templates", tpl);
        m.addItem (42, any ? "Auto anchors for the selection (responsive)" : "Auto anchors for all controls (responsive)");
        juce::Component::SafePointer<PanelDesigner> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe] (int r)
        {
            if (! safe) return;
            switch (r)
            {
                case 20: safe->distribute (true); break; case 21: safe->distribute (false); break;
                case 22: safe->matchSize (true, false); break; case 23: safe->matchSize (false, true); break; case 24: safe->matchSize (true, true); break;
                case 1: safe->zOrder (0); break; case 2: safe->zOrder (2); break; case 3: safe->zOrder (3); break; case 4: safe->zOrder (1); break;
                case 5: safe->cutSelected(); break; case 6: safe->copySelected(); break; case 7: safe->paste(); break;
                case 8: safe->duplicateSelected(); break; case 9: safe->deleteSelected(); break;
                case 10: safe->toggleLock(); break; case 11: safe->selectAll(); break;
                case 12: safe->showArrayDialog(); break;
                case 14: safe->chooseColour (2); break;
                case 30: safe->copyStyle(); break;
                case 31: safe->pasteStyle(); break;
                case 32: safe->saveStyle(); break;
                case 40: safe->saveSelectionAsTemplate(); break;
                case 41: templateDir().createDirectory(); templateDir().startAsProcess(); break;
                case 42: safe->autoAnchors(); break;
                case 13:
                {
                    safe->proc.finishUndoEdit();
                    const int version = safe->proc.getHistoryVersion();
                    const auto history = safe->proc.historyRows();
                    juce::PopupMenu steps;
                    for (const auto& row : history)
                        if (row.steps < 0) steps.addItem (100 - row.steps, row.label);
                    steps.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, version] (int item)
                    {
                        if (! safe || item <= 100 || safe->proc.getHistoryVersion() != version) return;
                        if (safe->proc.restoreHistory (100 - item)) safe->loadFromPatch();
                    });
                    break;
                }
                default:
                    if (r >= 400 && r < 460)
                    {
                        const auto f = styleDir().findChildFiles (juce::File::findFiles, false, "*.ogstyle");
                        if (r - 400 < f.size()) safe->applyStyleFile (f[r - 400]);
                    }
                    else if (r >= 500 && r < 560)
                    {
                        const auto f = templateDir().findChildFiles (juce::File::findFiles, false, "*.ogtpl");
                        if (r - 500 < f.size()) if (auto x = juce::parseXML (f[r - 500]); x && x->hasTagName ("SGPanelClip")) safe->insertClip (*x, "Insert template " + f[r - 500].getFileNameWithoutExtension());
                    }
                    break;
            }
        });
    };
    clearBtn.onClick = [this] { pushUndo(); model.widgets.clear(); sel.clear(); primary = -1; changed (true); };
    zoomHook.down = [this] (const juce::MouseEvent& e) { if (e.mods.isLeftButtonDown() && e.getNumberOfClicks() == 1) zoomFit(); };
    zoomHook.dbl = [this] (const juce::MouseEvent&) { zoomTo (1.0f); };
    zoomLabel.addMouseListener (&zoomHook, false);
    zoomLabel.setTooltip ("Zoom. Click: fit the panel, double-click: 100%, Ctrl + wheel: zoom");
    pageHook.down = [this] (const juce::MouseEvent& e) { if (e.mods.isPopupMenu() && pageMenuBtn.onClick) pageMenuBtn.onClick(); };
    pageBox.addMouseListener (&pageHook, true);
    alignHook.down = [this] (const juce::MouseEvent& e) { if (e.mods.isPopupMenu() && arrangeBtn.onClick) arrangeBtn.onClick(); };
    pageMenuBtn.setTooltip ("Rename, reorder, duplicate, or remove the current page");
    pageMenuBtn.onClick = [this]
    {
        const int current = model.currentPage;
        juce::PopupMenu menu;
        menu.addItem (1, "Rename current page...", ! model.pages.isEmpty());
        menu.addItem (2, "Duplicate current page", ! model.pages.isEmpty());
        menu.addItem (3, "Move page earlier", current > 0);
        menu.addItem (4, "Move page later", current + 1 < model.pages.size());
        menu.addItem (5, "Delete current page", ! model.pages.isEmpty());
        menu.addItem (7, "Preview responsive sizes...");
        juce::Component::SafePointer<PanelDesigner> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, current] (int action)
        {
            if (! safe) return;
            if (action == 2) safe->duplicatePage (current);
            else if (action == 3) safe->movePage (current, -1);
            else if (action == 4) safe->movePage (current, 1);
            else if (action == 5) safe->deletePage (current);
            else if (action == 7)
            {
                juce::DialogWindow::LaunchOptions options;
                options.content.setOwned (new PanelSizePreview (*safe));
                options.dialogTitle = "Responsive panel preview";
                options.dialogBackgroundColour = col::bg;
                options.escapeKeyTriggersCloseButton = true;
                options.resizable = true;
                options.launchAsync();
            }
            else if (action == 1 && current >= 0 && current < safe->model.pages.size())
            {
                auto prompt = std::make_unique<PageRenamePrompt> (safe->model.pages[current], [safe, current] (juce::String name)
                {
                    if (safe) safe->setPageName (current, name);
                });
                juce::DialogWindow::LaunchOptions options;
                options.content.setOwned (prompt.release());
                options.dialogTitle = "Rename page";
                options.dialogBackgroundColour = col::panel;
                options.componentToCentreAround = safe.getComponent();
                options.escapeKeyTriggersCloseButton = true;
                options.resizable = false;
                options.launchAsync();
            }
        });
    };
    addAndMakeVisible (pageBox);
    pageAddBtn.setTooltip ("Add a panel page");
    pageAddBtn.onClick = [this] { addPage(); };
    pageDeleteBtn.setTooltip ("Delete the current page");
    pageDeleteBtn.onClick = [this] { if (! model.pages.isEmpty()) deletePage (model.currentPage); };
    pageBox.setTooltip ("Choose or add a panel page. Named Page Tabs widgets can organize controls into separate tab sets.");
    pageBox.onChange = [this]
    {
        const int id = pageBox.getSelectedId();
        if (id >= 1 && id <= (model.pages.isEmpty() ? 1 : model.pages.size())) setPage (id - 1);
    };
    refreshPageBox();
    tabComp.onClick = [this] { showLeftTab (0); };
    tabParams.onClick = [this] { showLeftTab (1); };
    tabLayers.onClick = [this] { showLeftTab (2); };
    for (auto* b : { &tabComp, &tabParams, &tabLayers }) b->setRadioGroupId (7101);
    tabParams.setToggleState (true, juce::dontSendNotification);
    loadFromPatch();
    refreshLibrary();
    startTimerHz (30);
}

PanelDesigner::~PanelDesigner()
{
    uiLabStop.store(true); if (uiLabWorker.joinable()) uiLabWorker.join();
    stopTimer(); leftView.setViewedComponent (nullptr, false);
    zoomLabel.removeMouseListener (&zoomHook); pageBox.removeMouseListener (&pageHook);
    for (auto* b : alignButtons) b->removeMouseListener (&alignHook);
}

void PanelDesigner::showLeftTab (int t)
{
    // v41: a search typed in one tab no longer empties the other (a module name typed under Parameters used to
    // leave Components showing "No component matches")
    if (leftTab >= 0 && leftTab < 3) tabSearch[leftTab] = search.getText();
    leftTab = t;
    search.setText (t >= 0 && t < 3 ? tabSearch[t] : juce::String(), juce::dontSendNotification);
    (t == 0 ? tabComp : t == 1 ? tabParams : tabLayers).setToggleState (true, juce::dontSendNotification);
    search.setVisible (t != 2);
    leftView.setViewedComponent (t == 2 ? (juce::Component*) layers.get() : (juce::Component*) library.get(), false);
    refreshLibrary();
    resized();
}

void PanelDesigner::refreshLibrary()
{
    if (leftTab == 2)
    {
        layers->setSize (std::max (10, leftView.getWidth() - leftView.getScrollBarThickness()), layers->totalHeight());
        layers->repaint();
        return;
    }
    library->mode = leftTab;
    library->filter = search.getText().trim();
    library->rebuild();
    library->setSize (std::max (10, leftView.getWidth() - leftView.getScrollBarThickness()), library->totalHeight());
    library->repaint();
}

juce::StringArray PanelDesigner::libraryItemNames (int mode, int* hidden)
{
    LibraryList l (*this); l.mode = mode; l.rebuild();
    juce::StringArray r; for (auto& it : l.items) if (! it.header) r.add (it.name);
    if (hidden) *hidden = l.hiddenItems;
    return r;
}

void PanelDesigner::loadFromPatch()
{
    const int historyRestore = proc.getHistoryRestoreVersion();
    if (lastHistoryRestoreVersion != historyRestore)
    {
        lastHistoryRestoreVersion = historyRestore;
        restoredPatchVersion = proc.patchVersion.load();
        snapAnim = {};
    }
    const bool refreshLayout = restoredPatchVersion != proc.patchVersion.load();
    std::string data;
    {
        const juce::ScopedLock sl (proc.patchLock);
        data = proc.patch.panelData;
        model = PanelModel();
        model.title = juce::String (proc.patch.name);
    }
    if (! data.empty())
        if (auto x = juce::parseXML (juce::String (data))) model.fromXml (*x);
    const bool pruned = refreshLayout && pruneOrphans();
    if (! editMode) { playDesignModel = std::make_unique<PanelModel> (model); playViewportW = playViewportH = -1; }
    for (auto it = sel.begin(); it != sel.end();) it = model.find (*it) ? std::next (it) : sel.erase (it);
    if (model.find (primary) == nullptr) primary = sel.empty() ? -1 : *sel.begin();
    if (pruned)
    {
        const juce::ScopedLock sl (proc.patchLock);
        proc.patch.panelData = model.toXml()->toString().toStdString();
    }
    lastPatchVersion = proc.patchVersion.load();
    refreshPageBox();
    syncKeyboards();
    resized(); // also refresh the page selector when the new design has different pages
    refreshProps();
    canvas.repaint();
}

// Controls whose modules are gone (deleted from the grid) are removed with them, so the panel never shows dead
// knobs: bound controls, module views and value displays, the frames / labels that only held them, and the
// keyboard / wheels when the patch has no notes (Audio FX). Unbound decoration stays.
bool PanelDesigner::pruneOrphans()
{
    std::set<int> nodes;
    bool fx = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        for (auto& n : proc.patch.nodes) nodes.insert (n.id);
        fx = proc.patch.settings.gridMode == sg::GridMode::AudioFX;
    }
    auto dead = [&] (const Binding& b) { return b.kind >= 2 && b.kind <= 5 && nodes.count (b.node) == 0; };
    auto live = [&] (const Binding& b) { return b.kind == 1 || (b.kind >= 2 && b.kind <= 5 && nodes.count (b.node) > 0); };
    std::vector<juce::Rectangle<int>> gone;
    std::vector<PanelWidget> keep;
    for (auto& w : model.widgets)
    {
        const bool orphan = (dead (w.b[0]) || dead (w.b[1])) && ! live (w.b[0]) && ! live (w.b[1]);
        const bool noNotes = fx && (w.type == WType::Keyboard || w.type == WType::Wheel);
        if (orphan || noNotes) gone.push_back (w.r); else keep.push_back (w);
    }
    if (gone.empty()) return false;
    // frames (groups) and labels that only surrounded removed controls go too
    auto holdsLive = [&] (const juce::Rectangle<int>& r, int self)
    {
        for (auto& o : keep) if (o.id != self && o.type != WType::Group && o.type != WType::Label && r.contains (o.r.getCentre())) return true;
        return false;
    };
    auto heldRemoved = [&] (const juce::Rectangle<int>& r) { for (auto& g : gone) if (r.contains (g.getCentre()) || g.contains (r.getCentre())) return true; return false; };
    std::vector<PanelWidget> out;
    for (auto& w : keep)
    {
        if ((w.type == WType::Group || w.type == WType::Label) && heldRemoved (w.r) && ! holdsLive (w.r, w.id)) continue;
        out.push_back (w);
    }
    model.widgets = std::move (out);
    return true;
}

void PanelDesigner::changed (bool structural)
{
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (! model.observedModules)
        {
            model.observedModules.emplace();
            for (const auto& node : proc.patch.nodes) if (node.node) model.observedModules->insert (node.id);
        }
        if (! editMode && playDesignModel)
        {
            playDesignModel->observedModules = model.observedModules;
            playDesignModel->currentPage = model.currentPage;
            playDesignModel->snapshots = model.snapshots;
            for (const auto& runtimeWidget : model.widgets)
                if (runtimeWidget.type == WType::PageTabs)
                    if (auto* designWidget = playDesignModel->find (runtimeWidget.id)) designWidget->tabIndex = runtimeWidget.tabIndex;
            proc.patch.panelData = playDesignModel->toXml()->toString().toStdString();
        }
        else proc.patch.panelData = model.toXml()->toString().toStdString();
    }
    syncKeyboards();          // cheap: re-creates only when keyboards were added / removed, otherwise re-fits (style, size)
    layoutCanvas();
    refreshProps();
    if (leftTab == 2 || (leftTab == 1 && structural)) refreshLibrary();
    canvas.repaint();
}

void PanelDesigner::select (int id, bool add)
{
    if (! add) sel.clear();
    if (id >= 0) sel.insert (id);
    primary = id >= 0 ? id : (sel.empty() ? -1 : *sel.begin());
    refreshProps();
    if (leftTab == 2) layers->repaint();
    canvas.repaint();
}

void PanelDesigner::selectSet (const std::set<int>& ids)
{
    sel = ids;
    if (! sel.count (primary)) primary = sel.empty() ? -1 : *sel.rbegin();
    refreshProps();
    if (leftTab == 2) layers->repaint();
    canvas.repaint();
}

void PanelDesigner::setEditMode (bool e)
{
    if (editMode == e) return;
    if (! e)
    {
        playDesignModel = std::make_unique<PanelModel> (model);
        playViewportW = playViewportH = -1;
    }
    else if (playDesignModel)
    {
        model = *playDesignModel;
        playDesignModel.reset();
        playViewportW = playViewportH = -1;
    }
    editMode = e;
    if (! editMode) toolGroups.clear();
    modeBtn.setButtonText (editMode ? "EDIT" : "PLAY");
    modeBtn.setToggleState (! editMode, juce::dontSendNotification);
    syncKeyboards();
    for (juce::Component* c : { (juce::Component*) &autoBtn, (juce::Component*) &undoBtn, (juce::Component*) &redoBtn, (juce::Component*) &snapBtn,
                                (juce::Component*) &guideBtn, (juce::Component*) &gridBtn, (juce::Component*) &zoomOut, (juce::Component*) &zoomIn,
                                (juce::Component*) &zoomFitBtn, (juce::Component*) &zoom100, (juce::Component*) &arrangeBtn,
                                (juce::Component*) &clearBtn, (juce::Component*) &zoomLabel, (juce::Component*) &tabComp, (juce::Component*) &tabParams,
                                (juce::Component*) &tabLayers, (juce::Component*) &pageAddBtn, (juce::Component*) &pageDeleteBtn, (juce::Component*) &pageMenuBtn, (juce::Component*) &search, (juce::Component*) &leftView, (juce::Component*) &propTitle,
                                (juce::Component*) &props, (juce::Component*) &panTg, (juce::Component*) &mapTg })
        c->setVisible (editMode);
    for (auto* b : { &arrangeBtn, &zoomFitBtn, &zoom100, &pageMenuBtn, &panTg, &mapTg }) b->setVisible (false);
    if (leftSplit.isVisible() != editMode) { leftSplit.setVisible (editMode); rightSplit.setVisible (editMode); }
    if (editMode) { leftSplit.toFront (false); rightSplit.toFront (false); }    // actions moved to related controls (minimap: M key)
    for (auto* b : alignButtons) b->setVisible (editMode);
    if (minimap) minimap->setVisible (editMode && showMinimap);
    if (! editMode && quick.isVisible()) quick.dismiss();
    if (editMode) search.setVisible (leftTab != 2);
    if (! editMode) { sel.clear(); primary = -1; fit = true; }
    refreshProps();
    resized();
    repaint();
    canvas.repaint();
}

//------------------------------------------------------------------------------
// view
juce::Rectangle<int> PanelDesigner::stageArea() const
{
    // no empty toolbar strip when the toolbar has nothing to show (Build tab Product UI preview while playing)
    auto a = getLocalBounds().withTrimmedTop (hideModeButton && ! editMode ? productPageHeight() : 44);
    if (editMode) { a.removeFromLeft (leftW); a.removeFromRight (rightW); a.removeFromBottom (22); }
    return a;
}

void PanelDesigner::layoutCanvas()
{
    if (productOnly && ! editMode && playDesignModel && playViewportW < 0)
    {
        // Both the Build preview and exported product use the same runtime extent.
        // Include all pages and negative coordinates without rewriting the design.
        productlayout::Extent extent (model.w, model.h);
        for (const auto& w : model.widgets)
            extent.include (w.r.getX(), w.r.getY(), w.r.getWidth(), w.r.getHeight());
        // A product must preserve the designer's keyboard and every other
        // widget's exact size and relative position, including inactive tabs.
        for (auto& w : model.widgets) w.r.translate (-extent.left, -extent.top);
        model.w = extent.width();
        model.h = extent.height();
        playViewportW = model.w;
        playViewportH = model.h;
    }
    if (! editMode && playDesignModel && ! productOnly)
    {
        const auto viewport = stageArea().reduced (16);
        // Scale a crowded design as a unit instead of clipping the bottom rows or
        // pulling a bottom-anchored keybed up through the module controls.
        const int targetW = std::max (playDesignModel->w, juce::jlimit (320, 2400, viewport.getWidth()));
        const int targetH = std::max (playDesignModel->h, juce::jlimit (200, 1600, viewport.getHeight()));
        if (targetW != playViewportW || targetH != playViewportH)
        {
            const int page = model.currentPage;
            const auto snapshots = model.snapshots;
            model = *playDesignModel;
            model.currentPage = juce::jlimit (0, juce::jmax (0, model.pages.size() - 1), page);
            model.snapshots = snapshots;
            const int dx = targetW - model.w, dy = targetH - model.h;
            for (auto& w : model.widgets)
            {
                if (w.anchorX == 1) w.r.translate (dx, 0); else if (w.anchorX == 2) w.r.translate (dx / 2, 0); else if (w.anchorX == 3) w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth() + dx));
                if (w.anchorY == 1) w.r.translate (0, dy); else if (w.anchorY == 2) w.r.translate (0, dy / 2); else if (w.anchorY == 3) w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight() + dy));
                w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth()));
                w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight()));
            }
            model.w = targetW; model.h = targetH;
            playViewportW = targetW; playViewportH = targetH;
        }
    }
    canvas.setSize (model.w, model.h);
    const bool productPlayback = productOnly && ! editMode;
    const auto area = stageArea().reduced (productPlayback ? 0 : 16);
    if (fit || ! editMode)
    {
        scale = (float) productlayout::fitScale ({ model.w, model.h }, { area.getWidth(), area.getHeight() }, productPlayback ? 4.0 : (editMode ? 1.5 : 2.0));
        scale = juce::jmax (productPlayback ? 0.00001f : 0.1f, scale);
        pan = { (float) area.getX() + ((float) area.getWidth() - (float) model.w * scale) * 0.5f,
                (float) area.getY() + ((float) area.getHeight() - (float) model.h * scale) * 0.5f };
    }
    const auto clip = stageArea();
    stageClip.setBounds (clip);
    canvas.setTransform (juce::AffineTransform::scale (scale).translated (pan.x - (float) clip.getX(), pan.y - (float) clip.getY()));
    if (minimap)
    {
        const auto st = stageArea();
        minimap->setBounds (st.getRight() - 214, st.getBottom() - 144, 200, 130);
        minimap->setVisible (editMode && showMinimap);
        minimap->toFront (false);
        minimap->repaint();
    }
    zoomLabel.setText (juce::String (juce::roundToInt (scale * 100.0f)) + "%", juce::dontSendNotification);
    for (size_t i = 0; i < keyboardIds.size(); ++i)
        if (auto* w = model.find (keyboardIds[i])) { placeKeyboard ((int) i, *w); keyboards[(int) i]->setVisible (model.onPage (*w)); }
    canvas.syncAccessibilityWidgets();
    repaint (stageArea());
}

void PanelDesigner::zoomBy (float f, juce::Point<float> around)
{
    const auto pt = (around - pan) / scale;
    const float ns = juce::jlimit (0.1f, 4.0f, scale * f);
    fit = false;
    pan = around - pt * ns;
    scale = ns;
    layoutCanvas();
}
void PanelDesigner::zoomTo (float s) { zoomBy (s / scale, stageArea().getCentre().toFloat()); }
void PanelDesigner::zoomFit() { fit = true; layoutCanvas(); }

// The empty stage around the panel behaves exactly like empty space on the panel (and like the GRID tab):
// events are forwarded to the canvas in its own (panel) coordinates.
void PanelDesigner::wheelLikeGrid (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if (! editMode) return;
    // mouse wheel zooms around the cursor; Shift + wheel pans horizontally, Alt + wheel pans vertically
    if (e.mods.isShiftDown() || e.mods.isAltDown())
    {
        const float dv = (std::abs (d.deltaX) > std::abs (d.deltaY) ? d.deltaX : d.deltaY) * 500.0f;
        panBy (e.mods.isShiftDown() ? juce::Point<float> (dv, 0.0f) : juce::Point<float> (0.0f, dv));
        return;
    }
    const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
    zoomBy (std::pow (1.15f, dy * (d.isSmooth ? 6.0f : 4.0f)), e.position);
}

void PanelDesigner::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    const auto local = e.getEventRelativeTo (this).position;
    const auto propBounds = juce::Rectangle<float> ((float) props.getX(), (float) props.getY(), (float) props.getWidth() * propertyScale, (float) props.getHeight() * propertyScale);
    if (editMode && leftTab == 2 && leftView.getBounds().contains (local.toInt())
        && (e.mods.isCtrlDown() || e.mods.isCommandDown()))
    {
        layers->zoomLayers (wheelOf (d));
        return;
    }
    if (editMode && (e.mods.isCtrlDown() || e.mods.isCommandDown()) && propBounds.contains (local))
    {
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        if (dy != 0.0f)
        {
            propertyScale = juce::jlimit (0.75f, 1.5f, propertyScale * (dy > 0.0f ? 1.1f : 1.0f / 1.1f));
            resized();
        }
    }
    else if (editMode && stageArea().contains (local.toInt()))
    {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown())
        {
            const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
            if (dy != 0.0f && library)
            {
                library->textScale = juce::jlimit (0.75f, 2.0f, library->textScale * (dy > 0.0f ? 1.1f : 1.0f / 1.1f));
                library->setSize (library->getWidth(), library->totalHeight()); library->repaint();
            }
        }
        else wheelLikeGrid (e.getEventRelativeTo (this), d);
    }
    else if (e.mods.isCtrlDown() || e.mods.isCommandDown())
    {
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        if (dy != 0.0f && library && ! stageArea().contains (local.toInt()) && ! propBounds.contains (local))
        {
            library->textScale = juce::jlimit (0.75f, 2.0f, library->textScale * (dy > 0.0f ? 1.1f : 1.0f / 1.1f));
            library->repaint();
        }
    }
}

void PanelDesigner::mouseMagnify (const juce::MouseEvent& e, float s)
{
    if (editMode && stageArea().contains (e.getPosition())) zoomBy (s, e.position);
}

void PanelDesigner::mouseDown (const juce::MouseEvent& e)
{
    stageDown = editMode && stageArea().contains (e.getPosition());
    if (stageDown) canvas.mouseDown (e.getEventRelativeTo (&canvas));
}

void PanelDesigner::mouseDrag (const juce::MouseEvent& e)
{
    if (stageDown) canvas.mouseDrag (e.getEventRelativeTo (&canvas));
}

void PanelDesigner::mouseUp (const juce::MouseEvent& e)
{
    if (stageDown) canvas.mouseUp (e.getEventRelativeTo (&canvas));
    stageDown = false;
}

void PanelDesigner::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (editMode && stageArea().contains (e.getPosition())) showQuickAdd (canvas.getLocalPoint (this, e.getPosition()));
}

// searchable quick-add, the same popup as the GRID tab: every component and every parameter / output / module
void PanelDesigner::showQuickAdd (juce::Point<int> panelPos)
{
    if (! editMode) return;
    static const juce::StringArray cats { "Knobs", "Sliders", "Buttons", "Indicators", "Displays", "Module editors", "Performance", "Layout",
                                          "Macros", "Parameters", "Outputs", "Project Modules", "Text" };
    std::vector<QuickAdd::Item> items;
    LibraryList comps (*this); comps.mode = 0; comps.rebuild();
    for (auto& it : comps.items)
        if (! it.header && it.desc.isNotEmpty())
        {
            QuickAdd::Item q; q.name = it.name; q.id = it.desc; q.help = it.help; q.sub = it.section;
            q.cat = juce::jmax (0, cats.indexOf (it.section));
            items.push_back (q);
        }
    LibraryList pars (*this); pars.mode = 1; pars.includeCollapsedRows = true; pars.rebuild();
    juce::String module;
    for (auto& it : pars.items)
    {
        if (it.header) { module = it.name.upToFirstOccurrenceOf ("  #", false, false); continue; }
        if (it.desc.isEmpty()) continue;
        QuickAdd::Item q; q.rowColour = it.dot; q.id = it.desc;
        if (it.desc.startsWith ("panel:m:")) { q.name = it.name; q.cat = 8; q.sub = "Macro knob"; q.help = "A knob for this macro"; }
        else if (it.desc.startsWith ("panel:p:")) { q.name = it.name; q.cat = 9; q.sub = module + (it.value.isNotEmpty() ? "  -  " + it.value : juce::String()); q.help = "A control bound to " + module + " / " + it.name; }
        else if (it.desc.startsWith ("panel:o:")) { q.name = it.name.fromFirstOccurrenceOf (" ", false, false); q.cat = 10; q.sub = module; q.help = "An LED / meter showing this output of " + module; }
        else if (it.desc.startsWith ("panel:n:") || it.desc.startsWith ("panel:c:"))
        { q.name = module; q.cat = 11; q.sub = it.name + " - #" + it.desc.fromLastOccurrenceOf (":", false, false); q.help = it.help; }
        else continue;
        items.push_back (q);
    }
    quick.numCats = cats.size();
    quick.catName = [] (int c) { return c >= 0 && c < cats.size() ? cats[c] : juce::String(); };
    quick.catColour = [] (int c) { return c >= 8 && c <= 11 ? (c == 8 ? col::accent : c == 9 ? juce::Colour (0xff54a0ff) : c == 10 ? juce::Colour (0xff1dd1a1) : juce::Colour (0xfffeca57))
                                                 : componentSectionColour (c >= 0 && c < cats.size() ? cats[c] : juce::String()); };
    quick.setPlaceholder ("Type to search components, parameters and modules...");
    quick.dragResults = true;
    juce::Component::SafePointer<PanelDesigner> safe (this);
    quick.onPick = [safe, panelPos] (const QuickAdd::Item& it)
    {
        if (safe == nullptr) return;
        safe->canvas.grabKeyboardFocus();
        safe->addFromDescription (it.id, panelPos);
    };
    const auto at = getLocalPoint (&canvas, panelPos);
    quick.open (std::move (items), at, "Add to panel");
}

//------------------------------------------------------------------------------
// editing operations
// Only card edges can change the set of occupied horizontal intervals.
// Prefer the drop point, then the least canvas growth. Never move existing controls.
static juce::Rectangle<int> freeCardBounds (int width, int height, int cw, int ch,
                                             juce::Point<int> centre, std::vector<juce::Rectangle<int>> occupied)
{
    constexpr int gap = 12;
    const bool automatic = centre.x < 0;
    const int px = automatic ? gap : std::clamp (centre.x - cw / 2, gap, std::max (gap, width - gap - cw));
    const int py = automatic ? gap : std::clamp (centre.y - ch / 2, gap, std::max (gap, height - gap - ch));
    std::vector<int> ys { gap, py };
    for (auto& r : occupied)
    {
        r = r.expanded (gap);
        ys.push_back (r.getBottom());
        if (r.getY() >= gap + ch) ys.push_back (r.getY() - ch);
    }
    std::sort (occupied.begin(), occupied.end(), [] (auto a, auto b) { return a.getX() < b.getX(); });
    std::sort (ys.begin(), ys.end());
    ys.erase (std::unique (ys.begin(), ys.end()), ys.end());
    juce::Rectangle<int> best;
    double bestGrowth = 0, bestDistance = 0;
    for (int y : ys)
    {
        if (y < gap) continue;
        auto consider = [&] (int x)
        {
            const double growth = std::max (double (x + cw + gap) / std::max (1, width),
                                             double (y + ch + gap) / std::max (1, height));
            const double cost = std::max (1.0, growth);
            const double dx = x - px, dy = y - py, distance = dx * dx + dy * dy;
            if (best.isEmpty() || cost < bestGrowth || (cost == bestGrowth && distance < bestDistance))
            {
                best = { x, y, cw, ch };
                bestGrowth = cost;
                bestDistance = distance;
            }
        };
        int left = gap;
        for (const auto& r : occupied)
        {
            if (r.getBottom() <= y || r.getY() >= y + ch) continue;
            if (r.getX() - left >= cw) consider (std::clamp (px, left, r.getX() - cw));
            left = std::max (left, r.getRight());
        }
        consider (std::max (left, px));
        if (bestGrowth == 1.0 && bestDistance == 0.0) break;
    }
    return best;
}

juce::Rectangle<int> PanelDesigner::placeCard (int cw, int ch, juce::Point<int> centre, const std::set<int>& skip)
{
    std::vector<juce::Rectangle<int>> occupied;
    for (const auto& w : model.widgets)
        if (w.type != WType::Rect && model.onPage (w) && ! skip.count (w.id)) occupied.push_back (w.r);
    const auto bounds = freeCardBounds (model.w, model.h, cw, ch, centre, std::move (occupied));
    if (bounds.getRight() + 12 > model.w || bounds.getBottom() + 12 > model.h) fit = true;
    model.w = std::max (model.w, bounds.getRight() + 12);
    model.h = std::max (model.h, bounds.getBottom() + 12);
    return bounds;
}

void PanelDesigner::resolveCardOverlaps()
{
    // Generated card controls have consecutive IDs, even when layers have been reordered.
    bool moved = false;
    // Move the newly dropped card first, leaving the original layout in place.
    std::vector<int> cards;
    for (const auto& w : model.widgets)
        if (w.type == WType::Group && ! w.locked && model.onPage (w)) cards.push_back (w.id);
    std::sort (cards.rbegin(), cards.rend());
    for (int cardId : cards)
    {
        const auto& card = *model.find (cardId);
        std::set<int> ids { card.id };
        int node = -1;
        bool locked = false;
        for (int id = card.id + 1; auto* child = model.find (id); ++id)
        {
            if (child->page != card.page || child->tabGroup != card.tabGroup || ! card.r.contains (child->r)
                || child->b[0].kind != 2 || child->b[0].node < 0
                || (node >= 0 && node != child->b[0].node)) break;
            node = child->b[0].node;
            ids.insert (id);
            locked |= child->locked;
        }
        if (locked || node < 0) continue;
        const bool overlap = std::any_of (model.widgets.begin(), model.widgets.end(), [&] (const auto& w)
        {
            return ! ids.count (w.id) && w.type != WType::Rect && model.onPage (w) && card.r.intersects (w.r);
        });
        if (! overlap) continue;
        if (! moved) pushUndo ("Resolve overlapping module cards");
        const auto dest = placeCard (card.r.getWidth(), card.r.getHeight(), card.r.getCentre(), ids);
        const auto delta = dest.getPosition() - card.r.getPosition();
        for (int id : ids) model.find (id)->r.translate (delta.x, delta.y);
        moved = true;
    }
    if (moved) { fit = true; changed (true); }
}

juce::Point<int> PanelDesigner::findFreeCentre (juce::Rectangle<int> footprint) const
{
    const int gap = std::max (8, model.grid);
    std::vector<juce::Rectangle<int>> occupied;
    for (const auto& widget : model.widgets)
        if (model.onPage (widget) && widget.type != WType::Rect)
            occupied.push_back (widget.r.expanded (gap / 2));
    const auto fits = [&] (const juce::Rectangle<int>& candidate)
    {
        return std::none_of (occupied.begin(), occupied.end(), [&] (const auto& bounds) { return bounds.intersects (candidate); });
    };
    for (int y = gap; y <= model.h - footprint.getHeight() - gap; y += gap)
        for (int x = gap; x <= model.w - footprint.getWidth() - gap; x += gap)
        {
            const auto candidate = footprint.withPosition (x, y);
            if (fits (candidate)) return candidate.getCentre();
        }
    return { model.w / 2, model.h / 2 };
}

int PanelDesigner::addWidget (WType t, juce::Point<int> centre, bool undo, bool refresh)
{
    if (undo) pushUndo();
    PanelWidget w;
    w.id = model.nextId++;
    w.type = t;
    w.page = model.pages.isEmpty() || t == WType::PageTabs ? 0 : model.currentPage + 1;
    if (t == WType::PageTabs)
    {
        w.tabNames.add ("Main"); w.tabNames.add ("FX"); w.tabNames.add ("Modulation");
        w.label = "Instrument tabs";
    }
    w.r = defaultSize (t);
    if (t == WType::Keyboard) w.r.setWidth (juce::jmax (200, model.w - 32));
    if (centre.x < 0) centre = findFreeCentre (w.r);
    const int g = std::max (1, model.grid);
    w.r.setCentre (centre);
    w.r.setPosition ((int) std::lround ((double) w.r.getX() / g) * g, (int) std::lround ((double) w.r.getY() / g) * g);
    w.r.setPosition (juce::jlimit (0, juce::jmax (0, model.w - w.r.getWidth()), w.r.getX()), juce::jlimit (0, juce::jmax (0, model.h - w.r.getHeight()), w.r.getY()));
    static const char* defLabels[] = { "Knob", "Slider", "Fader", "Switch", "XY", "Label", "Section", "OUTPUT", "Keyboard", "Meter", "Value",
                                       "Button", "LED", "Mode", "Value", "DISPLAY", "SPECTRUM", "Envelope", "Mod", "", "" };
    if ((size_t) t < std::size (defLabels)) w.label = defLabels[(size_t) t];
    else if (t != WType::PageTabs) w.label = wTypeName (t);
    switch (t)
    {
        case WType::Label: w.fontSize = 20.0f; break;
        case WType::Group: w.fontSize = 12.0f; break;
        case WType::Rect: w.colour = juce::Colour (kPalette[4]); w.fontSize = 16.0f; w.showLabel = false; break;
        case WType::Line: w.colour = juce::Colour (0xff59606b); w.showLabel = false; break;
        case WType::Meter: case WType::Keyboard: w.showLabel = false; break;
        case WType::LED: w.colour = juce::Colour (0xffff5a5a); break;
        default: break;
    }
    model.widgets.push_back (w);
    if (isBackgroundType (t))
    {   // shapes go behind the controls
        auto last = model.widgets.back(); model.widgets.pop_back();
        model.widgets.insert (model.widgets.begin(), last);
    }
    sel = { w.id }; primary = w.id;
    if (refresh)
    {
        changed (true);
        canvas.grabKeyboardFocus();
    }
    return w.id;
}

int PanelDesigner::addFromDescription (const juce::String& desc, juce::Point<int> centre)
{
    const auto t = juce::StringArray::fromTokens (desc, ":", "");
    if (t.size() < 3 || t[0] != "panel") return -1;
    const juce::String kind = t[1];
    if (kind != "w" && kind != "m" && kind != "p" && kind != "o" && kind != "n" && kind != "c") return -1;
    if ((kind == "p" || kind == "o") && t.size() < 4) return -1;
    if (kind == "w")
    {
        const int id = addWidget ((WType) juce::jlimit (0, (int) WType::Num - 1, t[2].getIntValue()), centre);
        if (auto* w = model.find (id))
        {
            w->style = t.size() > 3 ? t[3].getIntValue() : 0;
            if (w->type == WType::Wheel && w->style == 1) w->label = "Pitch";
            if (w->type == WType::Button && w->style == 1) w->label = "Hold";
            if (w->type == WType::Toggle && w->style == 2) w->label = "On";
            // v47 pro components: sensible sizes and labels for the new styles
            const auto c = w->r.getCentre();
            if (w->type == WType::Meter && w->style == 2) { w->r.setSize (150, 90); w->r.setCentre (c); }
            if (w->type == WType::Toggle && w->style == 3) { w->label = "Power"; }
            if (w->type == WType::Toggle && w->style == 4) { w->r.setSize (96, 40); w->r.setCentre (c); w->label = "ON"; }
            if (w->type == WType::Button && (w->style == 2 || w->style == 3)) w->label = "Action";
            if (w->type == WType::Dropdown && w->style == 1) { w->r.setSize (240, 44); w->r.setCentre (c); w->label = "Mode"; }
            if (w->type == WType::Value && w->style == 1) { w->r.setSize (200, 40); w->r.setCentre (c); w->label = "Level"; }
            if (w->type == WType::Label && w->style == 3) { w->label = "SECTION"; w->fontSize = 14.0f; }
            if (w->type == WType::Label && w->style == 4) { w->label = "Caption text"; w->fontSize = 12.0f; }
            if (w->type == WType::Label && w->style == 5) { w->label = "NEW"; w->fontSize = 12.0f; w->r.setSize (90, 28); w->r.setCentre (c); }
            if (w->type == WType::Rect && w->style >= 3) { w->colour = col::accent; w->r.setSize (280, 180); w->r.setCentre (c); }
            if (w->type == WType::Knob && w->style >= 5) w->showValue = true;
            changed (false);
        }
        return id;
    }
    if ((kind == "c" || kind == "n") && model.placedModules().count (t[2].getIntValue())) return -1;
    pushUndo();
    if (kind == "m")
    {
        const int id = addWidget (WType::Knob, centre, false);
        if (auto* w = model.find (id)) { w->b[0] = { 1, t[2].getIntValue(), -1, 0 }; w->label = "Macro " + juce::String (t[2].getIntValue() + 1); }
        changed (false);
        return id;
    }
    const int nodeId = t[2].getIntValue();
    juce::String mname; sg::Category cat {}; std::vector<int> faceKnobs, faceChoices; bool hasGraph = false;
    juce::Point<int> faceSize;
    int prmCount = 0; bool isChoice = false; int nChoices = 0; juce::String pname, oname;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (! n || ! n->node) return -1;
        const auto& sp = n->node->spec;
        mname = n->label.empty() ? juce::String (sp.name) : juce::String (n->label);
        cat = sp.cat;
        hasGraph = hasEditorView (*n->node);
        if (kind == "c")
        {
            // Start with the actual Grid order, then include controls hidden by the compact face.
            if (gridFace) faceSize = gridFace (*n, faceKnobs, faceChoices);
            const auto& gd = graphs::graphFor (sp);
            hasGraph = faceSize.y > 0 || gd.kind != graphs::Kind::None || modern::handles (sp.editor)
                       || codeview::displayHeight (*n->node) > 0 || (! gridFace && ! sp.editor.empty());
            faceChoices.erase (std::remove_if (faceChoices.begin(), faceChoices.end(), [&] (int i) { return ! graphs::showAutomaticChoice (sp, i, modulecontrols::fmConnected(proc.patch, *n)); }), faceChoices.end());
            std::set<int> included (faceKnobs.begin(), faceKnobs.end());
            included.insert (faceChoices.begin(), faceChoices.end());
            for (int i = 0; i < (int) sp.params.size(); ++i)
            {
                const auto& ps = sp.params[(size_t) i];
                if (included.count (i) || !modulecontrols::visible(proc.patch, *n, i)) continue;
                if (ps.isChoice())
                {
                    if (ps.name.rfind ("Gate ", 0) != 0 && graphs::showAutomaticChoice (sp, i, modulecontrols::fmConnected(proc.patch, *n))) faceChoices.push_back (i);
                    continue;
                }
                if ((sp.editor == "steps" || sp.editor == "trancegate") && ps.name.rfind ("Step ", 0) == 0) continue;
                if ((sp.id == "vst_plugin" || sp.id == "hosted_plugin") && ps.name.rfind ("Map ", 0) == 0) continue;
                if (std::find (gd.owned.begin(), gd.owned.end(), i) == gd.owned.end()) faceKnobs.push_back (i);
            }
        }
        if (kind == "p" && t.size() > 3)
        {
            const int pi = t[3].getIntValue();
            if (pi < 0 || pi >= (int) sp.params.size()) return -1;
            pname = sp.params[(size_t) pi].name; isChoice = sp.params[(size_t) pi].isChoice(); nChoices = (int) sp.params[(size_t) pi].choices.size();
        }
        if (kind == "o")
        {
            const int port = t[3].getIntValue();
            if (port < 0 || port >= (int) sp.outs.size()) return -1;
            oname = sp.outs[(size_t) port].name;
        }
        prmCount = (int) sp.params.size();
    }
    juce::ignoreUnused (prmCount);
    const auto colr = categoryColour (cat);
    int result = -1;
    if (kind == "p")
    {
        const int pi = t[3].getIntValue();
        const WType wt = isChoice ? (nChoices == 2 ? WType::Toggle : WType::Dropdown) : WType::Knob;
        result = addWidget (wt, centre, false);
        if (auto* w = model.find (result)) { w->b[0] = { 2, 0, nodeId, pi }; w->label = pname; w->colour = colr; }
    }
    else if (kind == "o")
    {
        result = addWidget (WType::LED, centre, false);
        if (auto* w = model.find (result)) { w->b[0] = { 3, 0, nodeId, t[3].getIntValue() }; w->label = mname + " " + oname; w->colour = colr; w->r.setWidth (std::max (120, w->r.getWidth())); }
    }
    else if ((kind == "n" || kind == "c") && [&] { const juce::ScopedLock sl (proc.patchLock); auto* n = proc.patch.find (nodeId); return n && codeModuleHasUi (*n->node); }())
    {
        result = addCodeModuleUi (nodeId, centre);
    }
    else if (kind == "n" || kind == "c")
    {
        if (hasGraph && kind == "n")
        {
            result = addWidget (WType::ModuleView, centre, false);
            if (auto* w = model.find (result)) { w->b[0] = { 2, 0, nodeId, 0 }; w->label = mname; w->colour = colr; }
        }
        else
        {
            const int nk = (int) faceKnobs.size(), nc = (int) faceChoices.size();
            const bool dense = nk > 8 || nc > 4;
            const int knobWidth = dense ? 80 : 60;
            const int preferred = std::max (faceSize.x, dense ? (nk > 64 ? 976 : 656) : 256);
            const int gw = std::max (dense ? 336 : 160, std::min (preferred, model.w - 24));
            const int cols = std::max (1, (gw - 16) / knobWidth);
            const int choiceCols = std::max (1, std::min (nc, (gw - 16) / 116));
            const int choiceHeight = ((nc + choiceCols - 1) / choiceCols) * 48;
            const int graphHeight = hasGraph ? std::max (86, faceSize.y + 10) : 0;
            const int gh = 40 + graphHeight + choiceHeight + ((nk + cols - 1) / cols) * 84;
            const auto bounds = placeCard (gw, gh, centre);
            centre = bounds.getCentre();
            result = addWidget (WType::Group, centre, false, false);
            auto* gp = model.find (result);
            gp->r = bounds; gp->label = mname; gp->colour = colr;
            const auto origin = gp->r.getPosition();
            if (hasGraph)
            {
                const int id = addWidget (WType::ModuleView, centre, false, false);
                auto* view = model.find (id);
                view->r = { origin.x + 8, origin.y + 29, gw - 16, graphHeight - 5 };
                view->b[0] = { 2, 0, nodeId, 0 };
                view->label = mname; view->colour = colr; view->showLabel = false;
            }
            for (int i = 0; i < nc; ++i)
            {
                const int id = addWidget (WType::Dropdown, {}, false, false);
                auto* w = model.find (id);
                const int width = (gw - 16) / choiceCols;
                w->r = { origin.x + 8 + i % choiceCols * width, origin.y + 30 + graphHeight + i / choiceCols * 48, width - 6, 44 };
                w->b[0] = { 2, 0, nodeId, faceChoices[(size_t) i] }; w->colour = colr;
                const juce::ScopedLock sl (proc.patchLock);
                if (auto* n = proc.patch.find (nodeId)) w->label = n->node->spec.params[(size_t) faceChoices[(size_t) i]].name;
            }
            for (int i = 0; i < nk; ++i)
            {
                const int id = addWidget (WType::Knob, {}, false, false);
                auto* w = model.find (id);
                w->r = { origin.x + 8 + i % cols * knobWidth, origin.y + 30 + graphHeight + choiceHeight + i / cols * 84, knobWidth, 84 };
                w->b[0] = { 2, 0, nodeId, faceKnobs[(size_t) i] }; w->colour = colr;
                const juce::ScopedLock sl (proc.patchLock);
                if (auto* n = proc.patch.find (nodeId)) w->label = n->node->spec.params[(size_t) faceKnobs[(size_t) i]].name;
            }
        }
    }
    // A module is ready to preview after dropping it. Show edit handles on explicit selection.
    if (result >= 0 && (kind == "n" || kind == "c"))
    {
        if (auto* card = model.find (result)) card->moduleCardNode = nodeId;
        sel.clear(); primary = -1;
    }
    changed (true);
    canvas.grabKeyboardFocus();
    return result;
}

//------------------------------------------------------------------------------
// v16.17: the 'ui' elements of a Code module (Script: ui ...; C++: SG_UI (...)) as Panel widgets
namespace
{
struct CodeUi
{
    std::string kind, a, b, text, tooltip;
    int style = -1, value = -1, page = 0;
};
std::vector<CodeUi> codeUiOf (const sg::Node& n)
{
    std::vector<CodeUi> v;
    if (auto* sn = dynamic_cast<const sg::ScriptNode*> (&n))
    {
        if (auto pr = sn->getProgram()) for (auto& u : pr->ui) v.push_back ({ u.kind, u.a, u.b, u.text });
        if (auto pr = sn->getProgram(); pr && pr->drawHeight > 0)
        {
            bool has = false; for (auto& u : v) has |= u.kind == "display";
            if (! has) v.insert (v.begin(), { "display", "", "", "" });
        }
    }
    else if (auto* cn = dynamic_cast<const sg::CppCodeNode*> (&n))
    {
        if (auto m = cn->getModule())
        {
            for (auto& u : m->decl.ui) v.push_back ({ u.kind, u.a, u.b, u.text, u.tooltip, u.style, u.value, u.page });
            if (m->decl.hasDraw) { bool has = false; for (auto& u : v) has |= u.kind == "display"; if (! has) v.insert (v.begin(), { "display", "", "", "" }); }
        }
    }
    return v;
}
}

bool PanelDesigner::codeModuleHasUi (const sg::Node& n)
{
    // only modules that declare widgets (ui ... / SG_UI); a module with just a display stays a Module editor widget
    if (auto* sn = dynamic_cast<const sg::ScriptNode*> (&n)) { auto pr = sn->getProgram(); return pr && ! pr->ui.empty(); }
    if (auto* cn = dynamic_cast<const sg::CppCodeNode*> (&n))
    {
        auto m = cn->getModule();
        return m && std::any_of (m->decl.ui.begin(), m->decl.ui.end(), [] (const auto& u) { return u.kind != "__page"; });
    }
    return false;
}

int PanelDesigner::addCodeModuleUi (int nodeId, juce::Point<int> centre)
{
    std::vector<CodeUi> items;
    juce::String mname; juce::Colour colr;
    std::vector<std::string> pnames, onames, watches, tables;
    // v38: other modules, for controls declared as Module.Param
    struct Other { int id; std::string label, type, name; std::vector<std::string> params, outs; };
    std::vector<Other> others;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (nodeId);
        if (n == nullptr) return -1;
        for (const auto& o : proc.patch.nodes)
        {
            if (! o.node || o.type == "group_in" || o.type == "group_out") continue;
            Other ot { o.id, sg::uiKey (o.label), sg::uiKey (o.type), sg::uiKey (o.node->spec.name), {}, {} };
            for (auto& p : o.node->spec.params) ot.params.push_back (sg::uiKey (p.name));
            for (auto& p : o.node->spec.outs) ot.outs.push_back (sg::uiKey (p.name));
            others.push_back (std::move (ot));
        }
        items = codeUiOf (*n->node);
        mname = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
        colr = categoryColour (n->node->spec.cat);
        for (auto& p : n->node->spec.params) pnames.push_back (p.name);
        for (auto& o : n->node->spec.outs) onames.push_back (o.name);
        if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()))
        {
            watches = sn->watchNames;
            for (int t = 0; t < sn->numWaveDraws(); ++t) tables.push_back (sn->waveDrawName (t));
        }
    }
    if (items.empty()) return -1;
    // C++ Code panel pages are shared with the regular PANEL workspace.
    // Map each module-local page index to the panel's 1-based widget page value.
    std::vector<int> pageMap (1, 0);
    for (const auto& u : items)
        if (u.kind == "__page")
        {
            const juce::String pageName (u.text);
            int panelIndex = model.pages.indexOf (pageName);
            if (panelIndex < 0) { model.pages.add (pageName); panelIndex = model.pages.size() - 1; }
            if ((int) pageMap.size() <= u.page) pageMap.resize ((size_t) u.page + 1, 0);
            pageMap[(size_t) u.page] = panelIndex + 1;
        }
    auto idxOf = [] (const std::vector<std::string>& v, const std::string& s) { for (size_t i = 0; i < v.size(); ++i) if (v[i] == s) return (int) i; return -1; };
    // flow layout inside a group: big items (display, scope, spectrum, xy, wavedraw, keyboard) get their own row
    const int gw = 520, pad = 8;
    struct Placed { PanelWidget w; };
    std::vector<PanelWidget> made;
    int x = pad, y = 30, rowH = 0;
    int requestedStyle = -1, requestedPage = 0;
    auto place = [&] (PanelWidget w, int ww, int hh, bool fullRow)
    {
        if (fullRow) { if (x > pad) { y += rowH + 6; x = pad; rowH = 0; } ww = gw - 2 * pad; }
        if (x + ww > gw - pad && x > pad) { y += rowH + 6; x = pad; rowH = 0; }
        w.r = { x, y, ww, hh };
        x += ww + 6; rowH = juce::jmax (rowH, hh);
        if (fullRow) { y += rowH + 6; x = pad; rowH = 0; }
        if (requestedStyle >= 0) w.style = juce::jlimit (0, wTypeNumStyles (w.type) - 1, requestedStyle);
        w.page = requestedPage;
        w.colour = colr; w.fontSize = 10.5f;
        made.push_back (w);
    };
    for (auto& u : items)
    {
        if (u.kind == "__page") continue;
        requestedStyle = u.style;
        PanelWidget w; w.label = juce::String (u.text.empty() ? u.a : u.text);
        w.tooltip = juce::String (u.tooltip);
        const int pi = idxOf (pnames, u.a);
        // v38: macroN -> host macro, Module.Param -> another module (label first, then type / name; this module last)
        auto outside = [&] (const std::string& name, bool allowOut) -> Binding
        {
            Binding b;
            if (idxOf (pnames, name) >= 0) return b;
            const auto t = sg::parseUiTarget (name, sg::kNumMacros);
            if (t.isMacro()) { b.kind = 1; b.macro = t.macro; return b; }
            if (! t.isExternal()) return b;
            const auto mk = sg::uiKey (t.module), pk = sg::uiKey (t.param);
            for (int pass = 0; pass < 3 && b.kind == 0; ++pass)
                for (auto& o : others)
                {
                    const bool match = pass == 0 ? (! o.label.empty() && o.label == mk) : pass == 1 ? (o.type == mk || o.name == mk) && o.id != nodeId : (o.type == mk || o.name == mk);
                    if (! match) continue;
                    if (const int p = idxOf (o.params, pk); p >= 0) { b.kind = 2; b.node = o.id; b.param = p; break; }
                    if (allowOut) if (const int q = idxOf (o.outs, pk); q >= 0 && q < 8) { b.kind = 3; b.node = o.id; b.param = q; break; }
                }
            return b;
        };
        auto bindP = [&] (PanelWidget& ww)
        {
            if (pi >= 0) { ww.b[0] = { 2, 0, nodeId, pi }; return; }
            const auto b = outside (u.a, false);
            if (b.kind != 0) { ww.b[0] = b; if (u.text.empty()) ww.label = juce::String (u.a); }
        };
        auto bindV = [&] (PanelWidget& ww)
        {
            if (pi < 0 && idxOf (watches, u.a) < 0 && idxOf (onames, u.a) < 0)
                if (const auto b = outside (u.a, true); b.kind != 0) { ww.b[0] = b; return; }
            if (const int wi = idxOf (watches, u.a); wi >= 0) ww.b[0] = { 4, 0, nodeId, wi };
            else if (const int oi = idxOf (onames, u.a); oi >= 0 && oi < 8) ww.b[0] = { 3, 0, nodeId, oi };
            else if (pi >= 0) ww.b[0] = { 2, 0, nodeId, pi };
        };
        const auto& k = u.kind;
        requestedPage = (u.page > 0 && u.page < (int) pageMap.size()) ? pageMap[(size_t) u.page] : 0;
        if (k == "tabs" || k == "snapshot") requestedPage = 0;
        if (k == "knob")          { w.type = WType::Knob;      bindP (w); place (w, 64, 84, false); }
        else if (k == "slider")   { w.type = WType::SliderH;   bindP (w); place (w, 160, 44, false); }
        else if (k == "vslider")  { w.type = WType::SliderV;   bindP (w); place (w, 48, 130, false); }
        else if (k == "toggle")   { w.type = WType::Toggle;    bindP (w); place (w, 64, 56, false); }
        else if (k == "button" || k == "pad") { w.type = WType::Button; if (u.style < 0) w.style = 0; bindP (w); place (w, k == "pad" ? 64 : 84, k == "pad" ? 64 : 32, false); }
        else if (k == "triggerpad") { w.type = WType::Pad; w.style = 0; w.note = u.value >= 0 ? u.value : 36; place (w, 72, 72, false); }
        else if (k == "dropdown") { w.type = WType::Dropdown;  bindP (w); place (w, 130, 44, false); }
        else if (k == "number")   { w.type = WType::NumberBox; bindP (w); place (w, 96, 44, false); }
        else if (k == "wheel")    { w.type = WType::Wheel;     bindP (w); place (w, 40, 130, false); }
        else if (k == "xy")
        {
            w.type = WType::XYPad; bindP (w);
            if (const int pj = idxOf (pnames, u.b); pj >= 0) w.b[1] = { 2, 0, nodeId, pj };
            else if (const auto ob = outside (u.b, false); ob.kind != 0) w.b[1] = ob;
            w.label = juce::String (u.text.empty() ? u.a + " / " + u.b : u.text);
            place (w, 160, 150, false);
        }
        else if (k == "meter")    { w.type = WType::Meter; bindV (w); place (w, 28, 130, false); }
        else if (k == "led")      { w.type = WType::LED;   bindV (w); place (w, 90, 28, false); }
        else if (k == "value")    { w.type = WType::Value; bindV (w); place (w, 110, 44, false); }
        else if (k == "lcd")      { w.type = WType::LCD;   bindV (w); place (w, 160, 52, false); }
        else if (k == "label")    { w.type = WType::Label; w.label = juce::String (u.text); place (w, gw - 2 * pad, 22, true); }
        else if (k == "keyboard") { w.type = WType::Keyboard; w.label = juce::String (u.text.empty() ? "Keys" : u.text); place (w, 0, 70, true); }
        else if (k == "spectrum") { w.type = WType::Spectrum; w.label = juce::String (u.text.empty() ? "SPECTRUM" : u.text); place (w, 0, 110, true); }
        else if (k == "scope" || k == "display")
        {
            // the module's own view (its @draw display, or its scope) - falls back to the output scope
            const bool view = [&] { const juce::ScopedLock sl (proc.patchLock); auto* n = proc.patch.find (nodeId); return n && hasEditorView (*n->node); }();
            w.type = view ? WType::ModuleView : WType::Scope;
            if (view) { w.b[0] = { 2, 0, nodeId, 0 }; w.showLabel = false; }
            if (w.label.isEmpty()) w.label = mname;
            place (w, 0, view ? 130 : 110, true);
        }
        else if (k == "wavedraw")
        {
            w.type = WType::WaveDraw;
            if (const int ti = idxOf (tables, u.a); ti >= 0) w.b[0] = { 5, 0, nodeId, ti };
            place (w, 0, 120, true);
        }
        else if (k == "group")    { w.type = WType::Group; w.label = juce::String (u.text.empty() ? u.a : u.text); place (w, 0, 140, true); }
        else if (k == "image")    { w.type = WType::Image; w.style = 0; place (w, 0, 140, true); }
        else if (k == "tabs")     { w.type = WType::PageTabs; w.page = 0; place (w, 0, 32, true); }
        else if (k == "snapshot") { w.type = WType::Snapshot; w.page = 0; place (w, 0, 40, true); }
        else if (k == "rect")     { w.type = WType::Rect; place (w, 0, 90, true); }
        else if (k == "line")     { w.type = WType::Line; place (w, 0, 8, true); }
    }
    if (x > pad) y += rowH + 6;
    const int gh = y + pad;
    const auto bounds = placeCard (gw, gh, centre);
    const int gid = addWidget (WType::Group, bounds.getCentre(), false, false);
    auto* gp = model.find (gid);
    gp->r = bounds;
    gp->label = mname; gp->colour = colr;
    const auto origin = gp->r.getPosition();
    for (auto w : made)
    {
        w.id = model.nextId++;
        w.r.translate (origin.x, origin.y);
        model.widgets.push_back (w);
    }
    return gid;
}

void PanelDesigner::deleteSelected()
{
    if (sel.empty()) return;
    pushUndo ("Delete panel controls");
    model.widgets.erase (std::remove_if (model.widgets.begin(), model.widgets.end(), [this] (const PanelWidget& w) { return sel.count (w.id) > 0; }), model.widgets.end());
    sel.clear(); primary = -1;
    changed (true);
}

void PanelDesigner::duplicateSelected()
{
    if (sel.empty()) return;
    pushUndo ("Duplicate panel controls");
    std::set<int> made;
    std::vector<PanelWidget> copies;
    for (auto& w : model.widgets)
        if (sel.count (w.id)) { auto c = w; c.id = model.nextId++; c.r.translate (16, 16); c.locked = false; copies.push_back (c); made.insert (c.id); }
    model.widgets.insert (model.widgets.end(), copies.begin(), copies.end());
    sel = made; primary = copies.empty() ? -1 : copies.back().id;
    changed (true);
}

static juce::String& internalClipboard() { static juce::String s; return s; }

void PanelDesigner::copySelected()
{
    if (sel.empty()) return;
    juce::XmlElement x ("SGPanelClip");
    for (auto& w : model.widgets) if (sel.count (w.id)) PanelModel::widgetToXml (w, *x.createNewChildElement ("W"));
    internalClipboard() = x.toString();
    juce::SystemClipboard::copyTextToClipboard (internalClipboard());
}

void PanelDesigner::cutSelected() { copySelected(); deleteSelected(); }

void PanelDesigner::paste()
{
    auto x = juce::parseXML (juce::SystemClipboard::getTextFromClipboard());
    if (! x || ! x->hasTagName ("SGPanelClip")) x = juce::parseXML (internalClipboard());     // no system clipboard available
    if (! x || ! x->hasTagName ("SGPanelClip")) return;
    insertClip (*x, "Paste panel controls");
}

void PanelDesigner::insertClip (const juce::XmlElement& clip, const juce::String& undoName)
{
    const auto* x = &clip;
    std::vector<PanelWidget> ws;
    juce::Rectangle<int> bb;
    for (auto* e : x->getChildWithTagNameIterator ("W")) { ws.push_back (PanelModel::widgetFromXml (*e)); bb = bb.isEmpty() ? ws.back().r : bb.getUnion (ws.back().r); }
    if (ws.empty()) return;
    pushUndo (undoName);
    // paste under the mouse when it is over the panel, otherwise offset from the original
    juce::Point<int> d (16, 16);
    if (hoverPos.x >= 0 && juce::Rectangle<int> (model.w, model.h).contains (hoverPos)) d = hoverPos - bb.getCentre();
    std::set<int> made;
    for (auto& w : ws) { w.id = model.nextId++; w.r.translate (d.x, d.y); model.widgets.push_back (w); made.insert (w.id); }
    sel = made; primary = ws.back().id;
    changed (true);
}

//------------------------------------------------------------------------------
// v37: templates, styles, auto anchors
juce::File PanelDesigner::templateDir() { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid/PanelTemplates"); }
juce::File PanelDesigner::styleDir()    { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid/PanelStyles"); }

static void askName (juce::Component* parent, const juce::String& title, const juce::String& prompt, std::function<void (const juce::String&)> done)
{
    auto* w = new juce::AlertWindow (title, prompt, juce::MessageBoxIconType::NoIcon, parent);
    w->addTextEditor ("name", {}, "Name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([w, done] (int r)
    {
        const auto nm = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
        if (r == 1 && nm.isNotEmpty()) done (nm);
    }), true);
}

void PanelDesigner::saveSelectionAsTemplate()
{
    if (sel.empty()) return;
    juce::XmlElement x ("SGPanelClip");
    for (auto& w : model.widgets) if (sel.count (w.id)) PanelModel::widgetToXml (w, *x.createNewChildElement ("W"));
    const auto text = x.toString();
    askName (this, "Save as template", "Name of the template (a reusable group of controls):", [text] (const juce::String& nm)
    {
        templateDir().createDirectory();
        templateDir().getChildFile (nm + ".ogtpl").replaceWithText (text);
    });
}

static void styleToXml (const PanelWidget& w, juce::XmlElement& e)
{
    e.setAttribute ("type", (int) w.type); e.setAttribute ("style", w.style);
    e.setAttribute ("colour", w.colour.toString()); e.setAttribute ("text", w.textColour.toString());
    e.setAttribute ("font", (double) w.fontSize); e.setAttribute ("value", w.showValue ? 1 : 0); e.setAttribute ("label", w.showLabel ? 1 : 0);
}
static void styleFromXml (const juce::XmlElement& e, PanelWidget& w)
{
    // the style index only means the same thing on the same widget type; colours, font and labels apply to all
    if (e.getIntAttribute ("type", -1) == (int) w.type) w.style = e.getIntAttribute ("style", w.style);
    if (e.hasAttribute ("colour")) w.colour = juce::Colour::fromString (e.getStringAttribute ("colour"));
    if (e.hasAttribute ("text")) w.textColour = juce::Colour::fromString (e.getStringAttribute ("text"));
    w.fontSize = (float) juce::jlimit (6.0, 72.0, e.getDoubleAttribute ("font", w.fontSize));
    w.showValue = e.getIntAttribute ("value", w.showValue ? 1 : 0) != 0;
    w.showLabel = e.getIntAttribute ("label", w.showLabel ? 1 : 0) != 0;
}

void PanelDesigner::copyStyle()
{
    auto* p = model.find (primary);
    if (p == nullptr) return;
    juce::XmlElement e ("SGStyle"); styleToXml (*p, e);
    styleClipboard() = e.toString();
}

void PanelDesigner::pasteStyle()
{
    auto e = juce::parseXML (styleClipboard());
    if (! e || sel.empty()) return;
    pushUndo ("Paste style");
    for (auto& w : model.widgets) if (sel.count (w.id)) styleFromXml (*e, w);
    changed (true);
}

void PanelDesigner::saveStyle()
{
    auto* p = model.find (primary);
    if (p == nullptr) return;
    juce::XmlElement e ("SGStyle"); styleToXml (*p, e);
    const auto text = e.toString();
    askName (this, "Save style", "Name of the style (colours, font, look):", [text] (const juce::String& nm)
    {
        styleDir().createDirectory();
        styleDir().getChildFile (nm + ".ogstyle").replaceWithText (text);
    });
}

void PanelDesigner::applyStyleFile (const juce::File& f)
{
    auto e = juce::parseXML (f);
    if (! e || ! e->hasTagName ("SGStyle") || sel.empty()) return;
    pushUndo ("Apply style " + f.getFileNameWithoutExtension());
    for (auto& w : model.widgets) if (sel.count (w.id)) styleFromXml (*e, w);
    changed (true);
}

void PanelDesigner::autoAnchors()
{
    // responsive layout: controls hugging the right / bottom edge follow it, centred ones stay centred,
    // wide / tall ones stretch with the window, the rest keep their distance to the top-left
    pushUndo ("Auto anchors");
    const float W = (float) model.w, H = (float) model.h;
    for (auto& w : model.widgets)
    {
        if (! sel.empty() && ! sel.count (w.id)) continue;
        const auto r = w.r.toFloat();
        auto pick = [] (float lo, float hi, float size, float span)
        {
            if (hi - lo > 0.6f * span) return 3;                                                  // stretch
            if (std::abs ((lo + hi) * 0.5f - span * 0.5f) < 0.06f * span) return 2;               // centre
            if (span - hi < 0.12f * span && lo > 0.5f * span) return 1;                           // end
            (void) size; return 0;
        };
        w.anchorX = pick (r.getX(), r.getRight(), r.getWidth(), W);
        w.anchorY = pick (r.getY(), r.getBottom(), r.getHeight(), H);
    }
    changed (true);
}

void PanelDesigner::selectAll()
{
    std::set<int> s; for (auto& w : model.widgets) s.insert (w.id);
    selectSet (s);
}

void PanelDesigner::zOrder (int how)
{
    if (sel.empty()) return;
    pushUndo();
    auto& ws = model.widgets;
    if (how == 0 || how == 1)
    {
        std::vector<PanelWidget> a, b;
        for (auto& w : ws) (sel.count (w.id) ? a : b).push_back (w);
        ws.clear();
        if (how == 0) { ws.insert (ws.end(), b.begin(), b.end()); ws.insert (ws.end(), a.begin(), a.end()); }
        else          { ws.insert (ws.end(), a.begin(), a.end()); ws.insert (ws.end(), b.begin(), b.end()); }
    }
    else if (how == 2) { for (int i = (int) ws.size() - 2; i >= 0; --i) if (sel.count (ws[(size_t) i].id) && ! sel.count (ws[(size_t) i + 1].id)) std::swap (ws[(size_t) i], ws[(size_t) i + 1]); }
    else               { for (int i = 1; i < (int) ws.size(); ++i) if (sel.count (ws[(size_t) i].id) && ! sel.count (ws[(size_t) i - 1].id)) std::swap (ws[(size_t) i], ws[(size_t) i - 1]); }
    changed (true);
}

void PanelDesigner::align (int how)
{
    if (sel.empty()) return;
    pushUndo ("Align panel controls");
    juce::Rectangle<int> bb;
    if (sel.size() == 1) bb = { 0, 0, model.w, model.h };          // single item: align within the panel
    else for (int id : sel) if (auto* w = model.find (id)) bb = bb.isEmpty() ? w->r : bb.getUnion (w->r);
    for (int id : sel)
        if (auto* w = model.find (id))
        {
            if (model.layoutLocked (*w)) continue;
            switch (how)
            {
                case 0: w->r.setX (bb.getX()); break;
                case 1: w->r.setX (bb.getCentreX() - w->r.getWidth() / 2); break;
                case 2: w->r.setX (bb.getRight() - w->r.getWidth()); break;
                case 3: w->r.setY (bb.getY()); break;
                case 4: w->r.setY (bb.getCentreY() - w->r.getHeight() / 2); break;
                case 5: w->r.setY (bb.getBottom() - w->r.getHeight()); break;
                default: break;
            }
        }
    changed (true);
}

void PanelDesigner::distribute (bool horizontal)
{
    std::vector<PanelWidget*> ws;
    for (int id : sel) if (auto* w = model.find (id)) ws.push_back (w);
    if (ws.size() < 3) return;
    pushUndo();
    std::sort (ws.begin(), ws.end(), [horizontal] (auto* a, auto* b) { return horizontal ? a->r.getX() < b->r.getX() : a->r.getY() < b->r.getY(); });
    // equal gaps between neighbours, first and last stay put
    int total = 0; for (auto* w : ws) total += horizontal ? w->r.getWidth() : w->r.getHeight();
    const int span = horizontal ? ws.back()->r.getRight() - ws.front()->r.getX() : ws.back()->r.getBottom() - ws.front()->r.getY();
    const float gap = (float) (span - total) / (float) (ws.size() - 1);
    float pos = (float) (horizontal ? ws.front()->r.getX() : ws.front()->r.getY());
    for (auto* w : ws)
    {
        if (! model.layoutLocked (*w))
        {
            if (horizontal) w->r.setX (juce::roundToInt (pos)); else w->r.setY (juce::roundToInt (pos));
        }
        pos += (float) (horizontal ? w->r.getWidth() : w->r.getHeight()) + gap;
    }
    changed (true);
}

void PanelDesigner::matchSize (bool mw, bool mh)
{
    auto* ref = model.find (primary);
    if (! ref || sel.size() < 2) return;
    pushUndo();
    const auto sz = ref->r;
    for (int id : sel) if (auto* w = model.find (id)) if (! model.layoutLocked (*w)) { if (mw) w->r.setWidth (sz.getWidth()); if (mh) w->r.setHeight (sz.getHeight()); }
    changed (true);
}

void PanelDesigner::toggleLock()
{
    if (sel.empty()) return;
    pushUndo();
    bool anyUnlocked = false;
    for (int id : sel) if (auto* w = model.find (id)) anyUnlocked |= ! w->locked;
    for (int id : sel) if (auto* w = model.find (id)) w->locked = anyUnlocked;
    changed (false);
}

void PanelDesigner::nudge (juce::Point<int> d)
{
    if (sel.empty()) return;
    pushUndo();
    for (int id : sel) if (auto* w = model.find (id)) if (! model.layoutLocked (*w)) w->r.translate (d.x, d.y);
    changed (true);
}

//------------------------------------------------------------------------------
// bindings
float PanelDesigner::getNorm (const Binding& b) const
{
    if (previewing) return 0.62f;
    if (b.kind == 4)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()); sn && b.param >= 0 && b.param < sg::ScriptNode::kMaxWatch)
                return juce::jlimit (0.0f, 1.0f, std::abs (sn->watch[b.param].load()));
            if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get()))
                return juce::jlimit (0.0f, 1.0f, std::abs (cn->watchedValue (b.param)));
        }
        return 0.0f;
    }
    if (b.kind == 1)
    {
        if (auto* p = proc.apvts.getParameter ("macro" + juce::String (b.macro + 1))) return p->getValue();
    }
    else if (b.kind == 2 || b.kind == 3)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            if (b.kind == 3) return b.param >= 0 && b.param < 8 ? juce::jlimit (0.0f, 1.0f, std::abs (n->node->outLevel[b.param].load())) : 0.0f;
            if (b.param >= 0 && b.param < n->node->numParams())
                return n->node->spec.params[(size_t) b.param].toNorm (n->node->p (b.param));
        }
    }
    return 0.0f;
}

void PanelDesigner::setNorm (const Binding& b, float v)
{
    if (b.kind == 1)
    {
        if (auto* p = proc.apvts.getParameter ("macro" + juce::String (b.macro + 1))) p->setValueNotifyingHost (v);
    }
    else if (b.kind == 2)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
            if (b.param >= 0 && b.param < n->node->numParams())
                n->node->setParam (b.param, n->node->spec.params[(size_t) b.param].fromNorm (v));
    }
}

void PanelDesigner::beginGesture (const Binding& b)
{
    if (b.kind == 1) { if (auto* p = proc.apvts.getParameter ("macro" + juce::String (b.macro + 1))) p->beginChangeGesture(); }
    else if (b.kind == 2) proc.pushUndo ("panel param");
}

void PanelDesigner::endGesture (const Binding& b)
{
    if (b.kind == 1) if (auto* p = proc.apvts.getParameter ("macro" + juce::String (b.macro + 1))) p->endChangeGesture();
}

float PanelDesigner::defaultNorm (const Binding& b) const
{
    if (b.kind == 1)
        if (auto* p = proc.apvts.getParameter ("macro" + juce::String (b.macro + 1))) return p->getDefaultValue();
    if (b.kind == 2)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
            if (b.param >= 0 && b.param < n->node->numParams())
                return n->node->spec.params[(size_t) b.param].toNorm (n->node->spec.params[(size_t) b.param].defV);
    }
    return 0.0f;
}

bool PanelDesigner::isBipolar (const Binding& b) const
{
    if (b.kind != 2) return false;
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (b.node))
        if (b.param >= 0 && b.param < n->node->numParams())
        {
            const auto& ps = n->node->spec.params[(size_t) b.param];
            return ps.minV < 0.0f && ps.maxV > 0.0f && ! ps.isChoice();
        }
    return false;
}

juce::StringArray PanelDesigner::choicesFor (const Binding& b) const
{
    if (b.kind == 2)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
            if (b.param >= 0 && b.param < n->node->numParams())
            {
                const auto& ps = n->node->spec.params[(size_t) b.param];
                juce::StringArray a;
                if (ps.isChoice()) { for (auto& c : ps.choices) a.add (c); return a; }
                if (ps.isInt && ps.maxV - ps.minV <= 32) { for (int v = (int) ps.minV; v <= (int) ps.maxV; ++v) a.add (formatParam (ps, (float) v)); return a; }
                for (int i = 0; i <= 8; ++i) a.add (formatParam (ps, ps.fromNorm ((float) i / 8.0f)));
                return a;
            }
    }
    if (b.kind == 1) return { "0%", "25%", "50%", "75%", "100%" };
    return {};
}

juce::String PanelDesigner::valueText (const Binding& b) const
{
    if (b.kind == 4)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()); sn && b.param >= 0 && b.param < sg::ScriptNode::kMaxWatch)
                return fmt (sn->watch[b.param].load(), 3);
            if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get()))
                return fmt (cn->watchedValue (b.param), 3);
        }
        return "missing";
    }
    if (b.kind == 1) return fmt (getNorm (b) * 100.0f, 0) + "%";
    if (b.kind == 2 || b.kind == 3)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            if (b.kind == 3)
            {
                const float lv = b.param >= 0 && b.param < 8 ? std::abs (n->node->outLevel[b.param].load()) : 0.0f;
                return lv < 1.0e-5f ? juce::String ("-inf") : fmt (sg::gainToDb (lv), 1) + " dB";
            }
            if (b.param >= 0 && b.param < n->node->numParams())
                return formatParam (n->node->spec.params[(size_t) b.param], n->node->p (b.param));
        }
        return "missing";
    }
    return "-";
}

std::vector<float> PanelDesigner::waveTable (const Binding& b) const
{
    if (b.kind != 5) return {};
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (b.node))
        if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()); sn && b.param >= 0 && b.param < sn->numWaveDraws())
            return sn->getWaveDraw (b.param);
    return {};
}

void PanelDesigner::setWaveTable (const Binding& b, const std::vector<float>& t)
{
    if (b.kind != 5) return;
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (b.node))
        if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()); sn && b.param >= 0 && b.param < sn->numWaveDraws())
            sn->setWaveDraw (b.param, t);
}

juce::String PanelDesigner::bindName (const Binding& b) const
{
    if (b.kind == 4 || b.kind == 5)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            if (auto* sn = dynamic_cast<sg::ScriptNode*> (n->node.get()))
            {
                const juce::String mn = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
                if (b.kind == 4 && b.param < (int) sn->watchNames.size()) return mn + " > " + juce::String (sn->watchNames[(size_t) b.param]) + " (value)";
                if (b.kind == 5 && b.param < sn->numWaveDraws()) return mn + " > " + juce::String (sn->waveDrawName (b.param)) + " (wave table)";
            }
            if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get()); cn && b.kind == 4 && b.param >= 0 && b.param < (int) cn->watchNames.size())
                return juce::String (n->label.empty() ? n->node->spec.name : n->label) + " > " + juce::String (cn->watchNames[(size_t) b.param]) + " (code value)";
        }
        return "missing module";
    }
    if (b.kind == 1) return "Macro " + juce::String (b.macro + 1);
    if (b.kind == 2 || b.kind == 3)
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (b.node))
        {
            const juce::String mn = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
            if (b.kind == 3) return b.param < (int) n->node->spec.outs.size() ? mn + " > " + juce::String (n->node->spec.outs[(size_t) b.param].name) + " (output)" : mn;
            if (b.param >= 0 && b.param < n->node->numParams())
                return mn + " > " + juce::String (n->node->spec.params[(size_t) b.param].name);
        }
        return "missing module";
    }
    return "Not bound";
}

void PanelDesigner::chooseBinding (int which)
{
    auto* pw = model.find (primary);
    if (! pw) return;
    const WType wt = pw->type;
    const bool display = wt == WType::LED || wt == WType::Meter || wt == WType::Value || wt == WType::LCD;
    juce::PopupMenu m, macros;
    m.addItem (1, "None");
    std::vector<Binding> ids;
    if (wt == WType::WaveDraw)
    {
        const juce::ScopedLock sl (proc.patchLock);
        m.addSectionHeader ("Code module wave tables (ui wavedraw)");
        for (auto& n : proc.patch.nodes)
            if (auto* sn = n.node ? dynamic_cast<sg::ScriptNode*> (n.node.get()) : nullptr)
                for (int t = 0; t < sn->numWaveDraws(); ++t)
                {
                    ids.push_back ({ 5, 0, n.id, t });
                    m.addItem (1000 + (int) ids.size() - 1, juce::String (n.label.empty() ? n.node->spec.name : n.label) + " > " + juce::String (sn->waveDrawName (t)));
                }
    }
    else if (wt == WType::ModuleView)
    {
        const juce::ScopedLock sl (proc.patchLock);
        m.addSectionHeader ("Modules with a graphical editor");
        for (auto& n : proc.patch.nodes)
            if (n.node && hasEditorView (*n.node))
            {
                ids.push_back ({ 2, 0, n.id, 0 });
                m.addItem (1000 + (int) ids.size() - 1, juce::String (n.label.empty() ? n.node->spec.name : n.label) + "  #" + juce::String (n.id));
            }
    }
    else
    {
        for (int i = 0; i < sg::kNumMacros; ++i) macros.addItem (100 + i, "Macro " + juce::String (i + 1));
        m.addSubMenu ("Host macro", macros);
        const juce::ScopedLock sl (proc.patchLock);
        for (auto& n : proc.patch.nodes)
        {
            if (! n.node) continue;
            juce::PopupMenu sub;
            for (int pi = 0; pi < n.node->numParams(); ++pi)
            {
                if (n.node->spec.params[(size_t) pi].name == "Unused") continue;
                ids.push_back ({ 2, 0, n.id, pi });
                sub.addItem (1000 + (int) ids.size() - 1, n.node->spec.params[(size_t) pi].name);
            }
            if (display)
            {
                const std::vector<std::string>* codeWatches = nullptr;
                if (auto* sn = dynamic_cast<sg::ScriptNode*> (n.node.get())) codeWatches = &sn->watchNames;
                else if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n.node.get())) codeWatches = &cn->watchNames;
                if (codeWatches && ! codeWatches->empty())
                {
                    sub.addSeparator();
                    for (int k = 0; k < (int) codeWatches->size(); ++k)
                    {
                        ids.push_back ({ 4, 0, n.id, k });
                        sub.addItem (1000 + (int) ids.size() - 1, juce::String ((*codeWatches)[(size_t) k]) + " (code value)");
                    }
                }
            }
            if (display && ! n.node->spec.outs.empty())
            {
                sub.addSeparator();
                for (int o = 0; o < (int) n.node->spec.outs.size() && o < 8; ++o)
                {
                    ids.push_back ({ 3, 0, n.id, o });
                    sub.addItem (1000 + (int) ids.size() - 1, juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92 ")) + juce::String (n.node->spec.outs[(size_t) o].name) + " level");
                }
            }
            if (sub.getNumItems() > 0) m.addSubMenu (juce::String (n.label.empty() ? n.node->spec.name : n.label) + "  #" + juce::String (n.id), sub);
        }
    }
    juce::Component::SafePointer<PanelDesigner> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, which, ids] (int r)
    {
        if (! safe || r <= 0) return;
        auto* w = safe->model.find (safe->primary);
        if (! w) return;
        safe->pushUndo();
        Binding b;
        if (r >= 1000) b = ids[(size_t) (r - 1000)];
        else if (r >= 100) { b.kind = 1; b.macro = r - 100; }
        w->b[which] = b;
        static const juce::StringArray generic { "", "Knob", "Slider", "Fader", "Switch", "Value", "Button", "LED", "Mode", "DISPLAY", "Envelope", "Mod", "XY" };
        if (which == 0 && generic.contains (w->label))
        {
            if (b.kind == 2 || b.kind == 3)
            {
                const juce::ScopedLock sl (safe->proc.patchLock);
                if (auto* n = safe->proc.patch.find (b.node))
                {
                    if (w->type == WType::ModuleView) w->label = n->label.empty() ? juce::String (n->node->spec.name) : juce::String (n->label);
                    else if (b.kind == 2) w->label = n->node->spec.params[(size_t) b.param].name;
                    else w->label = juce::String (n->node->spec.name) + " " + juce::String (n->node->spec.outs[(size_t) b.param].name);
                    w->colour = categoryColour (n->node->spec.cat);
                }
            }
            else if (b.kind == 1) w->label = "Macro " + juce::String (b.macro + 1);
        }
        safe->changed (false);
    });
}

void PanelDesigner::chooseColour (int what)
{
    juce::Colour c = model.bg;
    if (what != 2) if (auto* w = model.find (primary)) c = what == 0 ? w->colour : w->textColour;
    pushUndo();
    juce::Component::SafePointer<PanelDesigner> safe (this);
    auto pop = std::make_unique<ColourPop> (c, [safe, what] (juce::Colour nc)
    {
        if (! safe) return;
        safe->model.theme = 0;
        if (what == 2)
        {
            safe->model.bg = nc;
            if (safe->playDesignModel)
            {
                safe->playDesignModel->bg = nc;
                safe->playDesignModel->theme = 0;
            }
        }
        else for (int id : safe->sel) if (auto* w = safe->model.find (id)) (what == 0 ? w->colour : w->textColour) = nc;
        safe->changed (false);
        safe->repaint();
    });
    // open inside the plugin window (a parentless desktop call-out can end up behind the host window)
    juce::CallOutBox::launchAsynchronously (std::move (pop), getLocalArea (&props, props.getLocalBounds()).withHeight (60).translated (0, 40), this);
}

//------------------------------------------------------------------------------
// properties panel
void PanelDesigner::refreshProps()
{
    auto* w = model.find (primary);
    juce::String tabStateKey;
    if (w)
    {
        tabStateKey = w->tabNames.joinIntoString ("|");
        if (const auto* parentTabs = model.find (w->tabGroup)) tabStateKey << parentTabs->tabNames.joinIntoString ("|");
    }
    if (w)
    {
        canvas.setTitle (w->label.isNotEmpty() ? w->label : juce::String (wTypeName (w->type)));
        canvas.setDescription (juce::String (wTypeName (w->type)) + (w->b[0].kind ? ", bound to " + bindName (w->b[0]) : ", not bound"));
        canvas.setHelpText ("Arrow keys move the selection. Shift plus arrow moves by one grid step. Delete removes it. Use the panel inspector to edit properties.");
    }
    else
    {
        canvas.setTitle ("Panel design canvas");
        canvas.setDescription (model.title + ", " + juce::String ((int) model.widgets.size()) + " components");
        canvas.setHelpText ("Focus the canvas, then use the context menu action to add a control. Press F to fit the panel.");
    }
    canvas.invalidateAccessibilityHandler();
    const juce::String key = ! editMode ? juce::String ("play")
                           : w ? "w" + juce::String (w->id) + ":" + juce::String ((int) w->type) + ":" + juce::String ((int) sel.size()) + ":" + juce::String (w->b[0].kind) + ":" + juce::String (w->b[1].kind)
                                 + ":" + juce::String (w->style) + ":" + juce::String (model.pages.size()) + ":tg" + juce::String (w->tabGroup) + ":ti" + juce::String (w->tabIndex) + ":tabs" + tabStateKey
                               : "panel:" + juce::String (model.pages.size());
    if (key == propsKey) { props.refreshAll(); return; }
    propsKey = key;
    props.clear();
    if (! editMode) return;
    juce::Component::SafePointer<PanelDesigner> safe (this);
    auto forSel = [safe] (std::function<void (PanelWidget&)> f, bool structural = false)
    {
        if (! safe) return;
        safe->pushUndo();
        for (int id : safe->sel) if (auto* x = safe->model.find (id)) f (*x);
        safe->changed (structural);
    };
    auto prim = [safe]() -> PanelWidget* { return safe ? safe->model.find (safe->primary) : nullptr; };
    if (w)
    {
        propTitle.setText (sel.size() > 1 ? juce::String ((int) sel.size()) + " components" : juce::String (wTypeName (w->type)), juce::dontSendNotification);
        juce::Array<juce::PropertyComponent*> comp, layout, bind, look;
        comp.add (new PText ("Label", [prim] { auto* x = prim(); return x ? x->label : juce::String(); },
                             [forSel] (const juce::String& s) { forSel ([s] (PanelWidget& x) { x.label = s; }); }));
        comp.add (new PText ("Tooltip", [prim] { auto* x = prim(); return x ? x->tooltip : juce::String(); },
                             [forSel] (const juce::String& s) { forSel ([s] (PanelWidget& x) { x.tooltip = s; }); }));
        if (wTypeNumStyles (w->type) > 1)
        {
            juce::StringArray st; for (int i = 0; i < wTypeNumStyles (w->type); ++i) st.add (wTypeStyleName (w->type, i));
            comp.add (new PChoice ("Style", st, [prim] { auto* x = prim(); return x ? x->style : 0; },
                                   [forSel] (int i) { forSel ([i] (PanelWidget& x) { x.style = i; }); }));
        }
        if (w->type == WType::PageTabs)
            comp.add (new PText ("Tab labels (separate with |)", [prim] { auto* x = prim(); return x ? x->tabNames.joinIntoString (" | ") : juce::String(); },
                                 [safe, prim] (const juce::String& text)
                                 {
                                     auto* tabs = prim(); if (! tabs || ! safe) return;
                                     juce::StringArray names; names.addTokens (text, "|", ""); names.removeEmptyStrings();
                                     for (auto& name : names) name = name.trim();
                                     names.removeEmptyStrings();
                                     if (names.isEmpty()) names.add ("Tab 1");
                                     safe->pushUndo ("Rename tabs"); tabs->tabNames = names;
                                     tabs->tabIndex = juce::jlimit (0, names.size() - 1, tabs->tabIndex);
                                     for (auto& child : safe->model.widgets) if (child.tabGroup == tabs->id) child.tabIndex = juce::jlimit (0, names.size() - 1, child.tabIndex);
                                     safe->changed (true);
                                 }));
        comp.add (new PBool ("Locked", [prim] { auto* x = prim(); return x && x->locked; }, [forSel] (bool b) { forSel ([b] (PanelWidget& x) { x.locked = b; }); }));
        const juce::StringArray horizontalAnchors { "Left", "Right", "Centre", "Stretch" };
        const juce::StringArray verticalAnchors { "Top", "Bottom", "Centre", "Stretch" };
        comp.add (new PChoice ("Horizontal anchor", horizontalAnchors, [prim] { auto* x = prim(); return x ? x->anchorX : 0; },
                               [forSel] (int i) { forSel ([i] (PanelWidget& x) { x.anchorX = juce::jlimit (0, 3, i); }); }));
        comp.add (new PChoice ("Vertical anchor", verticalAnchors, [prim] { auto* x = prim(); return x ? x->anchorY : 0; },
                               [forSel] (int i) { forSel ([i] (PanelWidget& x) { x.anchorY = juce::jlimit (0, 3, i); }); }));
        if (! model.pages.isEmpty())
        {
            juce::StringArray pg { "All pages" };
            pg.addArray (model.pages);
            comp.add (new PChoice ("Page", pg, [prim] { auto* x = prim(); return x ? x->page : 0; },
                                   [forSel] (int i) { forSel ([i] (PanelWidget& x) { x.page = i; }, true); }));
        }
        juce::StringArray tabGroupNames { "None" };
        std::vector<int> tabGroupIds { 0 };
        int selectedTabGroupIndex = 0;
        for (const auto& candidate : model.widgets)
            if (candidate.type == WType::PageTabs && ! candidate.tabNames.isEmpty() && candidate.id != w->id)
            {
                tabGroupIds.push_back (candidate.id);
                tabGroupNames.add (candidate.label.isNotEmpty() ? candidate.label : "Tabs #" + juce::String (candidate.id));
                if (candidate.id == w->tabGroup) selectedTabGroupIndex = tabGroupNames.size() - 1;
            }
        comp.add (new PChoice ("Show on tab set", tabGroupNames, [selectedTabGroupIndex] { return selectedTabGroupIndex; },
                               [safe, forSel, tabGroupIds] (int i)
                               {
                                   if (! safe || i < 0 || i >= (int) tabGroupIds.size()) return;
                                   forSel ([group = tabGroupIds[(size_t) i]] (PanelWidget& x) { x.tabGroup = group; x.tabIndex = 0; }, true);
                               }));
        if (w->tabGroup > 0)
            if (const auto* tabs = model.find (w->tabGroup); tabs && tabs->type == WType::PageTabs && ! tabs->tabNames.isEmpty())
            {
                juce::StringArray childTabs = tabs->tabNames;
                comp.add (new PChoice ("Tab", childTabs, [prim] { auto* x = prim(); return x ? x->tabIndex : 0; },
                                       [forSel, maxTab = childTabs.size() - 1] (int i) { forSel ([i, maxTab] (PanelWidget& x) { x.tabIndex = juce::jlimit (0, maxTab, i); }, true); }));
            }
        if (w->type == WType::Pad)
            comp.add (new PSlider ("Note", 0, 127, 1, [prim] { auto* x = prim(); return x ? (double) x->note : 36.0; },
                                   [safe, prim] (double v) { if (auto* x = prim()) { x->note = (int) v; safe->changed (false); } }));
        if (w->type == WType::Snapshot)
            comp.add (new PSlider ("Glide (ms)", 0, 5000, 10, [prim] { auto* x = prim(); return x ? (double) x->glideMs : 250.0; },
                                   [safe, prim] (double v) { if (auto* x = prim()) { x->glideMs = (int) v; safe->changed (false); } }));
        if (w->type == WType::Image || (w->type == WType::Knob && w->style == 4))
        {
            comp.add (new PButton ("Image", [prim] { auto* x = prim(); return x && x->imageData.isNotEmpty() ? juce::String ("Replace image...") : juce::String ("Load image..."); },
                                   [safe] { if (safe) safe->chooseImage(); }));
            if (w->type == WType::Knob)
                comp.add (new PSlider ("Frames (0 = square)", 0, 256, 1, [prim] { auto* x = prim(); return x ? (double) x->frames : 0.0; },
                                       [safe, prim] (double v) { if (auto* x = prim()) { x->frames = (int) v; safe->changed (false); } }));
        }
        auto geo = [&layout, prim, safe] (const char* name, int which)
        {
            layout.add (new PText (name, [prim, which] { auto* x = prim(); if (! x) return juce::String();
                                                          return juce::String (which == 0 ? x->r.getX() : which == 1 ? x->r.getY() : which == 2 ? x->r.getWidth() : x->r.getHeight()); },
                                   [prim, safe, which] (const juce::String& s)
                                   {
                                       auto* x = prim(); if (! x || ! safe) return;
                                       safe->pushUndo();
                                       const int v = s.getIntValue();
                                       if (which == 0) x->r.setX (v); else if (which == 1) x->r.setY (v);
                                       else if (which == 2) x->r.setWidth (std::max (8, v)); else x->r.setHeight (std::max (6, v));
                                       safe->changed (true);
                                   }));
        };
        geo ("X", 0); geo ("Y", 1); geo ("Width", 2); geo ("Height", 3);
        auto dimensionLimit = [&layout, prim, safe] (const juce::String& label, bool horizontal, bool minimum)
        {
            const int hardMax = horizontal ? 2400 : 1600, hardMin = horizontal ? 8 : 6;
            layout.add (new PSlider (label, hardMin, hardMax, 1,
                [prim, horizontal, minimum] { auto* x = prim(); return x ? (double) (minimum ? (horizontal ? x->minWidth : x->minHeight) : (horizontal ? x->maxWidth : x->maxHeight)) : 0.0; },
                [prim, safe, horizontal, minimum, hardMin, hardMax] (double v)
                {
                    auto* x = prim(); if (! x || ! safe) return;
                    const int n = juce::jlimit (hardMin, hardMax, (int) v);
                    if (horizontal)
                    {
                        if (minimum) x->minWidth = juce::jmin (n, x->maxWidth); else x->maxWidth = juce::jmax (n, x->minWidth);
                        x->r.setWidth (juce::jlimit (x->minWidth, x->maxWidth, x->r.getWidth()));
                    }
                    else
                    {
                        if (minimum) x->minHeight = juce::jmin (n, x->maxHeight); else x->maxHeight = juce::jmax (n, x->minHeight);
                        x->r.setHeight (juce::jlimit (x->minHeight, x->maxHeight, x->r.getHeight()));
                    }
                    safe->changed (true);
                }, [safe] { if (safe) safe->pushUndo(); }));
        };
        dimensionLimit ("Minimum width", true, true); dimensionLimit ("Maximum width", true, false);
        dimensionLimit ("Minimum height", false, true); dimensionLimit ("Maximum height", false, false);
        if (needsBinding (w->type))
        {
            const bool xy = w->type == WType::XYPad;
            bind.add (new PButton (xy ? "X axis" : (w->type == WType::ModuleView ? "Module" : "Bound to"),
                                   [safe]
                                   {
                                       auto* x = safe ? safe->model.find (safe->primary) : nullptr;
                                       if (! x) return juce::String();
                                       if (x->type == WType::ModuleView && x->b[0].kind == 2) return safe->bindName (x->b[0]).upToFirstOccurrenceOf (" > ", false, false);
                                       return safe->bindName (x->b[0]);
                                   },
                                   [safe] { if (safe) safe->chooseBinding (0); }));
            if (xy) bind.add (new PButton ("Y axis", [safe] { auto* x = safe ? safe->model.find (safe->primary) : nullptr; return x ? safe->bindName (x->b[1]) : juce::String(); },
                                           [safe] { if (safe) safe->chooseBinding (1); }));
        }
        // Map the control's travel onto the target range with curve, inversion and steps.
        auto rangeRows = [&bind, safe, prim] (int link, const juce::String& pre)
        {
            auto setB = [safe, prim, link] (std::function<void (Binding&)> f) { if (auto* x = prim()) { f (x->b[link]); safe->changed (false); } };
            auto begin = [safe] { if (safe) safe->pushUndo(); };
            bind.add (new PSlider (pre + "Min %", 0, 100, 1, [prim, link] { auto* x = prim(); return x ? (double) x->b[link].lo * 100.0 : 0.0; },
                                   [setB] (double v) { setB ([v] (Binding& b) { b.lo = (float) v * 0.01f; }); }, begin));
            bind.add (new PSlider (pre + "Max %", 0, 100, 1, [prim, link] { auto* x = prim(); return x ? (double) x->b[link].hi * 100.0 : 100.0; },
                                   [setB] (double v) { setB ([v] (Binding& b) { b.hi = (float) v * 0.01f; }); }, begin));
            bind.add (new PSlider (pre + "Curve", -1, 1, 0.01, [prim, link] { auto* x = prim(); return x ? (double) x->b[link].curve : 0.0; },
                                   [setB] (double v) { setB ([v] (Binding& b) { b.curve = (float) v; }); }, begin));
            bind.add (new PSlider (pre + "Steps (0 = smooth)", 0, 64, 1, [prim, link] { auto* x = prim(); return x ? (double) x->b[link].steps : 0.0; },
                                   [setB] (double v) { setB ([v] (Binding& b) { b.steps = (int) v; }); }, begin));
            bind.add (new PBool (pre + "Invert", [prim, link] { auto* x = prim(); return x && x->b[link].inv; },
                                 [setB] (bool v) { setB ([v] (Binding& b) { b.inv = v; }); }));
        };
        if (isControl (w->type) && w->type != WType::Dropdown && (w->b[0].kind == 1 || w->b[0].kind == 2)) rangeRows (0, w->type == WType::XYPad ? "X " : "");
        if (w->type == WType::XYPad && (w->b[1].kind == 1 || w->b[1].kind == 2)) rangeRows (1, "Y ");
        if (isControl (w->type) && (w->b[0].kind == 1 || w->b[0].kind == 2))
            bind.add (new BindingCurveProperty ("Mapping curve", [prim] { auto* x = prim(); return x ? x->b[0] : Binding(); }));
        if (w->type == WType::XYPad && (w->b[1].kind == 1 || w->b[1].kind == 2))
            bind.add (new BindingCurveProperty ("Y mapping curve", [prim] { auto* x = prim(); return x ? x->b[1] : Binding(); }));
        if (singleValue (w->type))
        {
            bind.add (new PButton ("Link 2", [safe] { auto* x = safe ? safe->model.find (safe->primary) : nullptr; return x && x->b[1].kind ? safe->bindName (x->b[1]) : juce::String ("(second target - optional)"); },
                                   [safe] { if (safe) safe->chooseBinding (1); }));
            if (w->b[1].kind == 1 || w->b[1].kind == 2) rangeRows (1, "Link 2 ");
        }
        if (w->type == WType::Meter)
            bind.add (new PButton ("Source", [safe] { auto* x = safe ? safe->model.find (safe->primary) : nullptr; return x && x->b[0].kind == 3 ? safe->bindName (x->b[0]) : juce::String ("Master output"); },
                                   [safe] { if (safe) safe->chooseBinding (0); }));
        auto swatchFor = [safe] (int what)
        {
            return new PSwatches (what == 0 ? "Colour" : "Text colour",
                [safe, what] { auto* w = safe ? safe->model.find (safe->primary) : nullptr; return w ? (what == 0 ? w->colour : w->textColour) : juce::Colour(); },
                [safe, what] (juce::Colour c)
                {
                    if (! safe) return;
                    safe->pushUndo();
                    safe->model.theme = 0;
                    for (int id : safe->sel) if (auto* w = safe->model.find (id)) (what == 0 ? w->colour : w->textColour) = c;
                    safe->changed (false);
                },
                [safe, what] { if (safe) safe->chooseColour (what); });
        };
        look.add (swatchFor (0));
        look.add (swatchFor (1));
        // Keep the panel's own backdrop available while a widget is selected too.
        // Otherwise users have to know to deselect everything before they can find it.
        look.add (new PButton ("Panel background", [safe]
                               {
                                   if (! safe) return juce::String();
                                   return safe->model.bg.toDisplayString (false);
                               }, [safe] { if (safe) safe->chooseColour (2); }));
        look.add (new PSlider (w->type == WType::Rect ? "Corner radius" : "Font size", 6, 72, 1, [prim] { auto* x = prim(); return x ? (double) x->fontSize : 12.0; },
                               [forSel] (double v) { forSel ([v] (PanelWidget& x) { x.fontSize = (float) v; }); }));
        look.add (new PBool ("Show label", [prim] { auto* x = prim(); return x && x->showLabel; }, [forSel] (bool b) { forSel ([b] (PanelWidget& x) { x.showLabel = b; }); }));
        look.add (new PBool ("Show value", [prim] { auto* x = prim(); return x && x->showValue; }, [forSel] (bool b) { forSel ([b] (PanelWidget& x) { x.showValue = b; }); }));
        props.addSection ("Component", comp);
        if (! bind.isEmpty()) props.addSection ("Binding", bind);
        props.addSection ("Layout", layout);
        props.addSection ("Appearance", look);
    }
    else
    {
        propTitle.setText ("Panel", juce::dontSendNotification);
        juce::Array<juce::PropertyComponent*> pa, ed;
        pa.add (new PText ("Title", [safe] { return safe ? safe->model.title : juce::String(); },
                           [safe] (const juce::String& s) { if (safe) { safe->model.title = s; safe->changed (false); } }));
        pa.add (new PSlider ("Width", 320, 2400, 8, [safe] { return safe ? (double) safe->model.w : 0.0; },
                             [safe] (double v) { if (safe) safe->setPanelSize ((int) v, safe->model.h, false); }, [safe] { if (safe) safe->pushUndo ("Resize panel"); }));
        pa.add (new PSlider ("Height", 200, 1600, 8, [safe] { return safe ? (double) safe->model.h : 0.0; },
                             [safe] (double v) { if (safe) safe->setPanelSize (safe->model.w, (int) v, false); }, [safe] { if (safe) safe->pushUndo ("Resize panel"); }));
        juce::StringArray themes { "Custom", "Open Grid Dark", "Light", "High contrast", "Warm" };
        pa.add (new PChoice ("Shared style", themes, [safe] { return safe ? safe->model.theme : 0; },
                             [safe] (int i) { if (safe) safe->applyTheme (i); }));
        pa.add (new PButton ("Background", [] { return juce::String ("Pick colour..."); }, [safe] { if (safe) safe->chooseColour (2); }));
        ed.add (new PSlider ("Grid size", 2, 48, 1, [safe] { return safe ? (double) safe->model.grid : 8.0; },
                             [safe] (double v) { if (safe) { safe->model.grid = (int) v; safe->changed (false); } }));
        ed.add (new PBool ("Snap to grid", [safe] { return safe && safe->snapGrid; }, [safe] (bool b) { if (safe) { safe->snapGrid = b; safe->snapBtn.setToggleState (b, juce::dontSendNotification); } }));
        ed.add (new PBool ("Smart guides", [safe] { return safe && safe->smartGuides; }, [safe] (bool b) { if (safe) { safe->smartGuides = b; safe->guideBtn.setToggleState (b, juce::dontSendNotification); } }));
        ed.add (new PBool ("Show grid", [safe] { return safe && safe->showGrid; }, [safe] (bool b) { if (safe) { safe->showGrid = b; safe->gridBtn.setToggleState (b, juce::dontSendNotification); safe->canvas.repaint(); } }));
        ed.add (new PSlider ("Inspector scale", 0.75, 1.5, 0.05, [safe] { return safe ? (double) safe->propertyScale : 1.0; },
                             [safe] (double v) { if (safe) { safe->propertyScale = (float) v; safe->resized(); } }));
        props.addSection ("Panel", pa);
        props.addSection ("Editor", ed);
    }
}

//------------------------------------------------------------------------------
void PanelDesigner::startLayout()
{
    PanelModel starter;
    {
        const juce::ScopedLock lock (proc.patchLock);
        starter.title = juce::String (proc.patch.name);
        if (proc.patch.settings.gridMode != sg::GridMode::AudioFX)
        {
            PanelWidget keys;
            keys.id = starter.nextId++;
            keys.type = WType::Keyboard;
            keys.r = { 16, starter.h - 120, starter.w - 32, 104 };
            keys.showLabel = false;
            starter.widgets.push_back (std::move (keys));
        }
    }
    setEditMode (true);
    model = std::move (starter);
    sel.clear();
    primary = -1;
    showLeftTab (1);
    changed (true);
}

void PanelDesigner::openUiLabLibrary()
{
    auto dir = templateDir().getChildFile ("UI Lab");
    dir.createDirectory();
    dir.startAsProcess();
}

void PanelDesigner::runUiLab (bool scratch, bool continuous)
{
    if (uiLabBusy) return;
    PanelModel candidate = scratch ? PanelModel{} : model;
    if (scratch)
    {
        const juce::ScopedLock lock (proc.patchLock);
        candidate.title = juce::String (proc.patch.name);
        for (const auto& n : proc.patch.nodes) if (n.node)
            for (int p = 0; p < n.node->numParams(); ++p)
            {
                const auto& spec = n.node->spec.params[(size_t)p];
                if (!modulecontrols::visible(proc.patch, n, p) || (spec.isChoice() && ! graphs::showAutomaticChoice (n.node->spec, p, modulecontrols::fmConnected(proc.patch, n)))) continue;
                PanelWidget w; w.id = candidate.nextId++; w.label = juce::String (n.node->spec.name) + " / " + juce::String (spec.name);
                w.type = spec.isChoice() ? WType::Dropdown : WType::Knob;
                w.b[0] = {2, 0, n.id, p}; candidate.widgets.push_back (w);
            }
    }
    const int count = (int)candidate.widgets.size();
    if (count == 0 || count > 256) { juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::WarningIcon, "UI Lab", "Requires 1–256 widgets. Existing panel unchanged."); return; }
    // Existing complex layouts are not flattened: preserve groups, tabs and locked widgets.
    if (!scratch) for (const auto& w : candidate.widgets)
        if (w.imageData.isNotEmpty() || w.type == WType::Image || w.locked || w.tabGroup != 0 || w.type == WType::Group || w.type == WType::PageTabs)
        { juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::WarningIcon, "UI Lab", "Grouped, tabbed, image-based or locked layouts are not evolved in V3."); return; }
    const auto seed = (unsigned)juce::Time::getMillisecondCounter();
    if (uiLabWorker.joinable()) uiLabWorker.join();
    uiLabStop.store(false); uiLabBusy = true;
    const auto baseline = model.toXml()->toString();
    uiLabWorker = std::thread ([this, candidate = std::move(candidate), count, seed, baseline, continuous, safe = juce::Component::SafePointer<PanelDesigner>(this)] () mutable {
        auto research = sg::uilab::research(count, seed, continuous ? -1 : 1024, &uiLabStop);
        juce::MessageManager::callAsync ([safe, candidate = std::move(candidate), count, seed, baseline, research] () mutable {
            if (!safe) return;
            safe->uiLabBusy = false;
            if (research.score < 0 || safe->model.toXml()->toString() != baseline) return;
            { const juce::ScopedLock lock(safe->proc.patchLock);
              for (const auto& w : candidate.widgets) for (const auto& binding : w.b) if (binding.kind == 2) {
                bool found = false; for (const auto& n : safe->proc.patch.nodes) if (n.id == binding.node && n.node && binding.param >= 0 && binding.param < n.node->numParams()) found = true;
                if (!found) return;
              }
            }
            safe->applyUiLabResult(std::move(candidate), count, seed, research.genome.style, research.genome.columns, research.genome.gap, research.genome.height, research.tested, research.genome.palette);
        });
    });
}

void PanelDesigner::applyUiLabResult(PanelModel candidate, int count, unsigned seed, int style, int columns, int gap, int height, int tested, int palette)
{
    sg::uilab::Genome genome {columns,gap,height,style,palette};
    if (!sg::uilab::guardian(genome)) return;
    const auto colours = sg::uilab::palettes[(size_t)palette];
    candidate.bg = juce::Colour(colours.bg);
    auto result = sg::uilab::layout (genome, count, 960, 560);
    if (!sg::uilab::valid (result, 960, 560, count)) return;
    candidate.w = 960; candidate.h = 560; candidate.pages.clear(); candidate.currentPage = 0;
    for (int p=0; p<result.pages; ++p) candidate.pages.add ("Design " + juce::String(p+1));
    for (int i=0; i<count; ++i)
    {
        auto& w = candidate.widgets[(size_t)i]; const auto r = result.cells[(size_t)i];
        w.colour = juce::Colour(colours.accent); w.textColour = juce::Colour(colours.text);
        w.fontSize = 14.0f;
        w.r = {r.x,r.y,r.w,r.h}; w.page = r.page; w.anchorX = w.anchorY = 0;
        if (w.type == WType::Knob) w.style = genome.style % juce::jmax(1,wTypeNumStyles(w.type));
    }
    auto dir = templateDir().getChildFile ("UI Lab"); dir.createDirectory();
    auto file = dir.getNonexistentChildFile ("Discovery-" + juce::String(seed), ".xml");
    if (!file.replaceWithText (candidate.toXml()->toString())) { juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::WarningIcon,"UI Lab","Could not save discovery; panel unchanged."); return; }
    pushUndo ("UI Lab discovery"); model = std::move(candidate); sel.clear(); primary = -1; fit = true; refreshPageBox(); changed(true);
    juce::AlertWindow::showMessageBoxAsync (juce::AlertWindow::InfoIcon,"UI Lab", juce::String(tested) + " search trials; geometry validated. Saved " + file.getFileName() + " | score " + juce::String(result.score,2));
}

void PanelDesigner::autoBuild()
{
    PanelModel m;
    {
        const juce::ScopedLock sl (proc.patchLock);
        m.title = juce::String (proc.patch.name);
        const auto wanted = [] (sg::Category c)
        {
            return c == sg::Category::Osc || c == sg::Category::Spectral || c == sg::Category::Granular || c == sg::Category::Filter
                || c == sg::Category::Envelope || c == sg::Category::FX || c == sg::Category::Shaper || c == sg::Category::LFO;
        };
        const auto& rep = proc.getReport();
        std::vector<const sg::PatchNode*> mods;
        for (auto& n : proc.patch.nodes)
            if (n.node && wanted (n.node->spec.cat) && (! rep.live.count (n.id) || rep.live.at (n.id))) mods.push_back (&n);
        std::stable_sort (mods.begin(), mods.end(), [] (auto* a, auto* b) { return a->x < b->x || (a->x == b->x && a->y < b->y); });
        const int cols = 4, gw = 232, pad = 16, top = 64;
        int colY[cols] = { top, top, top, top };
        const sg::PatchNode* filterNode = nullptr;
        for (auto* n : mods)
        {
            const auto& sp = n->node->spec;
            const auto& fd = graphs::faceFor (sp);
            std::vector<int> knobs, chs;
            if (fd.defined) { knobs = fd.knobs; chs = fd.choices; }
            else
                for (int pi = 0; pi < (int) sp.params.size(); ++pi)
                {
                    const auto& pp = sp.params[(size_t) pi];
                    if (!modulecontrols::visible(proc.patch, *n, pi) || pp.name == "Tune" || pp.name == "Fine" || (pp.name.rfind ("FM ", 0) == 0 && !modulecontrols::isExternalFmControl(sp, pi))) continue;
                    if (pp.isChoice()) { if (chs.size() < 2 && graphs::showAutomaticChoice (sp, pi, modulecontrols::fmConnected(proc.patch, *n))) chs.push_back (pi); }
                    else if (knobs.size() < 4) knobs.push_back (pi);
                }
            knobs.erase(std::remove_if(knobs.begin(), knobs.end(), [&] (int i) { return !modulecontrols::visible(proc.patch, *n, i); }), knobs.end());
            if (knobs.size() > 4) knobs.resize (4);
            chs.erase (std::remove_if (chs.begin(), chs.end(), [&] (int i) { return ! graphs::showAutomaticChoice (sp, i, modulecontrols::fmConnected(proc.patch, *n)); }), chs.end());
            if (chs.size() > 2) chs.resize (2);
            if (modulecontrols::fmConnected(proc.patch, *n))
                for (int i=0; i<(int)sp.params.size(); ++i)
                    if (modulecontrols::isExternalFmControl(sp,i))
                    {
                        auto& target = sp.params[(size_t)i].isChoice() ? chs : knobs;
                        if (std::find(target.begin(),target.end(),i) == target.end())
                        {
                            target.push_back(i);
                        }
                    }
            const auto& gd = graphs::graphFor(sp);
            const bool graph = gd.kind != graphs::Kind::None || graphs::hasSecondaryDisplay(sp.editor,gd.kind)
                || codeview::displayHeight(*n->node)>0 || (n->node->fxAudio && (sp.editor.empty() || sp.editor == "juce_dsp"));
            const int choiceCols = 2, knobCols = 4;
            const int choiceRows = ((int)chs.size()+choiceCols-1)/choiceCols;
            const int knobRows = ((int)knobs.size()+knobCols-1)/knobCols;
            const int gh = 30 + (graph ? 100 : 0) + choiceRows*50 + knobRows*80 + 6;
            int c = 0; for (int i = 1; i < cols; ++i) if (colY[i] < colY[c]) c = i;
            const int gx = pad + c * (gw + pad), gy = colY[c];
            colY[c] += gh + pad;
            const auto colr = categoryColour (sp.cat);
            const juce::String name = n->label.empty() ? juce::String (sp.name) : juce::String (n->label);
            PanelWidget g; g.id = m.nextId++; g.type = WType::Group; g.r = { gx, gy, gw, gh }; g.label = name; g.colour = colr;
            g.moduleCardNode = n->id;
            m.widgets.push_back (g);
            int y = gy + 28;
            if (graph)
            {
                PanelWidget v; v.id = m.nextId++; v.type = WType::ModuleView; v.r = { gx + 8, y, gw - 16, 96 }; v.colour = colr; v.showLabel = false;
                v.label = name; v.b[0] = { 2, 0, n->id, 0 };
                m.widgets.push_back (v);
                y += 100;
            }
            for (size_t k = 0; k < chs.size(); ++k)
            {
                const int row = (int)k/choiceCols, col = (int)k%choiceCols;
                const int count = std::min(choiceCols, (int)chs.size()-row*choiceCols);
                const int cw = (gw-16)/count;
                PanelWidget d; d.id = m.nextId++; d.type = WType::Dropdown; d.r = { gx + 8 + col*cw, y + row*50, cw - 6, 44 };
                d.label = sp.params[(size_t) chs[k]].name; d.colour = colr; d.fontSize = 10.5f; d.b[0] = { 2, 0, n->id, chs[k] };
                m.widgets.push_back (d);
            }
            y += choiceRows*50;
            for (size_t k = 0; k < knobs.size(); ++k)
            {
                const int kw = (gw - 16) / knobCols;
                const int row = (int)k/knobCols, col = (int)k%knobCols;
                const int count = std::min(knobCols, (int)knobs.size()-row*knobCols);
                PanelWidget kn; kn.id = m.nextId++; kn.type = WType::Knob;
                kn.r = { gx + 8 + col*kw + ((knobCols-count)*kw)/2, y + row*80, kw, 78 };
                kn.label = sp.params[(size_t) knobs[k]].name; kn.colour = colr; kn.fontSize = 10.5f;
                kn.b[0] = { 2, 0, n->id, knobs[k] };
                m.widgets.push_back (kn);
            }
            if (sp.cat == sg::Category::Filter && filterNode == nullptr) filterNode = n;
        }
        m.w = pad + cols * (gw + pad);
        int yBottom = top; for (int y : colY) yBottom = std::max (yBottom, y);
        // performance strip: XY (filter cutoff / resonance), scope, spectrum, meter
        PanelWidget xy; xy.id = m.nextId++; xy.type = WType::XYPad; xy.r = { pad, yBottom, 200, 156 }; xy.label = "Perform"; xy.colour = juce::Colour (kPalette[4]);
        if (filterNode)
        {
            xy.label = "Filter";
            for (int pi = 0; pi < filterNode->node->numParams(); ++pi)
            {
                const auto& nm = filterNode->node->spec.params[(size_t) pi].name;
                if (nm == "Cutoff" || nm == "Freq" || nm == "Tune") { if (xy.b[0].kind == 0) xy.b[0] = { 2, 0, filterNode->id, pi }; }
                if (nm == "Resonance" || nm == "Res" || nm == "Rez Amount" || nm == "Feedback") { if (xy.b[1].kind == 0) xy.b[1] = { 2, 0, filterNode->id, pi }; }
            }
        }
        else { xy.b[0].kind = 1; xy.b[0].macro = 0; xy.b[1].kind = 1; xy.b[1].macro = 1; }
        m.widgets.push_back (xy);
        const int rest = m.w - 2 * pad - 216 - 30;
        PanelWidget sc; sc.id = m.nextId++; sc.type = WType::Scope; sc.r = { pad + 216, yBottom, rest / 2 - 8, 156 }; sc.label = "OUTPUT"; sc.fontSize = 11.0f;
        m.widgets.push_back (sc);
        PanelWidget sp2; sp2.id = m.nextId++; sp2.type = WType::Spectrum; sp2.r = { pad + 216 + rest / 2, yBottom, rest / 2, 156 }; sp2.label = "SPECTRUM"; sp2.fontSize = 11.0f;
        sp2.colour = juce::Colour (kPalette[2]);
        m.widgets.push_back (sp2);
        PanelWidget mt; mt.id = m.nextId++; mt.type = WType::Meter; mt.style = 1; mt.r = { m.w - pad - 16, yBottom, 16, 156 }; mt.showLabel = false;
        m.widgets.push_back (mt);
        PanelWidget ti; ti.id = m.nextId++; ti.type = WType::Label; ti.r = { pad, 14, 520, 36 }; ti.label = m.title.toUpperCase(); ti.fontSize = 24.0f;
        m.widgets.push_back (ti);
        // instruments (and note effects) get the keybed with wheels, MONO, GLIDE and voices; audio effects need no keys
        if (proc.patch.settings.gridMode != sg::GridMode::AudioFX)
        {
            PanelWidget kb; kb.id = m.nextId++; kb.type = WType::Keyboard; kb.r = { pad, yBottom + 172, m.w - 2 * pad, 104 }; kb.showLabel = false;
            m.widgets.push_back (kb);
            m.h = yBottom + 172 + 104 + pad;
        }
        else m.h = yBottom + 172 + pad;
    }
    model = m;
    if (! editMode) { playDesignModel = std::make_unique<PanelModel> (model); playViewportW = playViewportH = -1; }
    sel.clear(); primary = -1;
    fit = true;
    changed (true);
}

//------------------------------------------------------------------------------
// The keybed always fills its widget exactly: pick a whole number of octaves for the
// width (white keys ~16-30 px), end on a C and size the keys so no blank space remains.
void PanelDesigner::fitKeyboard (juce::MidiKeyboardComponent& k, juce::Rectangle<int> r)
{
    k.setBounds (r);
    const int w = juce::jmax (40, r.getWidth());
    const int octaves = juce::jlimit (1, 8, (int) std::lround ((double) w / (7.0 * 22.0)));
    const int lo = juce::jlimit (0, 120 - 12 * octaves, 60 - 12 * (octaves / 2));   // centred around C4
    const int hi = lo + 12 * octaves;                       // ends on a C -> 7 * octaves + 1 white keys
    k.setAvailableRange (lo, hi);
    k.setLowestVisibleKey (lo);
    k.setKeyWidth ((float) w / (float) (7 * octaves + 1));
    k.setBlackNoteLengthProportion (0.62f);
}

void PanelDesigner::syncKeyboards()
{
    std::vector<int> ids;
    for (auto& w : model.widgets) if (w.type == WType::Keyboard) ids.push_back (w.id);
    if (ids != keyboardIds)
    {
        keyboards.clear();
        keySides.clear();
        keyboardIds = ids;
        for (size_t i = 0; i < ids.size(); ++i)
        {
            auto* k = static_cast<PanelKeyboard*> (keyboards.add (new PanelKeyboard (proc.keyboardState)));
            k->setOctaveForMiddleC (4);          // C4 = 60, same naming as the piano roll
            k->setScrollButtonsVisible (false);
            k->setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, col::accent.withAlpha (0.7f));
            k->setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, col::accent.withAlpha (0.25f));
            k->setColour (juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour (0xffe9ecf1));
            k->setColour (juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour (0xff1a1d22));
            k->setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, juce::Colour (0xff9aa3ad));
            k->setColour (juce::MidiKeyboardComponent::shadowColourId, juce::Colours::black.withAlpha (0.3f));
            k->hitsBadge = [this, id = ids[i]] (juce::Point<float> pt)
            {
                if (! editMode) return false;
                const auto* key = model.find (id);
                return key && canvas.lockBadgeVisible (*key) && canvas.lockBadge (*key).contains (pt);
            };
            canvas.addAndMakeVisible (k);
            // the keybed side strip: pitch bend, mod wheel, voices
            auto* side = keySides.add (new KeybedSide (proc));
            side->setInterceptsMouseClicks (! editMode, ! editMode);
            side->onSetVoices = [this] (int v)
            {
                proc.pushUndo ("polyphony");
                { const juce::ScopedLock sl (proc.patchLock); proc.patch.settings.voices = juce::jlimit (1, sg::kMaxVoices, v); }
                proc.requestCompile();
            };
            canvas.addChildComponent (side);
        }
    }
    for (size_t i = 0; i < keyboardIds.size(); ++i)
        if (auto* w = model.find (keyboardIds[i])) placeKeyboard ((int) i, *w);
}

void PanelDesigner::placeKeyboard (int i, const PanelWidget& w)
{
    auto r = w.r.reduced (2);
    auto* side = keySides[i];
    const bool withSide = w.style == 0 && r.getWidth() >= 300 && model.onPage (w);
    if (withSide) { side->setBounds (r.removeFromLeft (KeybedSide::kWidth)); r.removeFromLeft (3); }
    side->setVisible (withSide);
    fitKeyboard (*keyboards[i], r);
    const bool playable = ! editMode || model.layoutLocked (w);
    side->setInterceptsMouseClicks (playable, playable);
    keyboards[i]->setInterceptsMouseClicks (playable, playable);
}

void PanelDesigner::timerCallback()
{
    // Hidden exported pages need no visual updates; version checks resume on show.
    if (productOnly && ! isShowing()) return;
    if (lastHistoryRestoreVersion != proc.getHistoryRestoreVersion()) loadFromPatch();
    if (! snapAnim.moves.empty())
    {
        const double t = juce::jlimit (0.0, 1.0, (juce::Time::getMillisecondCounterHiRes() - snapAnim.start) / juce::jmax (1.0, snapAnim.ms));
        const float e = (float) (t * t * (3.0 - 2.0 * t));          // smoothstep glide
        for (auto& [id, link, from, to] : snapAnim.moves) if (auto* w = model.find (id)) ctrlSet (*w, link, from + (to - from) * e);
        if (t >= 1.0) snapAnim.moves.clear();
    }
    if (minimap && minimap->isVisible() && (++minimapTick % 6) == 0) minimap->repaint();
    if (proc.patchVersion.load() != lastPatchVersion) loadFromPatch();
    if (isShowing())
    {
        // v26: repaint the stage / rebuild the parameter list only when a value on it changed (or sound plays)
        const auto stamp = proc.engine.blockStamp.load (std::memory_order_relaxed);
        graphs::setBlockStamp (stamp);
        uint64_t sig = (uint64_t) proc.patchVersion.load() * 0x9e3779b97f4a7c15ull;
        if (fftWorker) sig ^= fftWorker->revision();
        for (const auto& w : model.widgets)
        {
            if (! model.onPage (w)) continue;
            if (w.type == WType::Scope || w.type == WType::Spectrum || w.type == WType::Meter)
                sig = (sig ^ (uint64_t) stamp) * 1099511628211ull;
            for (const auto& binding : w.b)
                if (binding.kind == 1) sig = (sig ^ std::hash<float>{} (getNorm (binding))) * 1099511628211ull;
        }
        {
            const juce::ScopedTryLock sl (proc.patchLock);
            if (sl.isLocked())
            {
                for (const auto& w : model.widgets)
                    if (w.type == WType::ModuleView && model.onPage (w))
                        if (auto* pn = proc.patch.find (w.b[0].node); pn && pn->node)
                            sig = (sig ^ graphs::liveParamSignature (*pn->node)) * 1099511628211ull;
                for (auto& pn : proc.patch.nodes)
                {
                    if (! pn.node) continue;
                    auto mixf = [&sig] (float f) { uint32_t u; std::memcpy (&u, &f, 4); sig = (sig ^ u) * 1099511628211ull; };
                    for (int i = 0; i < pn.node->numParams(); ++i) mixf (pn.node->p (i));
                    mixf (pn.node->displayValue.load (std::memory_order_relaxed));
                    mixf (pn.node->lastOut.load (std::memory_order_relaxed));
                    if (pn.node->spec.editor == "vocoder")
                        sig = (sig ^ graphs::vocoderPreviewSignature (*pn.node)) * 1099511628211ull;
                }
            }
        }
        const bool live = proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0;
        if (live || moduleDisplayAnimated || sig != stageSig || ! snapAnim.moves.empty()) { stageSig = sig; canvas.repaint(); }
        if (editMode && leftTab == 1 && ++libraryTick % 15 == 0 && sig != librarySig) { librarySig = sig; library->rebuild(); library->repaint(); }   // live values in the parameter list
    }
}

void PanelDesigner::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    // stage: subtle checkerboard so the panel edges read clearly
    const auto st = stageArea();
    g.setColour (editMode ? juce::Colour (0xff0c0e12) : model.bg); g.fillRect (st);
    if (! (hideModeButton && ! editMode))
    {
        auto bar = getLocalBounds().removeFromTop (44);
        g.setColour (col::panel); g.fillRect (bar);
        g.setColour (col::outline); g.drawHorizontalLine (43, 0.0f, (float) getWidth());
    }
    if (editMode)
        for (auto& tg : toolGroups)
        {
            g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (tg.toFloat(), 6.0f);
            g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (tg.toFloat().reduced (0.5f), 6.0f, 1.0f);
        }
    if (editMode)
    {
        auto left = getLocalBounds().withTrimmedTop (44).removeFromLeft (leftW);
        auto right = getLocalBounds().withTrimmedTop (44).removeFromRight (rightW);
        g.setColour (col::panel); g.fillRect (left); g.fillRect (right);
        g.setColour (col::outline);
        g.drawVerticalLine (left.getRight() - 1, (float) left.getY(), (float) left.getBottom());
        g.drawVerticalLine (right.getX(), (float) right.getY(), (float) right.getBottom());
        // status bar
        auto sb = juce::Rectangle<int> (st.getX(), st.getBottom(), st.getWidth(), 22);
        g.setColour (col::panel); g.fillRect (sb);
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        juce::String s;
        s << model.w << " x " << model.h << "   |   " << (int) model.widgets.size() << " components   |   ";
        if (! sel.empty()) s << (int) sel.size() << " selected   |   ";
        if (hoverPos.x >= 0) s << "x " << hoverPos.x << "  y " << hoverPos.y << "   |   ";
        s << "drag from the library  -  wheel zoom  -  drag empty space to pan (Shift / Ctrl + drag selects)  -  right-click / double-click / Space: add  -  F fit  -  M map";
        g.drawText (s, sb.reduced (8, 0), juce::Justification::centredLeft, true);
        if (props.getTotalContentHeight() == 0) {}
    }
    if (model.widgets.empty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (15.0f));
        g.drawText (editMode ? "Drag from Project Modules or Components" : "Switch to Edit to add panel controls",
                    st, juce::Justification::centred);
    }
}

void PanelDesigner::resized()
{
    if (! editMode && leftSplit.isVisible()) { leftSplit.setVisible (false); rightSplit.setVisible (false); }
    auto bar = getLocalBounds().removeFromTop (44).reduced (8, 7);
    modeBtn.setVisible (! hideModeButton);
    if (! hideModeButton) { modeBtn.setBounds (bar.removeFromLeft (72)); bar.removeFromLeft (10); }
    if (editMode)
    {
        // modern toolbar: controls in rounded clusters - Layout | Undo Redo | Align x6 | Snap Guides Grid | Zoom | Pages ... Clear
        toolGroups.clear();
        const int h = bar.getHeight();
        auto group = [&] (std::initializer_list<std::pair<juce::Component*, int>> parts)
        {
            int w = 0; for (auto& p : parts) w += p.second;
            auto g = bar.removeFromLeft (w + 8).withSizeKeepingCentre (w + 8, h);
            toolGroups.push_back (g);
            auto in = g.reduced (4, 3);
            for (auto& p : parts) p.first->setBounds (in.removeFromLeft (p.second));
            bar.removeFromLeft (8);
        };
        group ({ { &autoBtn, 84 } });
        group ({ { &undoBtn, 54 }, { &redoBtn, 54 } });
        {
            int w = 0; for (auto* b : alignButtons) { juce::ignoreUnused (b); w += 26; }
            auto g = bar.removeFromLeft (w + 8);
            toolGroups.push_back (g);
            auto in = g.reduced (4, 3);
            for (auto* b : alignButtons) { b->setBounds (in.removeFromLeft (26).reduced (2, 0)); b->removeMouseListener (&alignHook); b->addMouseListener (&alignHook, false); }
            bar.removeFromLeft (8);
        }
        group ({ { &snapBtn, 52 }, { &guideBtn, 60 }, { &gridBtn, 48 } });
        group ({ { &zoomOut, 28 }, { &zoomLabel, 50 }, { &zoomIn, 28 } });
        group ({ { &pageBox, 124 }, { &pageAddBtn, 26 }, { &pageDeleteBtn, 26 } });
        group ({ { &clearBtn, 60 } });                       // v70: right after the page X button

        {
            const float ts = juce::jmax (1.0f, textScaleRef());
            const int minL = juce::roundToInt (200 * ts), minR = juce::roundToInt (240 * ts);
            const int room = juce::jmax (0, getWidth() - 360);
            leftW = juce::jlimit (minL, juce::jmax (minL, juce::jmin (520, room / 2)), leftW);
            rightW = juce::jlimit (minR, juce::jmax (minR, juce::jmin (560, room - leftW)), rightW);
            leftSplit.setBounds (leftW - 3, 44, 6, getHeight() - 44);
            rightSplit.setBounds (getWidth() - rightW - 3, 44, 6, getHeight() - 44);
            // above the side panels and the stage (they were added first, so later children covered them)
            if (! leftSplit.isVisible()) { leftSplit.setVisible (true); rightSplit.setVisible (true); }
            leftSplit.toFront (false); rightSplit.toFront (false);
        }
        auto left = getLocalBounds().withTrimmedTop (44).removeFromLeft (leftW).reduced (8, 8);
        auto tabs = left.removeFromTop (26);
        const int tw = tabs.getWidth() / 3;
        tabComp.setBounds (tabs.removeFromLeft (tw));
        tabParams.setBounds (tabs.removeFromLeft (tabs.getWidth() * 3 / 5));
        tabLayers.setBounds (tabs);
        left.removeFromTop (6);
        if (leftTab != 2) { search.setBounds (left.removeFromTop (26)); left.removeFromTop (6); }
        leftView.setBounds (left);

        auto right = getLocalBounds().withTrimmedTop (44).removeFromRight (rightW).reduced (10, 8);
        propTitle.setBounds (right.removeFromTop (24)); right.removeFromTop (6);
        props.setTransform (juce::AffineTransform::scale (propertyScale));
        props.setBounds (right.getX(), right.getY(), juce::jmax (1, juce::roundToInt (right.getWidth() / propertyScale)),
                         juce::jmax (1, juce::roundToInt (right.getHeight() / propertyScale)));
    }
    pageBox.setVisible (editMode || productPageHeight() > 0);
    if (productPageHeight() > 0) pageBox.setBounds (6, 2, juce::jmin (240, getWidth() - 12), 28);
    pageAddBtn.setVisible (editMode);
    pageDeleteBtn.setVisible (editMode);
    pageDeleteBtn.setEnabled (! model.pages.isEmpty());
    pageMenuBtn.setVisible (false);
    for (auto* b : { &arrangeBtn, &zoomFitBtn, &zoom100 }) b->setVisible (false);
    pageBox.setTooltip ("Choose or add a panel page; right-click to rename, reorder, duplicate or remove it");
    refreshLibrary();
    layoutCanvas();
}

//==============================================================================
// v15: link mapping, pages, pads, snapshots, images, arrays
float PanelDesigner::ctrlGet (const PanelWidget& w, int link) const
{
    if (previewing) return 0.62f;
    if (link == 1 && w.type != WType::XYPad) link = 0;                    // link 2 follows the control, it has no own value
    const auto& b = w.b[link];
    if (b.kind == 3) return getNorm (b);
    return linkToControl (b, getNorm (b));
}

void PanelDesigner::ctrlSet (const PanelWidget& w, int link, float v)
{
    v = juce::jlimit (0.0f, 1.0f, v);
    if (w.type == WType::XYPad) { setNorm (w.b[link], linkToTarget (w.b[link], v)); return; }
    if (link != 0) return;
    setNorm (w.b[0], linkToTarget (w.b[0], v));
    if (singleValue (w.type) && (w.b[1].kind == 1 || w.b[1].kind == 2)) setNorm (w.b[1], linkToTarget (w.b[1], v));
}

void PanelDesigner::ctrlBegin (const PanelWidget& w, int link)
{
    beginGesture (w.b[link]);
    if (link == 0 && singleValue (w.type) && w.b[1].kind == 1) beginGesture (w.b[1]);
}

void PanelDesigner::ctrlEnd (const PanelWidget& w, int link)
{
    endGesture (w.b[link]);
    if (link == 0 && singleValue (w.type) && w.b[1].kind == 1) endGesture (w.b[1]);
}

float PanelDesigner::ctrlDefault (const PanelWidget& w, int link) const
{
    return linkToControl (w.b[link], defaultNorm (w.b[link]));
}

void PanelDesigner::refreshPageBox()
{
    pageBox.clear (juce::dontSendNotification);
    pageDeleteBtn.setEnabled (! model.pages.isEmpty());
    if (model.pages.isEmpty()) pageBox.addItem ("One page", 1);
    else for (int i = 0; i < model.pages.size(); ++i) pageBox.addItem ("Page: " + model.pages[i], i + 1);
    pageBox.setSelectedId (model.pages.isEmpty() ? 1 : model.currentPage + 1, juce::dontSendNotification);
}

void PanelDesigner::setPage (int pg)
{
    model.currentPage = juce::jlimit (0, juce::jmax (0, model.pages.size() - 1), pg);
    std::set<int> keep;
    for (int id : sel) if (auto* w = model.find (id)) if (model.onPage (*w)) keep.insert (id);
    if (keep != sel) selectSet (keep);
    refreshPageBox();
    changed (false);
}

void PanelDesigner::setPanelSize (int width, int height, bool undo)
{
    const int nw = juce::jlimit (320, 2400, width), nh = juce::jlimit (200, 1600, height);
    const int dx = nw - model.w, dy = nh - model.h;
    if (dx == 0 && dy == 0) return;
    if (undo) pushUndo();
    for (auto& w : model.widgets)
    {
        if (w.anchorX == 1) w.r.translate (dx, 0);
        else if (w.anchorX == 2) w.r.translate (dx / 2, 0);
        else if (w.anchorX == 3) w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth() + dx));
        if (w.anchorY == 1) w.r.translate (0, dy);
        else if (w.anchorY == 2) w.r.translate (0, dy / 2);
        else if (w.anchorY == 3) w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight() + dy));
        w.r.setWidth (juce::jlimit (w.minWidth, w.maxWidth, w.r.getWidth()));
        w.r.setHeight (juce::jlimit (w.minHeight, w.maxHeight, w.r.getHeight()));
    }
    model.w = nw; model.h = nh;
    changed (true);
}

void PanelDesigner::setPageName (int page, const juce::String& name)
{
    if (page < 0 || page >= model.pages.size() || name.trim().isEmpty()) return;
    pushUndo ("Rename page"); model.pages.set (page, name.trim()); refreshPageBox(); changed (true);
}

void PanelDesigner::addPage()
{
    pushUndo ("Add page");
    if (model.pages.isEmpty()) model.pages.add ("Page 1");
    model.pages.add ("Page " + juce::String (model.pages.size() + 1));
    model.currentPage = model.pages.size() - 1;
    refreshPageBox(); changed (true);
}

void PanelDesigner::movePage (int page, int delta)
{
    const int to = page + delta;
    if (page < 0 || page >= model.pages.size() || to < 0 || to >= model.pages.size()) return;
    pushUndo ("Reorder pages");
    const auto a = model.pages[page], b = model.pages[to];
    model.pages.set (page, b); model.pages.set (to, a);
    for (auto& w : model.widgets)
    {
        if (w.page == page + 1) w.page = to + 1;
        else if (w.page == to + 1) w.page = page + 1;
    }
    if (model.currentPage == page) model.currentPage = to;
    else if (model.currentPage == to) model.currentPage = page;
    refreshPageBox(); changed (true);
}

void PanelDesigner::duplicatePage (int page)
{
    if (page < 0 || page >= model.pages.size()) return;
    pushUndo ("Duplicate page");
    const juce::String name = model.pages[page] + " Copy";
    model.pages.insert (page + 1, name);
    std::vector<PanelWidget> copies;
    for (auto& w : model.widgets)
        if (w.page == page + 1) { auto copy = w; copy.id = model.nextId++; copy.page = page + 2; copies.push_back (std::move (copy)); }
        else if (w.page > page + 1) ++w.page;
    model.widgets.insert (model.widgets.end(), copies.begin(), copies.end());
    model.currentPage = page + 1;
    refreshPageBox(); changed (true);
}

void PanelDesigner::deletePage (int page)
{
    if (page < 0 || page >= model.pages.size()) return;
    pushUndo ("Delete page"); model.pages.remove (page);
    model.widgets.erase (std::remove_if (model.widgets.begin(), model.widgets.end(), [page] (const PanelWidget& w) { return w.page == page + 1; }), model.widgets.end());
    for (auto& w : model.widgets) if (w.page > page + 1) --w.page;
    for (auto it = sel.begin(); it != sel.end();) it = model.find (*it) ? std::next (it) : sel.erase (it);
    if (! model.find (primary)) primary = sel.empty() ? -1 : *sel.begin();
    if (model.pages.isEmpty()) for (auto& w : model.widgets) w.page = 0;
    if (model.currentPage > page) --model.currentPage;
    else if (model.currentPage == page) model.currentPage = juce::jmin (page, model.pages.size() - 1);
    model.currentPage = juce::jlimit (0, juce::jmax (0, model.pages.size() - 1), model.currentPage);
    refreshPageBox(); changed (true);
}

void PanelDesigner::addTab (int tabWidgetId)
{
    auto* tabs = model.find (tabWidgetId);
    if (tabs == nullptr || tabs->type != WType::PageTabs || tabs->tabNames.isEmpty()) return;
    pushUndo ("Add tab");
    tabs->tabNames.add ("Tab " + juce::String (tabs->tabNames.size() + 1));
    tabs->tabIndex = tabs->tabNames.size() - 1;
    changed (true);
}

void PanelDesigner::deleteTab (int tabWidgetId, int tabIndex)
{
    auto* tabs = model.find (tabWidgetId);
    if (tabs == nullptr || tabs->type != WType::PageTabs || tabIndex < 0 || tabIndex >= tabs->tabNames.size()) return;
    pushUndo ("Delete tab");
    if (tabs->tabNames.size() == 1)
    {
        for (auto& widget : model.widgets) if (widget.tabGroup == tabWidgetId) { widget.tabGroup = 0; widget.tabIndex = 0; }
        model.widgets.erase (std::remove_if (model.widgets.begin(), model.widgets.end(), [tabWidgetId] (const PanelWidget& w) { return w.id == tabWidgetId; }), model.widgets.end());
        sel.erase (tabWidgetId);
        if (primary == tabWidgetId) primary = sel.empty() ? -1 : *sel.begin();
        changed (true);
        return;
    }
    tabs->tabNames.remove (tabIndex);
    for (auto& widget : model.widgets)
        if (widget.tabGroup == tabWidgetId)
        {
            if (widget.tabIndex == tabIndex) widget.tabIndex = juce::jmin (tabIndex, tabs->tabNames.size() - 1);
            else if (widget.tabIndex > tabIndex) --widget.tabIndex;
        }
    if (tabs->tabIndex == tabIndex) tabs->tabIndex = juce::jmin (tabIndex, tabs->tabNames.size() - 1);
    else if (tabs->tabIndex > tabIndex) --tabs->tabIndex;
    changed (true);
}

void PanelDesigner::applyTheme (int themeIndex)
{
    const int idx = juce::jlimit (0, 4, themeIndex);
    pushUndo ("Change panel style"); model.theme = idx;
    if (idx == 0) { changed (false); return; }
    const juce::Colour backgrounds[] { col::bg, juce::Colour (0xff15181e), juce::Colour (0xffe8edf3), juce::Colour (0xff000000), juce::Colour (0xff211a18) };
    const juce::Colour accents[] { col::accent, juce::Colour (0xff5ee8d2), juce::Colour (0xff176b87), juce::Colour (0xffffff00), juce::Colour (0xffffa34d) };
    const juce::Colour texts[] { col::text, juce::Colour (0xffe9edf3), juce::Colour (0xff202632), juce::Colours::white, juce::Colour (0xfffff1df) };
    model.bg = backgrounds[idx];
    for (auto& w : model.widgets) { w.colour = accents[idx]; w.textColour = texts[idx]; }
    changed (false);
}

void PanelDesigner::triggerPad (const PanelWidget& w, bool down, float vel)
{
    if (down) padHits[w.id] = juce::Time::getMillisecondCounterHiRes();
    if (w.style == 0)
    {
        if (down) proc.keyboardState.noteOn (1, juce::jlimit (0, 127, w.note), vel);
        else proc.keyboardState.noteOff (1, juce::jlimit (0, 127, w.note), 0.0f);
    }
    else
    {
        if (down) { ctrlBegin (w, 0); ctrlSet (w, 0, 1.0f); }
        else { ctrlSet (w, 0, 0.0f); ctrlEnd (w, 0); }
    }
    canvas.repaint();
}

void PanelDesigner::storeSnapshot (int slot)
{
    pushUndo ("Store panel snapshot");
    std::map<int, std::array<float, 2>> vals;
    for (auto& w : model.widgets)
    {
        if (! isControl (w.type) || w.type == WType::Pad || ! (w.b[0].kind == 1 || w.b[0].kind == 2)) continue;
        vals[w.id] = { ctrlGet (w, 0), w.type == WType::XYPad ? ctrlGet (w, 1) : 0.0f };
    }
    model.snapshots[slot] = vals;
    lastSnapshot = slot;
    changed (false);
}

void PanelDesigner::recallSnapshot (int slot, int glideMs)
{
    auto it = model.snapshots.find (slot);
    if (it == model.snapshots.end()) return;
    proc.pushUndo ("panel snapshot");
    snapAnim = {};
    for (auto& [id, a] : it->second)
        if (auto* w = model.find (id))
        {
            snapAnim.moves.push_back ({ id, 0, ctrlGet (*w, 0), a[0] });
            if (w->type == WType::XYPad) snapAnim.moves.push_back ({ id, 1, ctrlGet (*w, 1), a[1] });
        }
    snapAnim.start = juce::Time::getMillisecondCounterHiRes();
    snapAnim.ms = juce::jmax (0, glideMs);
    lastSnapshot = slot;
    if (snapAnim.ms <= 0.0)
    {
        for (auto& [id, link, from, to] : snapAnim.moves) if (auto* w = model.find (id)) ctrlSet (*w, link, to);
        snapAnim.moves.clear();
    }
    canvas.repaint();
}

juce::Image PanelDesigner::imageFor (const PanelWidget& w) const
{
    if (w.imageData.isEmpty()) return {};
    const int h = w.imageData.hashCode();
    auto it = imageCache.find (w.id);
    if (it != imageCache.end() && it->second.first == h) return it->second.second;
    juce::MemoryBlock mb;
    juce::Image img;
    if (mb.fromBase64Encoding (w.imageData)) img = juce::ImageFileFormat::loadFrom (mb.getData(), mb.getSize());
    imageCache[w.id] = { h, img };
    return img;
}

bool PanelDesigner::loadImageInto (int id, const juce::File& f)
{
    auto* w = model.find (id);
    if (w == nullptr || ! f.existsAsFile() || f.getSize() > 8 * 1024 * 1024) return false;
    juce::MemoryBlock mb;
    if (! f.loadFileAsData (mb)) return false;
    if (! juce::ImageFileFormat::loadFrom (mb.getData(), mb.getSize()).isValid()) return false;
    w->imageData = mb.toBase64Encoding();
    return true;
}

void PanelDesigner::chooseImage()
{
    imageChooser = std::make_unique<juce::FileChooser> ("Load image", juce::File(), "*.png;*.jpg;*.jpeg;*.gif");
    juce::Component::SafePointer<PanelDesigner> safe (this);
    imageChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe] (const juce::FileChooser& fc)
    {
        if (! safe || ! fc.getResult().existsAsFile()) return;
        safe->pushUndo();
        for (int id : safe->sel) safe->loadImageInto (id, fc.getResult());
        safe->changed (false);
        safe->propsKey = {};
        safe->refreshProps();
    });
}

int PanelDesigner::duplicateArray (int count, int dx, int dy, bool nextParam)
{
    if (sel.empty() || count < 1) return 0;
    pushUndo();
    std::vector<PanelWidget> src;
    for (auto& w : model.widgets) if (sel.count (w.id)) src.push_back (w);
    std::set<int> made;
    for (int k = 1; k <= count; ++k)
        for (auto w : src)
        {
            w.id = model.nextId++;
            w.r = w.r.translated (dx * k, dy * k);
            w.locked = false;
            if (nextParam)
                for (auto& b : w.b)
                {
                    if (b.kind == 2)
                    {
                        const juce::ScopedLock sl (proc.patchLock);
                        if (auto* n = proc.patch.find (b.node)) b.param = juce::jmin (n->node->numParams() - 1, b.param + k);
                    }
                    else if (b.kind == 1) b.macro = juce::jmin (sg::kNumMacros - 1, b.macro + k);
                }
            if (nextParam && w.b[0].kind == 2) w.label = bindName (w.b[0]).fromLastOccurrenceOf (" > ", false, false);
            if (w.type == WType::Pad) w.note = juce::jlimit (0, 127, w.note + k);
            model.widgets.push_back (w);
            made.insert (w.id);
        }
    selectSet (made);
    changed (true);
    return (int) made.size();
}

void PanelDesigner::showArrayDialog()
{
    if (sel.empty()) return;
    juce::Rectangle<int> bb;
    for (int id : sel) if (auto* w = model.find (id)) bb = bb.isEmpty() ? w->r : bb.getUnion (w->r);
    arrayWindow = std::make_unique<juce::AlertWindow> ("Duplicate as array", "Copies of the selection in a row or column. Pads count their notes up.",
                                                       juce::MessageBoxIconType::NoIcon, this);
    arrayWindow->addTextEditor ("n", "3", "Copies");
    arrayWindow->addTextEditor ("dx", juce::String (bb.getWidth() + model.grid), "Step X (px)");
    arrayWindow->addTextEditor ("dy", "0", "Step Y (px)");
    arrayWindow->addComboBox ("bind", { "Bind each copy to the next parameter / macro", "Keep the same binding" }, "Bindings");
    arrayWindow->addButton ("Create", 1, juce::KeyPress (juce::KeyPress::returnKey));
    arrayWindow->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<PanelDesigner> safe (this);
    arrayWindow->enterModalState (true, juce::ModalCallbackFunction::create ([safe] (int r)
    {
        if (! safe || ! safe->arrayWindow) return;
        if (r == 1)
        {
            auto* aw = safe->arrayWindow.get();
            const int n = juce::jlimit (1, 64, aw->getTextEditorContents ("n").getIntValue());
            const int dx = aw->getTextEditorContents ("dx").getIntValue(), dy = aw->getTextEditorContents ("dy").getIntValue();
            const bool next = aw->getComboBoxComponent ("bind") == nullptr || aw->getComboBoxComponent ("bind")->getSelectedItemIndex() <= 0;
            safe->duplicateArray (n, dx, dy, next);
        }
        safe->arrayWindow.reset();
    }), false);
}

} // namespace sgui

#define SG_COMPILE_MODULEDISPLAY 1
#include "ModuleDisplay.cpp"
#undef SG_COMPILE_MODULEDISPLAY
