// =============================================================================
//  Spectra Grid - module editors: curve (MSEG / LFO / spectral), sampler,
//  resynth, spectral filter response; shared overlay + audio file loader
// =============================================================================
#pragma once
#include "Theme.h"
#include <array>
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGCurve.h"
#include "ParamPanel.h"
#include "ModuleInsights.h"
namespace sg { struct SampleData; }   // v57: drawSampleWave

namespace sgui
{
struct LoadedAudio { std::vector<float> l, r; float sampleRate = 48000; juce::String name; bool ok = false; double metaTempo = 0.0;
                     std::vector<double> warpCues; };   // v29.24: warp markers embedded by an Open Grid render (cue points, samples)
LoadedAudio loadAudioFile (const juce::File& f, double maxSeconds);
bool isAudioFile (const juce::String& path);
// loads a dropped / chosen file into a module that accepts audio (sampler, resynth, granular, wavetable)
bool loadFileIntoNode (SpectraGridProcessor& proc, int nodeId, const juce::File& f);
// v36 per-module randomisation (engine: Core/SGRandomize.h). State per module: amount, smart ranges, seed, locks,
// and the states before / after the last random step (for Morph). All steps are undoable.
RandomState& randomStateFor (SpectraGridProcessor& proc, int nodeId);
bool randomizeModuleParams (SpectraGridProcessor& proc, int nodeId, bool newSeed = true);
bool morphRandom (SpectraGridProcessor& proc, int nodeId, float t);
void showRandomMenu (SpectraGridProcessor& proc, int nodeId, juce::Component* target, std::function<void()> onChange);
// a TextButton whose right-click / shift-click opens the random menu instead of randomising
struct RandomButton : juce::TextButton
{
    std::function<void (bool menu)> onPress;
    using juce::TextButton::TextButton;
    void clicked (const juce::ModifierKeys& m) override { if (onPress) onPress (m.isPopupMenu() || m.isShiftDown()); }
};
// v33: oscillators that take a cycle (drawn wave, spectral source, additive frame) also take a dropped sample:
// it is resynthesised into one clean single cycle (sg::cycle::extractSingleCycle)
bool nodeTakesCycle (sg::Node* node);
bool applyCycleToNode (sg::PatchNode& n, const std::vector<float>& cycle);     // patch lock held
// v77 additive: one cycle -> partial amplitudes (max 1) and phases (0..1 cycles) of harmonics 1..2048 (as many as the
// cycle's resolution holds: n samples give n/2 - 1 partials). a / ph are sized kMaxPartials + 1.
void cycleToPartials (const std::vector<float>& cycle, std::vector<float>& a, std::vector<float>& ph);
// the raw cycle of a partial set (n = power of two), and its peak
std::vector<float> partialsToCycle (const std::vector<float>& a, const std::vector<float>& ph, int n, float& peak);
// apply only what was drawn: the difference drawn - seed (seed = the cycle the drawing started from, peak-normalised by
// seedPeak) changes the partials; partials the stroke does not touch keep their exact values, up to partial 2048
void applyCycleEdit (const std::vector<float>& seed, const std::vector<float>& drawn, float seedPeak, std::vector<float>& a, std::vector<float>& ph);
juce::String lastAudioLoadInfo();                                                  // what the last loadFileIntoNode did
bool nodeAcceptsAudio (SpectraGridProcessor& proc, int nodeId);
// v16.9: images (png, jpg, gif, bmp) for Resynth X; loads a sound or an image into Resynth X (slot A or the morph target B)
bool isImageFile (const juce::String& path);
bool isNeuralModelFile (const juce::String& path);                                  // v44: .ognn (Neural Voice)
// v46: Mod Matrix - choose any knob of the patch as the destination of a slot (menu); makes / reuses the cable
void pickModMatrixDestination (SpectraGridProcessor& proc, sg::Node& matrix, int slot);
bool loadIntoResynthX (SpectraGridProcessor& proc, int nodeId, const juce::File& f, bool slotB);
// image -> brightness / pan (red = left, green = right) rows, row 0 = top
bool imageToSpectrogram (const juce::Image& img, int& w, int& h, std::vector<float>& lum, std::vector<float>& pan);

// Mini browser of MODULE PRESETS (one module's settings: every knob + its drawn data), opened from the module
// header's preset button or the Inspector. Click a preset to preview it (graph / waveform where the module has
// one, plus what differs from the default), double-click or Load to apply it; name + Save stores the current state.
// Files: <user app data>/SpectraGrid/ModulePresets/<module id>/<name>.ogmod (XML).
class ModuleQuickBrowser : public juce::Component,
                           private juce::ListBoxModel
{
public:
    explicit ModuleQuickBrowser (SpectraGridProcessor&);
    ~ModuleQuickBrowser() override;
    std::function<void (const std::string&)> onAdd;          // (unused, kept for older wiring)
    std::function<void()> onClose;
    std::function<void()> onApplied;                          // a preset was loaded into the module
    void openFor (int nodeId);
    int contextNode() const noexcept { return contextNodeId; }
    bool keyPressed (const juce::KeyPress&) override;
    void paint (juce::Graphics&) override;
    void resized() override;
    static juce::File presetRoot();
private:
    struct Entry { juce::String name; juce::File file; bool factory = false; juce::String category; };   // v38: category = subfolder
    void rebuild (const juce::String& select = {});
    void close();
    juce::File folder() const;
    bool readPreset (const Entry&, std::vector<std::pair<std::string, float>>& params, sg::ExtraData& extra) const;
    void buildPreview();
    void applySelected();
    void saveCurrent();
    void deleteSelected();
    void renameRow (int row);                                  // v38
    void showRowMenu (int row);
    void listBoxItemClicked (int, const juce::MouseEvent&) override;
    int getNumRows() override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    void deleteKeyPressed (int) override { deleteSelected(); }      // v29.27: the list itself gets Delete first
    void drawVisual (juce::Graphics&, juce::Rectangle<float>);
    juce::String formatParam (int index, float v) const;
    ZoomListBox list { "Module presets", this };
    float textScale = 1.0f;                                  // v35: Ctrl + wheel
    void zoomText (float d) { textScale = zoomStep (textScale, d); list.setRowHeight (juce::roundToInt (28.0f * textScale)); list.updateContent(); repaint(); }
public:
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    { if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && wheelOf (d) != 0.0f) zoomText (wheelOf (d)); else juce::Component::mouseWheelMove (e, d); }
private:
    juce::TextEditor nameBox;
    juce::TextButton saveButton { "Save" }, loadButton { "Load" }, deleteButton { "Delete" }, folderButton { "Folder" }, closeButton { "x" };
    RandomButton randomButton { "Random" };                   // v36: click = random, right-click = amount / locks / seed / morph
    void randomizeModule();
    std::vector<Entry> entries;
    mutable bool lastSparse = false;                          // v39: the last read preset lists only non-default values
    std::unique_ptr<sg::Node> preview;                        // a private instance holding the selected preset
    std::vector<float> previewWave;                           // oscillators without a graph: two rendered cycles
    juce::StringArray diffs;                                  // "Cutoff: 1.2 kHz" lines (differs from default)
    std::string typeId; juce::String moduleName; sg::Category cat = sg::Category::Util;
    int contextNodeId = -1;
    SpectraGridProcessor& proc;
};

//------------------------------------------------------------------------------
class CurveEditor : public juce::Component
{
public:
    CurveEditor();
    void setCurve (const sg::Curve& c) { curve = c; repaint(); }
    const sg::Curve& getCurve() const noexcept { return curve; }
    void setLoop (bool show, float s, float e) { showLoop = show; loopS = s; loopE = e; repaint(); }
    void setPlayhead (float p) { if (std::abs (p - playhead) > 1e-4f) { playhead = p; repaint(); } }
    void setBipolar (bool b) { bipolar = b; repaint(); }
    void setXLabel (const juce::String& s) { xLabel = s; }
    std::function<void()> onChange;
    std::function<void (float, float)> onLoopChange;
    int gridX = 16, gridY = 8;
    bool snap = true, pencil = false;
    bool freehand = false;                       // draw mode: the curve follows the mouse
    void smoothDrawing();
    juce::Colour colour { col::accent };

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
private:
    juce::Rectangle<float> area() const { return getLocalBounds().toFloat().reduced (14.0f, 18.0f).withTrimmedTop (6.0f); }
    juce::Point<float> toPx (float x, float y) const { auto a = area(); return { a.getX() + x * a.getWidth(), a.getBottom() - y * a.getHeight() }; }
    juce::Point<float> toVal (juce::Point<float> p) const { auto a = area(); return { (p.x - a.getX()) / a.getWidth(), (a.getBottom() - p.y) / a.getHeight() }; }
    float snapX (float x, bool s) const { return s ? std::round (x * (float) gridX) / (float) gridX : x; }
    float snapY (float y, bool s) const { return s ? std::round (y * (float) gridY) / (float) gridY : y; }
    int hitPoint (juce::Point<float> p) const;
    int hitHandle (juce::Point<float> p) const;
    void pencilAt (juce::Point<float> p);
    void freehandTo (juce::Point<float> p);
    juce::Point<float> lastDraw;
    sg::Curve curve;
    int dragPoint = -1, dragHandle = -1, dragLoop = -1, hoverPoint = -1, hoverHandle = -1;
    float handleStartCurve = 0, dragStartY = 0;
    bool showLoop = false, bipolar = false;
    float loopS = 0.3f, loopE = 0.7f, playhead = -1.0f;
    juce::String xLabel { "time" };
};

//------------------------------------------------------------------------------
class ModuleEditorOverlay : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit ModuleEditorOverlay (SpectraGridProcessor& p);
    ~ModuleEditorOverlay() override;
    bool open (int nodeId);            // returns false if the node has no overlay editor
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    // v26: the display-rate hook runs the update at most ~60 x / s (it used to run on every monitor frame)
    void refreshAtDisplayRate()
    {
        const double t = juce::Time::getMillisecondCounterHiRes();
        if (t - lastFrameMs < 15.0) return;
        lastFrameMs = t;
        timerCallback();
    }
    // drop audio files on the editor (sampler, resynth, granular sample editor)
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dropHover = false; repaint(); }
    void filesDropped (const juce::StringArray&, int, int) override;
private:
    bool dropHover = false;
    int editorBodyTop = 54;
    int editorHeaderHeight = 34;
    juce::Rectangle<int> curveWorkspace() const;
    void timerCallback() override;
    void pushCurve();
    void loadAudio();
    void loadAudioB();
    juce::Rectangle<float> waveArea() const;
    void drawSampler (juce::Graphics&);
    void drawGranular (juce::Graphics&);
    void drawResynth (juce::Graphics&);
    void drawResponse (juce::Graphics&, juce::Rectangle<float>);
    void drawFilterPreview (juce::Graphics&);
    juce::Rectangle<int> filterPreviewArea() const;
    bool showFilterPreview = false;
    // full-screen view for modules without a dedicated editor: the module's graph (or its scope) + a live output monitor
    bool showHero = false, heroAudio = false;
    std::array<float, 360> heroHist {};
    int heroHistN = 0, heroHistPos = 0;
    double heroLastMs = 0.0;
    juce::Rectangle<float> heroArea() const;
    void drawHero (juce::Graphics&);
    // v33: interactive function graph (Math modules) and spectrum preview (generators / effects)
    insight::FunctionPlot fnPlot;
    insight::SpectrumPreview specPreview;
    void layoutInsights();
    float filterPreviewRate = 0.0f;
    std::vector<float> filterPreviewParams;
    std::vector<std::vector<float>> filterPreviewCurves;
    // Spectral Filter: free drawing on the response view
    juce::Rectangle<float> responsePanel() const;
    juce::Rectangle<float> responsePlot() const { return responsePanel().reduced (10.0f, 14.0f); }
    void drawOnResponse (juce::Point<float> p, bool start);
    void applyDrawOp (int op);            // 1 smooth, 2 reset
    juce::TextButton drawFilterBtn { "Draw: Filter" }, drawRezBtn { "Draw: Rez" }, drawOpsBtn { "Drawn curve" };
    bool drawRez = false, drawingResponse = false;
    std::vector<float> drawVals;          // 129 samples of the curve being drawn
    float lastDrawCx = -1.0f, lastDrawV = 0.0f;
public:
    // for tests
    void auditLayout(juce::XmlElement& result, juce::Rectangle<int>* plot=nullptr) const;
    void auditStepBindings(juce::XmlElement& test);
    juce::Rectangle<float> responseArea() const { return responsePlot(); }
    void setDrawRez (bool r) { drawRez = r; drawFilterBtn.setToggleState (! r, juce::dontSendNotification); drawRezBtn.setToggleState (r, juce::dontSendNotification); }
private:

    SpectraGridProcessor& proc;
    int nodeId = -1;
    juce::String kind, title;
    CurveEditor curveEd;
    juce::ComboBox curveSel, gridBox;
    juce::TextButton presetBtn { "Presets" }, opsBtn { "Edit" }, snapBtn { "Snap" }, pencilBtn { "Pencil" },
                     loadBtn { "Load audio..." }, loadBBtn { "Load B..." }, clearBBtn { "Clear B" }, closeBtn { "Close" };
    bool curveDirty = false;
    int curveIndex = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Image specImage; const void* specFor = nullptr;
    juce::Image waveImage; const void* waveFor = nullptr; int waveW = 0;
    uint64_t waveSampleId = 0;
    int dragMarker = -1;
    int envelopeHandle = -1;
    bool compressorThresholdDragging = false;
    bool compressorRatioDragging = false;
    float compressorRatioStart = 0.0f;
    juce::TextButton compressorDelta { "Delta" };
    juce::Rectangle<float> compressorGraphArea() const;
    juce::Rectangle<float> compressorHistoryPlot() const;
    juce::Rectangle<float> compressorRatioLane() const;
    void drawCompressorHistory (juce::Graphics&, juce::Rectangle<float>);
    static constexpr size_t compressorHistorySize = 180;
    std::array<sg::Node::DynamicsMeter, compressorHistorySize> compressorHistory {};
    size_t compressorHistoryNext = 0, compressorHistoryCount = 0;
    double compressorHistoryTime = 0.0;
    void drawVocoder (juce::Graphics&);
    std::vector<float> vocoderSpecIn, vocoderSpecOut;     // v66 analyser behind the vocoder bands
    void drawSampleWave (juce::Graphics&, const sg::SampleData*, juce::Rectangle<float> area);
    // v51 Spectral Suppressor editor: big analyser with the per-band cut, draggable focus range
    void drawSuppressor (juce::Graphics&);
    juce::Rectangle<float> suppressorPlot() const;
    int suppressorDrag = -1;                                  // 0 = focus low, 1 = focus high
    // v51 compressor: static transfer curve with the live level dot
    juce::Rectangle<float> compressorTransferArea() const;
    void drawCompressorTransfer (juce::Graphics&, juce::Rectangle<float>);
    // v61 Pro EQ editor (ProEqLimiterEditor.inc) and Limiter editor
    std::shared_ptr<sg::Node> currentNode() const;
    void drawProEQ (juce::Graphics&);
    void drawLimiter (juce::Graphics&);
    juce::Rectangle<float> proEqPlot() const;
    float proEqX (float hz) const;
    float proEqHzAt (float x) const;
    float proEqY (float db) const;
    float proEqDbAt (float y) const;
    juce::Point<float> proEqNodePos (const sg::Node&, int band) const;
    int proEqHit (juce::Point<float>) const;
    void proEqSelect (int band);
    void proEqSetParam (int index, float value);
    void proEqUpdateSpectrum();
    bool proEqMouseDown (const juce::MouseEvent&);
    bool proEqMouseDrag (const juce::MouseEvent&);
    void proEqMouseUp();
    bool proEqDoubleClick (const juce::MouseEvent&);
    bool proEqWheel (const juce::MouseEvent&, const juce::MouseWheelDetails&);
    void proEqMouseMove (const juce::MouseEvent&);
    int proEqSel = -1, proEqDrag = -1, proEqHover = -1;
    bool proEqListenHeld = false;
    bool proEqBoxSelecting = false;
    juce::Point<float> proEqBoxStart, proEqBoxEnd;
    std::array<bool, 30> proEqSelected {};
    std::array<float, 30> proEqStartFreq {}, proEqStartGain {};
    juce::Rectangle<float> proEqListenRect;
    juce::Point<float> proEqCursor;
    bool proEqCursorValid = false;
    int proEqSmartType (float hz, float db) const;
    int proEqPeakAt (juce::Point<float>) const;
    int proEqCreate (float hz, float db, int type, float q);
    float proEqRange = 24.0f;
    double proEqLastFft = 0.0;
    bool proEqMatchCapture = false;
    size_t proEqMatchSequence = 0;
    int proEqMatchFrames = 0;
    std::array<double, 12> proEqMatchSource {}, proEqMatchReference {};
    std::vector<float> proEqSpecPre, proEqSpecPost, proEqSpecSidechain;
    std::vector<juce::Rectangle<float>> proEqChips;
    // v62 Transient Shaper editor (TransientEditor.inc)
    void drawTransient (juce::Graphics&);
    juce::Rectangle<float> transientShapeArea() const;
    juce::Rectangle<float> transientHistoryArea() const;
    float tsX (float ms) const;
    float tsMsAt (float x) const;
    float tsY (float db) const;
    juce::Point<float> tsHandle (const sg::Node&, int which) const;
    int tsHit (juce::Point<float>) const;
    bool transientMouseDown (const juce::MouseEvent&);
    bool transientMouseDrag (const juce::MouseEvent&);
    void transientMouseMove (const juce::MouseEvent&);
    bool transientDoubleClick (const juce::MouseEvent&);
    int transientDrag = -1, transientHover = -1;
    juce::Rectangle<float> vocoderBandPlot() const;
    void editVocoderBands (juce::Point<float>, bool reset);
    juce::TextButton vocoderDepth { "Edit Band Mod Depth" };
    bool editingVocoderBands = false;
    int lastVocoderBand = -1;
    float lastVocoderValue = 0.0f;
    void updateDelayControls (const sg::Node&);
    juce::Point<float> compressorThresholdDragStart;
    float compressorThresholdStart = -18.0f;
    juce::Rectangle<float> envelopeGraphArea() const;
    juce::Rectangle<float> stepArea() const;
    void drawSteps (juce::Graphics&);
    void editSteps (juce::Point<float>, bool start, bool erase);
    bool testingSteps=false;
    juce::ComboBox stepCountBox, stepRateBox, stepClockBox;
    int stepLane = 0, previousDrawStep = -1;
    float previousDrawValue = 0.0f;
    bool stepErase = false;
    // sampler: parameters (play / region / warp) and the BPM tools
    std::unique_ptr<ParamPanel> samplerParams;
    std::unique_ptr<ParamPanel> granularParams;
    std::unique_ptr<ParamPanel> juceDspParams;
    std::unique_ptr<ParamPanel> envelopeParams;
    std::unique_ptr<ParamPanel> genericParams;
    juce::TextButton bpmDouble { "x2" }, bpmHalf { "/2" }, bpmAuto { "Sample BPM" }, rootBtn { "Detect root" }, onsetSnapBtn { "Snap: attacks" }, samplePencilBtn { "Pencil" };
    juce::TextButton autoWarpBtn { "Auto warp" };              // warp markers on the detected attacks (right-click: clear)
    uint64_t autoWarpSample = 0;                              // sample that already got its automatic markers
    int placeAutoWarpMarkers (bool force, bool withUndo = true);   // returns the number of markers placed
    double samplerSourceBpm (sg::Node& node);
    void setupSamplerGroups (int id);
    int shownSamplerWarp = -1;
    juce::Slider markerDensity { juce::Slider::LinearBar, juce::Slider::TextBoxLeft };   // v48: share of attacks that get a marker
    bool densityUndoPushed = false;
    juce::Rectangle<float> badgeBpm, badgeKey, badgeFormant;   // v54: tempo / key / formant badges in the top button row
    // v48 live formant view: the sample's average spectrum (log bands), computed once per sample
    std::vector<float> formantSpectrum; uint64_t formantSpectrumFor = 0;
    std::unique_ptr<juce::Component> melodya;
    juce::File transcribedMidi;
    std::weak_ptr<const sg::SampleData> transcribedSource;
    unsigned transcriptionGeneration = 0;
    bool transcriptionBusy = false;
    juce::TextButton transcribeTab { "Transcribe to MIDI" };
    juce::TextButton sampleRenderBtn { "Render / Drag" };
    juce::File renderedSamplerFile;
    bool samplerRenderBusy = false;
    juce::ToggleButton samplerMetro { "Metro" };
    juce::Slider samplerMetroVol { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> samplerMetroAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> samplerMetroVolAttach;
    juce::TextButton samplePlayBtn { "Play" }, sampleInfiniteBtn { "Loop preview" };
    // v29.23: drag-out has to start while the mouse button is held (a drag gesture); it was started from the click
    // (after release), which the OS ignores - dragging the rendered (warped) WAV did nothing
    struct DragStarter : juce::MouseListener
    {
        std::function<void()> onDrag; bool fired = false;
        void mouseDown (const juce::MouseEvent&) override { fired = false; }
        void mouseDrag (const juce::MouseEvent& e) override { if (! fired && e.getDistanceFromDragStart() > 5 && onDrag) { fired = true; onDrag(); } }
    } renderDrag, midiDrag;
    // pencil: draw on the sample (top lane = left, bottom = right, Alt = both); applied on mouse up (undoable)
    std::vector<juce::Point<float>> pencilStroke;
    bool pencilDrag = false; int pencilLane = 0;
    bool granularScrub = false, granularSourceOverride = false;
    int granularOriginalSource = 0;
    void commitPencil();
    int lastWarpState = -1;
    float sampleZoom = 1.0f, sampleViewStart = 0.0f;
    int auditionNote = -1;
    double lastFrameMs = 0.0; uint64_t liveSig = 0;    // v26: repaint only when something shown changed
    bool infinitePreview = false, loopPreviewOverride = false;
    int originalLoopMode = 0;
    uint32_t previewStarted = 0;
    float cachedWaveZoom = -1.0f, cachedWaveStart = -1.0f;
    void setSampleBpm (double bpm);
    void stopSamplerPreview();
    float samplePositionAtX (float x) const;
    float sampleXAtPosition (float position, juce::Rectangle<float> area) const;
public:
    ParamPanel* samplerPanel() const { return samplerParams.get(); }    // tests
    juce::Rectangle<float> sampleWaveArea() const { return waveArea(); }
};

} // namespace sgui
