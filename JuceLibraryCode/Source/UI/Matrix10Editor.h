// =============================================================================
//  Open Grid - Matrix 10 full-screen editor
//
//   MATRIX     10 x 10 grid: row = modulator, column = what it modulates. Drag a
//              cell up / down (Shift = fine), double-click = on / off, right-click
//              = values. Column headers pick how each operator is modulated
//              (PM / FM / AM / Ring / PD). The OUT column is each operator's level
//              in the output. Below the diagonal = same sample, above = one
//              sample later (feedback paths), diagonal = self feedback.
//   NETWORK    the same matrix drawn as a graph; click an operator to edit it,
//              drag from one operator to another to connect them, drag to the
//              centre to send it to the output.
//   OPERATOR   ratio / fixed frequency, wave, mode, level, envelope.
//   SEED       Plant grows a sound from the seed number in a style, Grow makes six
//              offspring of the current sound (click one to hear it, Back returns).
//   OUTPUT     a rendered snapshot of the real module: waveform and spectrum.
//   A / B      edit matrix A or B; Morph glides between them.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGMatrix10.h"

namespace sgui
{
inline juce::Colour m10OpColour (int o) { float h = 0.47f + (float) o * 0.1f; h -= std::floor (h); return juce::Colour::fromHSV (h, 0.55f, 0.97f, 1.0f); }

// mini matrix (module face and offspring tiles). vals == nullptr: read the node's matrix A
inline void drawMatrix10Mini (juce::Graphics& g, juce::Rectangle<float> r, const sg::Node* node, const std::vector<float>* vals = nullptr)
{
    using namespace sg::m10;
    auto cellAt = [&] (int s, int d) -> float
    {
        const int ip = cellParam (s, d);
        if (vals != nullptr) return ip < (int) vals->size() ? (*vals)[(size_t) ip] : 0.0f;
        return node != nullptr && ip < node->numParams() ? node->p (ip) : 0.0f;
    };
    auto outAt = [&] (int o) -> float
    {
        const int ip = opParam (o, oOut);
        if (vals != nullptr) return ip < (int) vals->size() ? (*vals)[(size_t) ip] : 0.0f;
        return node != nullptr && ip < node->numParams() ? node->p (ip) : 0.0f;
    };
    const float side = std::min (r.getHeight(), r.getWidth() / 1.15f);
    auto sq = juce::Rectangle<float> (side * 1.1f, side).withCentre (r.getCentre());
    const float cs = side / (float) kOps;
    for (int s = 0; s < kOps; ++s)
        for (int d = 0; d <= kOps; ++d)
        {
            const float x = sq.getX() + (float) d * cs + (d == kOps ? cs * 0.1f : 0.0f), y = sq.getY() + (float) s * cs;
            const auto cell = juce::Rectangle<float> (x, y, cs, cs).reduced (std::max (0.4f, cs * 0.08f));
            const float v = d == kOps ? (s < kOps ? outAt (s) : 0.0f) : cellAt (s, d);
            g.setColour (d == s ? juce::Colour (0xff2a2f3c) : juce::Colour (0xff181c25));
            g.fillRect (cell);
            if (v != 0.0f)
            {
                const auto c = d == kOps ? juce::Colour (0xffe9edf3) : (v > 0.0f ? m10OpColour (s) : juce::Colour (0xffff8a5c));
                g.setColour (c.withAlpha (0.35f + 0.65f * std::min (1.0f, std::abs (v))));
                const float k = 0.35f + 0.65f * std::sqrt (std::min (1.0f, std::abs (v)));
                g.fillRect (cell.withSizeKeepingCentre (cell.getWidth() * k, cell.getHeight() * k));
            }
        }
}

class Matrix10Editor : public juce::Component, private juce::Timer
{
public:
    explicit Matrix10Editor (SpectraGridProcessor& p);
    ~Matrix10Editor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    juce::TextButton auditionButton { "Audition" };

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void refreshAtDisplayRate()
    {
        const double t = juce::Time::getMillisecondCounterHiRes();
        if (t - lastFrameMs < 15.0) return;
        lastFrameMs = t;
        timerCallback();
    }

    // public for tests
    int selectedOperator() const noexcept { return selOp; }
    void selectOperator (int o);
    bool editingB() const noexcept { return editB; }
    void setCell (int src, int dst, float v, bool undo = true);
    float cellValue (int src, int dst) const;
    void applyAlgorithm (int index, bool toB);
    void plant();
    void grow();
    bool applyOffspring (int k);
    void renderPreviewNow();
    const std::vector<float>& previewSpectrum() const noexcept { return prevSpec; }

private:
    struct Control
    {
        int param = -1, opK = -1;                 // opK >= 0: a parameter of the selected operator
        juce::String name;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ComboBox> combo;
        juce::Rectangle<int> labelArea;
        bool dragging = false;
    };
    void timerCallback() override;
    std::shared_ptr<sg::Node> node() const;
    sg::Matrix10Node* m10() const;
    int indexOf (const Control& c) const noexcept { return c.opK >= 0 ? sg::m10::opParam (selOp, c.opK) : c.param; }
    Control& add (std::vector<std::unique_ptr<Control>>& list, int param, int opK, const juce::String& name);
    void build (Control& c, const sg::ParamSpec& ps);
    void syncControls (bool force);
    void layoutRow (std::vector<std::unique_ptr<Control>>& list, std::vector<int> which, juce::Rectangle<int> area, int cellW);
    void setParamUndo (int index, float v, const juce::String& what);
    std::vector<float> readCore() const;
    void writeCore (const std::vector<float>& v, int from, const juce::String& what);
    float snapRatioValue (float v) const;

    // matrix geometry
    juce::Rectangle<float> cellRect (int src, int dst) const;     // dst == kOps: OUT column
    bool cellAt (juce::Point<float> p, int& src, int& dst) const;
    juce::Rectangle<float> headerRect (int dst) const;
    juce::Rectangle<float> rowLabelRect (int src) const;
    // network geometry
    juce::Point<float> netPos (int o) const;
    float netRadius() const;
    int netHit (juce::Point<float> p) const;                    // operator, kOps = OUT centre, -1 none
    juce::Rectangle<float> opTabRect (int o) const;
    juce::Rectangle<float> offspringRect (int k) const;
    juce::Rectangle<float> keyRect (int k) const;

    void drawMatrix (juce::Graphics&);
    void drawNetwork (juce::Graphics&);
    void drawOperator (juce::Graphics&);
    void drawSeed (juce::Graphics&);
    void drawPreview (juce::Graphics&);
    void showCellMenu (int src, int dst);
    void showModeMenu (int dst);
    void showAlgorithmMenu();
    uint64_t paramSignature() const;

    SpectraGridProcessor& proc;
    int nodeId = -1;
    int selOp = 0;
    bool editB = false, snapRatios = true;
    double lastFrameMs = 0.0;
    std::vector<std::unique_ptr<Control>> globals, opCtl, seedCtl;
    juce::TextButton closeBtn { "Close" }, algoBtn { "Algorithms" }, editABtn { "Edit A" }, editBBtn { "Edit B" }, copyBtn { "A > B" }, swapBtn { "Swap A/B" },
                     clearBtn { "Clear" }, plantBtn { "Plant" }, newSeedBtn { "New seed" }, growBtn { "Grow" }, backBtn { "Back" }, snapBtn { "Snap ratios" };
    juce::Rectangle<int> topArea, matrixArea, netArea, opArea, seedArea, previewArea, globalArea;
    juce::Rectangle<int> envArea;
    // matrix layout
    float gx = 0, gy = 0, cs = 20;
    // interaction
    int dragSrc = -1, dragDst = -1; float dragStartY = 0, dragStartV = 0; bool undoPushed = false;
    int hoverSrc = -1, hoverDst = -1;
    int linkFrom = -1; juce::Point<float> linkPos;
    // seed / offspring
    std::vector<std::vector<float>> kids;
    std::vector<float> parent;
    int kidShown = -1;
    uint32_t growCounter = 1;
    // output preview
    std::vector<float> prevWave, prevSpec;
    uint64_t prevSig = 0; double prevChangedMs = 0.0; bool prevDirty = true;
    int prevKey = 60; float prevF0 = 261.6f;
    uint64_t liveSig = 0;
};
} // namespace sgui
