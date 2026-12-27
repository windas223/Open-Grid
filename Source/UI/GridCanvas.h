// =============================================================================
//  Spectra Grid - node graph canvas and cable editing
// =============================================================================
#pragma once
#include "Theme.h"
#include "ModernFaces.h"
#include "QuickAdd.h"
#include "../Plugin/PluginProcessor.h"
#include <set>
#include <map>

namespace sgui
{
class GridCanvas : public juce::Component,
                   public juce::DragAndDropTarget,
                   public juce::FileDragAndDropTarget,
                   public juce::TooltipClient,
                   private juce::Timer
{
public:
    explicit GridCanvas (SpectraGridProcessor& p);
    ~GridCanvas() override;

    juce::Point<int> panelFace (const sg::PatchNode& node, std::vector<int>& knobs, std::vector<int>& choices) const
    {
        const auto face = layoutFor (node);
        knobs = face.knobParam;
        choices = face.choiceParam;
        return { juce::roundToInt (face.bounds.getWidth()),
                 juce::roundToInt (face.graph.getHeight() + face.display.getHeight()) };
    }
    void auditLayout(const sg::PatchNode& node, juce::XmlElement& result);
    void paintPanelDisplay (juce::Graphics& g, const sg::PatchNode& node, juce::Rectangle<float> area)
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (area.toNearestInt());
        drawDisplay (g, node, area);
    }

    // callbacks to the editor
    std::function<void (int)> onSelectionChanged;      // primary node id (-1 = none)
    std::function<void (int)> onOpenEditor;            // custom editor for node
    std::function<void (int)> onQuickBrowse;           // header magnifier: related-module browser for node
    std::function<void (int)> onRandomize;             // v35: header dice: random settings for the module
    std::function<void (int, int)> onEditCode;         // node id, 0 = code (fork / script), 1 = C++ source
    void openCodeFor (int nodeId) { showCodeMenu (nodeId); }   // v40: same "</>" action from other workspaces (PANEL)
    std::function<void (int, int)> onProbe;            // node id, port (>=0 output, <0 input)
    std::function<void (const juce::String&)> onStatus;

    // actions
    int  addModule (const std::string& type, juce::Point<float> world, bool undoable = true);
    void deleteSelection();
    void duplicateSelection();
    void copySelection();
    void paste();
    void selectAll();
    void frameAll();
    void autoArrange (bool undoable);
    bool hasOverlaps();
    void zoomAround (juce::Point<float> screen, float factor);
    void setZoom (float z) { zoomAround (getLocalBounds().getCentre().toFloat(), z / zoom); }
    float getZoom() const noexcept { return zoom; }
    juce::Point<float> viewCentreWorld() const { return toWorld (getLocalBounds().getCentre().toFloat()); }
    int  getPrimarySelection() const noexcept { return primary; }
    int  numSelected() const noexcept { return (int) selected.size(); }
    void setCovered (bool c) noexcept { covered = c; }       // a full-window editor is on top: skip the live repaints
    juce::Point<float> worldToScreen (juce::Point<float> w) const noexcept { return toScreen (w); }
    juce::Rectangle<float> graphRectOnScreen (int nodeId) const;        // the module's graph (tests / tooling)
    void select (int id, bool add = false);
    void clearSelection();
    void showLoadedPatch();
    int primarySelection() const { return selected.empty() ? -1 : *selected.begin(); }   // v37
    void structureChanged();   // after undo / load
    void refreshAtDisplayRate();
    void updateLive();                                   // v26: repaint only modules / cables that changed
    juce::Rectangle<int> nodeScreenRect (int nodeId) const;
    int  probeNode = -1, probePort = 0;
    bool showHeat = true;
    std::map<int, int> cpuQ;  double lastCpuMs = 0.0;          // header CPU readout (quantised, 4x / s)
    double lastGenMs = 0.0; uint32_t genFrame = 0;              // sound generators' faces: ~30 fps while sounding

    // Macros (nested module groups)
    int  currentLevel() const noexcept { return level; }
    void enterGroup (int groupId);
    void exitGroup();
    int  groupSelection();                       // Ctrl+G: selected modules -> a new Macro, returns its id
    void ungroup (int groupId);                  // Ctrl+Shift+G
    bool saveMacroToLibrary (int groupId, juce::String name = {});
    void toggleBypass (int nodeId);                      // power button (a selection toggles together)
    bool restartCrashedCpp (int nodeId);
    int  insertMacroFile (const juce::File& f, juce::Point<float> world);
    int  insertCodeFile (const juce::File& f, juce::Point<float> world);    // My Code: .sgscript -> Code node, .cpp -> C++ module
    static juce::File macroLibraryFolder();
    void centreOn (int nodeId);

    // Component
    void paint (juce::Graphics&) override;
    void resized() override {}
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scale) override;
    bool keyPressed (const juce::KeyPress&) override;
    juce::String getTooltip() override { return tooltip; }

    // DragAndDropTarget (module browser)
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    // audio files dropped from the OS onto sampler / resynth / granular / wavetable modules
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray&) override { if (fileDropNode >= 0) { fileDropNode = -1; repaint(); } }
    int fileDropNode = -1;                 // the module an audio file would load into (highlighted while dragging)

private:
    struct Layout
    {
        juce::Rectangle<float> bounds, header, display, close, graph, expand, code, power, browse, dice;
        juce::Rectangle<float> engPrev, engNext;   // v29.24: Universal modules - previous / next engine arrows in the header
        std::vector<juce::Rectangle<float>> amt;   // modulation-amount ring of each input (used when connected)
        int hiddenControls = 0;      // controls not on the simplified face (shown when expanded)
        std::vector<juce::Point<float>> inPos, outPos;
        std::vector<bool> inVisible;         // envelopes hide the knob-mirroring inputs until they are used (or expanded)
        std::vector<juce::Rectangle<float>> knobs, choices;
        std::vector<int> knobParam, choiceParam;
        juce::Rectangle<float> resize;       // v64 Smart Module Resize handle (bottom-right)
        juce::Point<float> minSize;          // v64 smallest width / height this module can take
    };
    enum class Hit { None, Node, Header, Input, Output, Knob, Choice, Display, Cable, Close, Graph, Expand, InAmount, Code, Power, Browse, Dice, Resize, EngPrev, EngNext };
    struct HitInfo { Hit what = Hit::None; int node = -1; int index = -1; int cable = -1; };
    void updateHover (HitInfo next);

    Layout layoutFor (const sg::PatchNode& n) const;
    // "smart" connection: where a cable dropped on a module (or on one of its knobs) should go
    int smartInput (const sg::PatchNode& n, sg::SigType from) const;
    int smartOutput (const sg::PatchNode& n, sg::SigType to) const;
    std::pair<int, int> dropTarget (juce::Point<float> world);    // node, port (-1 none) for the cable being dragged
    HitInfo hitOnFace(const sg::PatchNode& n,const Layout& face,juce::Point<float> w);
    HitInfo hitTest (juce::Point<float> world);
    int hitCable (juce::Point<float> world);
    juce::Point<float> toWorld (juce::Point<float> s) const noexcept { return (s - offset) / zoom; }
    juce::Point<float> toScreen (juce::Point<float> w) const noexcept { return w * zoom + offset; }
    juce::Path cablePath (juce::Point<float> a, juce::Point<float> b) const;
    void timerCallback() override;

    void drawGrid (juce::Graphics&);
    void drawNode (juce::Graphics&, const sg::PatchNode&, const Layout&);
    void drawDisplay (juce::Graphics&, const sg::PatchNode&, juce::Rectangle<float>);
    void drawKnob (juce::Graphics&, juce::Rectangle<float>, const sg::ParamSpec&, float value, bool hot);

    void showNodeMenu (int nodeId);
    void showAddMenu (juce::Point<float> world, int fromNode = -1, int fromPort = -1, bool fromOutput = true);
    void showCableMenu (int cableIndex);
    void showChoiceMenu (int nodeId, int param);
    void switchUniversalEngine (int nodeId, const std::string& target);
    void stepUniversalEngine (int nodeId, int dir);
    void connectNew (int newNode, int fromNode, int fromPort, bool fromOutput);
    void deleteNode (int id);
    void updateRubber (juce::ModifierKeys mods);
    void autoScrollEdges();
public:
    // VST3 hosting helpers
    int  addPluginFile (const juce::File& f, juce::Point<float> world);
    int  addPluginDescription (const juce::PluginDescription& d, juce::Point<float> world, int existingNode = -1);
    void showPluginMenu (int nodeId);
private:
    void edited (bool structural);
    std::vector<int> selectedIds() const { return { selected.begin(), selected.end() }; }

    SpectraGridProcessor& proc;
    juce::Point<float> offset { 260.0f, 120.0f };
    float zoom = 0.9f;
    std::set<int> selected;
    int primary = -1;

    // interaction state
    enum class Drag { None, Move, Pan, Rubber, Cable, Knob, Steps, Minimap, Graph, Amount, CodeView, Resize, ProEqBand };
    int resizeNode = -1; juce::Point<float> resizeStartSize;
    bool animatedViews = false;
    // v16.10: inline rename (double-click the module's name)
    std::unique_ptr<juce::TextEditor> renameEd;
    int renameNode = -1;
    juce::Rectangle<float> titleRect (const Layout& L) const;
public:
    void startRename (int nodeId);
    void commitRename (bool keep);
    bool isRenaming() const noexcept { return renameEd != nullptr; }
private:                        // v16.9: a Code module display was painted (repaint every frame)
    juce::Rectangle<float> codeViewRect;               // display being clicked (world)
    int codeHoverNode = -1;
    int amountNode = -1, amountPort = -1; float amountStart = 1.0f;
    int level = -1;                                   // Macro being shown (-1 = top level)
    std::vector<std::pair<juce::Rectangle<float>, int>> crumbs;   // breadcrumb buttons (screen space) -> level
    // hover scope (cable / output under the mouse)
    int hoverTapNode = -1, hoverTapPort = 0; juce::String hoverTapName; juce::Point<float> hoverTapAt; juce::Colour hoverTapColour;
    void setHoverTap (int node, int port, const juce::String& name, juce::Colour c);
    void drawHoverScope (juce::Graphics&);
    void drawBreadcrumbs (juce::Graphics&);
    void showKnobMenu (int nodeId, int param);
    void showCodeMenu (int nodeId);
    int graphNode = -1, graphHandle = -1;
    Drag drag = Drag::None;
    juce::Point<float> dragStartWorld, dragStartScreen, lastWorld;
    std::map<int, juce::Point<float>> moveStart;
    juce::Rectangle<float> rubber;
    int cableFromNode = -1, cableFromPort = -1; bool cableFromOutput = true;
    int knobNode = -1, knobParam = -1; float knobStartNorm = 0;
    modern::DragState modernDrag;
    bool covered = false;                    // v16 module faces
    HitInfo hover;
    juce::String tooltip;
    bool movedSinceDown = false, moveUndoPushed = false;
    std::map<int, Layout> layoutCache;
    std::set<std::pair<int, int>> feedbackSet;     // (dstNode, dstPort) of delayed cables
    int lastReport = -1;
    juce::Image sampleOverview; const void* overviewFor = nullptr;
    QuickAdd quick;
    std::unique_ptr<juce::FileChooser> pluginChooser;
    std::set<int> rubberBase;
    juce::Point<float> lastMouse;
    juce::ModifierKeys lastMods;
    // minimap (screen-space overlay, bottom right)
    juce::Rectangle<float> miniRect, miniWorld;
    juce::Image miniImg;                  // cached picture of the real modules (re-rendered a few times a second)
    juce::Rectangle<float> miniImgWorld;
    juce::uint32 miniImgTime = 0;
    int miniImgVersion = -1;
    void drawMinimap (juce::Graphics&);
    void moveDraggedTo (juce::Point<float> world, juce::ModifierKeys mods);
    void minimapJump (juce::Point<float> screen);
public:
    bool leftDragPans = true;      // left-drag on empty canvas pans (Shift / Ctrl + drag = selection box)
    bool showMinimap = true;
    std::function<void()> onMinimapToggled;
    std::vector<int> getSelectedModuleIds() const { return { selected.begin(), selected.end() }; }   // F1 contextual help    // persisted by the editor (Options > Grid > Show Minimap)
    int minimapRenders = 0;        // for tests
    uint64_t lastSig = 0; int idleFrames = 0;   // skip repaints while nothing on screen changes
    uint64_t lastStructure = 0; double lastLiveMs = 0.0;
    std::map<int, uint64_t> liveSig;               // per module: last live signature
    std::map<int, int> cableLvl;                   // per cable: last drawn level step
    std::set<int> animatedIds;                     // modules whose face animates on its own
};

} // namespace sgui
