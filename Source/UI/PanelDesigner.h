// =============================================================================
//  Spectra Grid - PANEL tab: front-panel designer / performance UI (v7)
//
//  A full GUI editor, built like the node editor:
//   * Library (left): every component (knobs in several styles, sliders, faders,
//     buttons, switches, LEDs, dropdowns, number boxes, LCD, XY pad, wheels,
//     scope, spectrum, meters, module editors (envelope / filter / oscillator
//     graphs), keyboard, labels, groups, shapes), every parameter of every
//     module and every macro - drag them onto the panel or double-click.
//   * Canvas: multi-select, marquee, move / 8-handle resize, smart guides,
//     grid snap, zoom / pan, copy / paste, duplicate, z-order, lock, align and
//     distribute, arrow-key nudge.
//   * Properties (right): geometry, label, bindings, style, colours, font,
//     value display, tooltip, lock - or the panel settings when nothing is
//     selected. Layers list for picking / ordering.
//  Widgets bind to host macros, module parameters or module outputs (LEDs,
//  meters, displays). The panel is stored in the patch and is the face of
//  exported plugins.
// =============================================================================
#pragma once
#include "Theme.h"
#include "ProductLayout.h"
#include <thread>
#include <atomic>
#include "ModernFaces.h"
#include "KeybedSide.h"
#include "QuickAdd.h"
#include "../Plugin/PluginProcessor.h"
#include <array>

namespace sg::vulkan { class PanelWorker; }
namespace sgui
{
// NOTE: append only - the numeric values are stored in patches
enum class WType : int
{
    Knob, SliderH, SliderV, Toggle, XYPad, Label, Group, Scope, Keyboard, Meter, Value,
    Button, LED, Dropdown, NumberBox, LCD, Spectrum, ModuleView, Wheel, Rect, Line,
    Pad, Image, PageTabs, Snapshot,                      // panel performance widgets
    WaveDraw,                                            // v16.17: draw a wave table of a Code module ('ui wavedraw')
    Num
};
const char* wTypeName (WType);
const char* wTypeHelp (WType);
int wTypeNumStyles (WType);
const char* wTypeStyleName (WType, int style);

struct Binding
{
    int kind = 0;        // 0 none, 1 macro, 2 module parameter, 3 module output (read-only level),
                         // 4 Code module watched value (param = watch index), 5 Code module wave table (param = table)
    int macro = 0, node = -1, param = 0;   // param = output port for kind 3
    // v15 link mapping (like FL's control links): the control's 0..1 reaches lo..hi of the target,
    // through a curve (-1 .. +1, 0 = linear), optionally inverted and quantised to 'steps' values
    float lo = 0.0f, hi = 1.0f, curve = 0.0f;
    bool inv = false;
    int steps = 0;
    bool mapped() const noexcept { return lo != 0.0f || hi != 1.0f || curve != 0.0f || inv || steps > 1; }
};
float linkToTarget (const Binding&, float control) noexcept;    // control 0..1 -> target norm
float linkToControl (const Binding&, float target) noexcept;    // inverse

struct PanelWidget
{
    int id = 0;
    WType type = WType::Knob;
    juce::Rectangle<int> r;
    juce::String label, tooltip;
    Binding b[2];
    juce::Colour colour { 0xff5ee8d2 };
    juce::Colour textColour { 0xffe9edf3 };
    int style = 0;
    float fontSize = 12.0f;
    bool showValue = true, showLabel = true, locked = false;
    // v15
    int page = 0;                // 0 = on every panel page, 1.. = only on that page
    int tabGroup = 0, tabIndex = 0; // tab bar widget id and selected child tab (0-based)
    juce::StringArray tabNames;  // used by PageTabs widgets; independent of panel pages
    int anchorX = 0, anchorY = 0; // 0=start, 1=end, 2=centre, 3=stretch with viewport
    int minWidth = 8, minHeight = 6, maxWidth = 2400, maxHeight = 1600;
    int note = 36;               // Pad: MIDI note
    int frames = 0;              // Image / image-strip knob: frames in the strip (0 = auto)
    int glideMs = 250;           // Snapshot: recall glide time
    juce::String imageData;      // PNG / JPG, base64
    int moduleCardNode = -1;     // Grid instance represented by this card or standalone view
};

struct PanelModel
{
    int w = 960, h = 560;
    juce::Colour bg { 0xff15181e };
    juce::String title { "My Instrument" };
    int grid = 8;
    juce::StringArray pages;                                       // empty = one page
    int currentPage = 0;                                           // 0-based
    int theme = 0;                                                  // shared appearance preset: custom / dark / light / high contrast / warm
    std::map<int, std::map<int, std::array<float, 2>>> snapshots;  // slot -> widget id -> control values (link 1, link 2 / Y)
    bool onPage (const PanelWidget& panelWidget) const noexcept;
    bool layoutLocked (const PanelWidget&) const noexcept;
    std::set<int> placedModules() const;
    std::vector<PanelWidget> widgets;
    std::optional<std::set<int>> observedModules;
    int nextId = 1;
    std::unique_ptr<juce::XmlElement> toXml() const;
    void fromXml (const juce::XmlElement&);
    PanelWidget* find (int id) { for (auto& panelWidget : widgets) if (panelWidget.id == id) return &panelWidget; return nullptr; }
    const PanelWidget* find (int id) const { for (auto& panelWidget : widgets) if (panelWidget.id == id) return &panelWidget; return nullptr; }
    static void widgetToXml (const PanelWidget&, juce::XmlElement&);
    static PanelWidget widgetFromXml (const juce::XmlElement&);
};

class PanelDesigner;
class PanelWidgetAccessibilityProxy;

class PanelAlignIconButton : public juce::Button
{
public:
    enum class Kind { Left, HCentre, Right, Top, VCentre, Bottom };
    PanelAlignIconButton (Kind k, const juce::String& name) : juce::Button (name), kind (k) { setName (name); }
    void paintButton (juce::Graphics& g, bool hovered, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (3.0f);
        if (hovered || down)
        {
            g.setColour (down ? juce::Colour (0xff38414d) : juce::Colour (0xff2b313a));
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 4.0f);
        }
        const auto ink = isEnabled() ? juce::Colour (0xffcbd2dc) : juce::Colour (0xff69717c);
        g.setColour (ink);
        if (kind == Kind::Left || kind == Kind::HCentre || kind == Kind::Right)
        {
            const float widths[] = { r.getWidth() * 0.78f, r.getWidth() * 0.56f, r.getWidth() * 0.68f };
            for (int i = 0; i < 3; ++i)
            {
                float x = r.getX();
                if (kind == Kind::HCentre) x += (r.getWidth() - widths[i]) * 0.5f;
                if (kind == Kind::Right) x += r.getWidth() - widths[i];
                g.fillRoundedRectangle (x, r.getY() + 2.0f + i * (r.getHeight() - 4.0f) / 3.0f, widths[i], 2.0f, 1.0f);
            }
        }
        else
        {
            const float heights[] = { r.getHeight() * 0.72f, r.getHeight() * 0.54f, r.getHeight() * 0.64f };
            for (int i = 0; i < 3; ++i)
            {
                float y = r.getY();
                if (kind == Kind::VCentre) y += (r.getHeight() - heights[i]) * 0.5f;
                if (kind == Kind::Bottom) y += r.getHeight() - heights[i];
                g.fillRoundedRectangle (r.getX() + 2.0f + i * (r.getWidth() - 4.0f) / 3.0f, y, 2.0f, heights[i], 1.0f);
            }
        }
    }
private:
    Kind kind;
};

//==============================================================================
class PanelCanvas : public juce::Component, public juce::DragAndDropTarget, public juce::TooltipClient
{
public:
    explicit PanelCanvas (PanelDesigner& d) : owner (d) { setWantsKeyboardFocus (true); }
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float) override;
    bool keyPressed (const juce::KeyPress&) override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    juce::String getTooltipFor (juce::Point<int>) const;
    juce::String getTooltip() override { return getTooltipFor (getMouseXYRelative()); }

    void drawWidget (juce::Graphics&, const PanelWidget&, bool selected) const;
private:
    int widgetAt (juce::Point<int>) const;
    void beginPlayGesture (const juce::MouseEvent&);
    void syncAccessibilityWidgets();
    int handleAt (juce::Point<int>) const;     // resize handle of the single selection (0..7) or -1
    juce::Rectangle<float> deleteBadge() const;   // the red X on the selection (click = delete)
    juce::Rectangle<float> tabCloseBadge (const PanelWidget&) const;
    juce::Rectangle<float> tabAddBadge (const PanelWidget&) const;
    bool overDelete = false;
public:
    // v16.2: padlock badge (click to toggle lock) and in-place renaming of headers
    juce::Rectangle<float> lockBadge (const PanelWidget& w) const;
    bool lockBadgeVisible (const PanelWidget& w) const;
    // v40: the same "</>" code icon as on the grid, for every component that belongs to a module
    int codeNodeFor (const PanelWidget& w) const;                       // -1 = not a module's component
    juce::Rectangle<float> codeBadge (const PanelWidget& w) const;
    bool codeBadgeVisible (const PanelWidget& w) const;
    void updateCodeBadges();                                            // v41: one icon per module card (no doubles)
    std::map<int, int> codeBadges;                                      // widget id -> module id, refreshed on paint / hover
    juce::Rectangle<int> headerArea (const PanelWidget& w) const;      // empty = this component has no header to rename
    void startRename (int id);
    void commitRename (bool keep);
    bool isRenaming() const noexcept { return renameEd != nullptr; }
    juce::TextEditor* getRenameEditor() const noexcept { return renameEd.get(); }
private:
    std::unique_ptr<juce::TextEditor> renameEd;
    int renameId = -1, hoverWidget = -1;
    juce::Rectangle<float> graphArea (const PanelWidget&) const;
    void applySmartGuides (juce::Rectangle<int>& moving, bool resize, int handle);
    PanelDesigner& owner;
    juce::OwnedArray<juce::Component> accessibilityWidgets;
    int active = -1;
    enum class Op { None, Move, Resize, Marquee, Pan, Value, XY, Graph, CodeView, WaveDraw, Modern } op = Op::None;
    modern::DragState modernSt;                 // v46: the modern module faces (Mod Matrix, XYZH, Analyzer ...) live in the panel too
    std::vector<float> waveEdit;  float waveLastX = -1.0f, waveLastY = 0.0f;
    void waveDrawAt (const PanelWidget&, juce::Point<float>, bool first);
    int handle = -1;
    std::map<int, juce::Rectangle<int>> startRects;
    juce::Rectangle<int> startR, marquee;
    juce::Point<int> startPos;
    juce::Point<float> panStart;
    float startNorm = 0;
    bool pushedUndo = false;
    std::set<int> marqueeBase;
    std::vector<int> guideX, guideY;
    juce::Point<int> dropPos { -1, -1 };
    juce::String dropDesc;
    bool movedSinceDown = false, clearOnClick = false;
    bool choiceMenuOpen = false;
    double lastTextZoom = 0;
    friend class PanelDesigner;
    friend class PanelWidgetAccessibilityProxy;
};

//==============================================================================
class PanelDesigner : public juce::Component, public juce::TooltipClient, private juce::Timer
{
public:
    explicit PanelDesigner (SpectraGridProcessor& p);
    ~PanelDesigner() override;
    // Use the unscaled design, never the translated playback model.
    juce::String productPanelXml() const
    {
        return (playDesignModel ? *playDesignModel : model).toXml()->toString();
    }
    void loadFromPatch();              // call when the patch changed
    bool isRecallingSnapshot() const { return ! snapAnim.moves.empty(); }
    void setEditMode (bool e);
    bool hideModeButton = false;          // hosts with their own edit toggle (Build > Product UI) hide EDIT / PLAY
    bool productOnly = false;
    int productPageHeight() const { return productOnly && ! editMode && model.pages.size() > 1 ? productlayout::pageHeight : 0; }
    bool isEditMode() const noexcept { return editMode; }
    void autoBuild();
    void runUiLab (bool scratch, bool continuous = false);
    void openUiLabLibrary();
    void applyUiLabResult(PanelModel, int, unsigned, int, int, int, int, int, int);
    std::thread uiLabWorker;
    std::atomic<bool> uiLabStop { false };
    bool uiLabBusy = false;
    void startLayout();
    bool isEmpty() const noexcept { return model.widgets.empty(); }
    std::function<juce::Point<int> (const sg::PatchNode&, std::vector<int>&, std::vector<int>&)> gridFace;
    std::function<void (juce::Graphics&, const sg::PatchNode&, juce::Rectangle<float>)> gridDisplay;
    std::function<void (int)> onOpenModuleEditor;
    std::function<void (int)> onOpenCode;      // v40: "</>" icon - code editor (Code modules) or fork / C++ source menu

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMagnify (const juce::MouseEvent&, float) override;
    juce::String getTooltip() override { return {}; }

    // same navigation as the GRID tab
    void showQuickAdd (juce::Point<int> panelPos);                 // searchable add (components + parameters)
    void wheelLikeGrid (const juce::MouseEvent& e, const juce::MouseWheelDetails& d);
    bool leftDragPans = true;      // left-drag on empty space pans (Shift / Ctrl + drag = selection box)
    bool showMinimap = true;
    void setShowMinimap (bool on);
    juce::Component* getMinimap() const;
    float minimapScale() const;          // tests
    int minimapRenders() const;
    bool minimapHasPicture() const;

    // ---- model + selection (used by the canvas and the side panels)
    PanelModel model;
    std::set<int> sel;
    int primary = -1;
    bool editMode = true, snapGrid = true, smartGuides = true, showGrid = true;
    bool previewing = false;           // library previews: draw with a sample value, no edit decorations
    SpectraGridProcessor& proc;

    // control values through the link mapping (range / curve / invert / steps; link 2 follows link 1)
    float ctrlGet (const PanelWidget&, int link) const;
    void ctrlSet (const PanelWidget&, int link, float v);
    void ctrlBegin (const PanelWidget&, int link);
    void ctrlEnd (const PanelWidget&, int link);
    float ctrlDefault (const PanelWidget&, int link) const;
    // pages, pads, snapshots, images, arrays
    void setPage (int page);
    void setPanelSize (int width, int height, bool undo = true);
    void setPageName (int page, const juce::String& name);
    void addPage();
    void movePage (int page, int delta);
    void duplicatePage (int page);
    void deletePage (int page);
    void deleteTab (int tabWidgetId, int tabIndex);
    void addTab (int tabWidgetId);
    void applyTheme (int themeIndex);
    void triggerPad (const PanelWidget&, bool down, float velocity);
    void storeSnapshot (int slot);
    void recallSnapshot (int slot, int glideMs);
    bool hasSnapshot (int slot) const { return model.snapshots.count (slot) > 0; }
    int duplicateArray (int count, int dx, int dy, bool nextParam);
    juce::Image imageFor (const PanelWidget&) const;
    bool loadImageInto (int widgetId, const juce::File&);
    std::map<int, double> padHits;          // widget id -> time of the last hit (for the flash)
    int lastSnapshot = -1;

    float getNorm (const Binding&) const;
    void setNorm (const Binding&, float v);
    void beginGesture (const Binding&);
    void endGesture (const Binding&);
    float defaultNorm (const Binding&) const;
    juce::String valueText (const Binding&) const;
    juce::String bindName (const Binding&) const;
    juce::StringArray choicesFor (const Binding&) const;
    bool isBipolar (const Binding&) const;

    void changed (bool structural);    // save to patch + refresh
    bool pruneOrphans();
    juce::StringArray libraryItemNames (int mode, int* hidden = nullptr);   // what the left list shows (0 components, 1 parameters)               // remove controls of modules that no longer exist
    void pushUndo (const juce::String& label = "Panel layout") { proc.pushUndo (label); }
    void select (int id, bool add = false);
    void selectSet (const std::set<int>& ids);
    bool isSelected (int id) const { return sel.count (id) > 0; }
    PanelWidget* primaryWidget() { return model.find (primary); }

    int  addWidget (WType t, juce::Point<int> centre = { -1, -1 }, bool undo = true, bool refresh = true);
    // v16.17: every 'ui' element of a Script / C++ Code module as Panel widgets in a group; returns the group (-1: none)
    int  addCodeModuleUi (int nodeId, juce::Point<int> centre);
    static bool codeModuleHasUi (const sg::Node&);
    std::vector<float> waveTable (const Binding&) const;
    void setWaveTable (const Binding&, const std::vector<float>&);
    int  addFromDescription (const juce::String& desc, juce::Point<int> centre);   // library drag payloads
    void deleteSelected();
    void duplicateSelected();
    void copySelected();
    void cutSelected();
    void paste();
    // v37: templates (saved groups of controls), reusable styles, responsive auto-anchoring
    void insertClip (const juce::XmlElement& clip, const juce::String& undoName);
    void saveSelectionAsTemplate();
    void copyStyle();
    void pasteStyle();
    void saveStyle();
    void applyStyleFile (const juce::File&);
    void autoAnchors();
    static juce::File templateDir();
    static juce::File styleDir();
    void selectAll();
    void zOrder (int how);             // 0 front, 1 back, 2 forward, 3 backward
    void align (int how);              // 0 left 1 centre 2 right 3 top 4 middle 5 bottom
    void distribute (bool horizontal);
    void matchSize (bool w, bool h);
    void toggleLock();
    void nudge (juce::Point<int> d);

    // view
    float viewScale() const noexcept { return scale; }
    void zoomBy (float factor, juce::Point<float> aroundInDesigner);
    void zoomFit();
    void zoomTo (float s);
    void panBy (juce::Point<float> d) { fit = false; pan += d; layoutCanvas(); }
    juce::Rectangle<int> stageArea() const;

    void refreshProps();
    void refreshLibrary();
    void undoBtnClickForTest() { undoBtn.triggerClick(); }
    std::function<void (juce::Point<int>)> onCanvasHover;
    juce::Point<int> hoverPos { -1, -1 };

private:
    void timerCallback() override;
    void layoutCanvas();
    void syncKeyboards();
    static void fitKeyboard (juce::MidiKeyboardComponent&, juce::Rectangle<int>);
    void placeKeyboard (int index, const PanelWidget& w);
    void showLeftTab (int t);
    void resolveCardOverlaps();
    juce::Rectangle<int> placeCard (int cw, int ch, juce::Point<int> centre, const std::set<int>& skip = {});
    juce::Point<int> findFreeCentre (juce::Rectangle<int> footprint) const;
    void chooseBinding (int which);
    void chooseColour (int what);      // 0 colour, 1 text colour, 2 background
    void chooseImage();
    void showArrayDialog();
    void refreshPageBox();
    struct SnapAnim { std::vector<std::tuple<int, int, float, float>> moves; double start = 0, ms = 0; } snapAnim;   // (widget, link, from, to)
    int lastHistoryRestoreVersion = 0, restoredPatchVersion = -1;
    mutable std::map<int, std::pair<int, juce::Image>> imageCache;    // widget id -> (hash, image)
    std::unique_ptr<juce::FileChooser> imageChooser;
    std::unique_ptr<juce::AlertWindow> arrayWindow;
    juce::ComboBox pageBox;
    juce::TextButton pageAddBtn { "+" };
    juce::TextButton pageDeleteBtn { "x" };
    juce::TextButton pageMenuBtn { "Pages..." };

    juce::Component stageClip;         // clips the canvas to the stage (it never draws over the side panels)
    PanelCanvas canvas { *this };
    juce::OwnedArray<juce::MidiKeyboardComponent> keyboards;
    juce::OwnedArray<KeybedSide> keySides;           // pitch bend / mod wheel / voices beside each keyboard
    std::vector<int> keyboardIds;

    // toolbar
    juce::TextButton modeBtn { "EDIT" }, autoBtn { "Layout" }, undoBtn { "Undo" }, redoBtn { "Redo" },
                     snapBtn { "Snap" }, guideBtn { "Guides" }, gridBtn { "Grid" },
                     zoomOut { "-" }, zoomIn { "+" }, zoomFitBtn { "Fit" }, zoom100 { "100%" },
                     arrangeBtn { "Arrange" }, clearBtn { "Clear" };
    juce::OwnedArray<PanelAlignIconButton> alignButtons;
    juce::Label zoomLabel;
    // the removed Arrange / Fit / 100% / Pages... buttons: their actions stay on the related controls
    // (right-click an align button = Arrange menu, click the zoom % = Fit, double-click = 100%, right-click the page selector = page menu)
    struct ClickHook : juce::MouseListener
    {
        std::function<void (const juce::MouseEvent&)> down, dbl;
        void mouseDown (const juce::MouseEvent& e) override { if (down) down (e); }
        void mouseDoubleClick (const juce::MouseEvent& e) override { if (dbl) dbl (e); }
    } zoomHook, pageHook, alignHook;
    juce::TextButton panTg { "Pan" }, mapTg { "Map" };
    QuickAdd quick;
    struct Minimap; std::unique_ptr<Minimap> minimap;
    bool stageDown = false;
    int minimapTick = 0;
    bool moduleDisplayAnimated = false;
    uint64_t stageSig = 0, librarySig = 0; int libraryTick = 0;    // v26: repaint only on change
    std::unique_ptr<sg::vulkan::PanelWorker> fftWorker;

    // left: library / parameters / layers
    juce::TextButton tabComp { "Components" }, tabParams { "Project Modules" }, tabLayers { "Layers" };
    juce::TextEditor search;
    juce::String tabSearch[3];         // v41: each left tab keeps its own search text
    int leftTab = 1;
    struct LibraryList;  std::unique_ptr<LibraryList> library;
    struct LayersList;   std::unique_ptr<LayersList> layers;
    juce::Viewport leftView;
    // resizable side panels (components / properties), widths kept in the app settings
    PanelSplitter leftSplit, rightSplit;
    int leftW = 248, rightW = 288;
    std::vector<juce::Rectangle<int>> toolGroups;   // toolbar clusters (drawn as rounded segments)

    // right: properties
    juce::Label propTitle;
    juce::PropertyPanel props;
    juce::String propsKey;
    float propertyScale = 1.0f;
    std::unique_ptr<PanelModel> playDesignModel;
    int playViewportW = -1, playViewportH = -1;

    int lastPatchVersion = -1;
    float scale = 1.0f;
    bool fit = true;
    juce::Point<float> pan;            // canvas origin within the stage (when not fitting)
    bool panning = false; juce::Point<float> panAnchor, panStart;
    friend class PanelCanvas;
    friend class PanelSizePreview;
};

} // namespace sgui
