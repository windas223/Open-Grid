// =============================================================================
//  Spectra Grid - Resynth X full-window editor (see ResynthXEditor.h)
// =============================================================================
#include <cstring>
#include "ResynthXEditor.h"
#include "ModuleEditors.h"

namespace sgui
{
using RXN = sg::ResynthXNode;
namespace rx = sg::rx;

ResynthXEditor::ResynthXEditor (SpectraGridProcessor& p) : proc (p), panel (p)
{
    panelView.setViewedComponent (&panel, false);
    panelView.setScrollBarsShown (true, false);
    panelView.setScrollBarThickness (8);
    addAndMakeVisible (panelView);
    for (auto* b : { &loadBtn, &loadBBtn, &clearBBtn, &retrainBtn, &closeBtn, &posTool, &loopTool, &loopAll, &partView, &specView, &freezeBtn, &auditionBtn })
        addAndMakeVisible (*b);
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    loadBtn.onClick = [this] { chooseFile (false); };
    loadBBtn.onClick = [this] { chooseFile (true); };
    loadBtn.setTooltip ("Load a sound (wav, aiff, flac, ogg, mp3) or an image (png, jpg, gif, bmp) - or drop one anywhere on this editor");
    loadBBtn.setTooltip ("Load the morph target B (sound or image) - or drop it on the B strip / hold Shift while dropping");
    clearBBtn.onClick = [this]
    {
        std::shared_ptr<sg::Node> keep;
        if (auto* r = rx (keep)) { proc.pushUndo ("clear B"); r->clearB(); }
        repaint();
    };
    retrainBtn.setTooltip ("Train the neural net again from scratch (it learns automatically after every load)");
    retrainBtn.onClick = [this]
    {
        std::shared_ptr<sg::Node> keep;
        if (auto* r = rx (keep)) r->retrain();
        repaint();
    };
    for (auto* b : { &posTool, &loopTool }) { b->setClickingTogglesState (true); b->setRadioGroupId (711); }
    for (auto* b : { &partView, &specView, &lutView }) { b->setClickingTogglesState (true); b->setRadioGroupId (712); }
    // v29.10 spectral LUT view
    addAndMakeVisible (lutView);
    addChildComponent (lutEd);
    lutView.setTooltip ("Spectral LUT: paint how each partial's gain and pitch depend on its frequency and level");
    lutView.onClick = [this] { setView (View::Lut); };
    lutEd.getNode = [this] () -> sg::ResynthXNode* { lutKeep = nodePtr(); return dynamic_cast<sg::ResynthXNode*> (lutKeep.get()); };
    lutEd.currentPreset = [this] { auto n = nodePtr(); return n ? n->pi (sg::ResynthXNode::pLut) : 0; };
    lutEd.beforeEdit = [this] { proc.pushUndo ("spectral LUT"); };
    lutEd.selectCustom = [this]
    {
        if (auto n = nodePtr())
            if (n->pi (sg::ResynthXNode::pLut) != sg::rx::kLutPresets - 1) { n->setParam (sg::ResynthXNode::pLut, (float) (sg::rx::kLutPresets - 1)); panel.repaint(); }
    };
    posTool.setToggleState (true, juce::dontSendNotification);
    partView.setToggleState (true, juce::dontSendNotification);
    posTool.onClick = [this] { setTool (Tool::Position); };
    loopTool.onClick = [this] { setTool (Tool::Loop); };
    // v29.30 spectral painting (plays through Synthesis = OG Model, switched on by the first stroke)
    paintTool.onClick = [this] { setTool (Tool::Paint); };
    eraseTool.onClick = [this] { setTool (Tool::Erase); };
    paintTool.setTooltip ("Paint on the picture: turn that time / frequency region down (Alt: up). Plays through Synthesis = OG Model");
    eraseTool.setTooltip ("Erase the painted time / frequency region from the sound");
    clearPaint.onClick = [this]
    {
        std::shared_ptr<sg::Node> keep;
        if (auto* r = rx (keep)) { proc.pushUndo ("clear paint"); r->setPaint ({}); paintSig = -1; repaint(); }
    };
    for (auto* b : { &paintTool, &eraseTool, &clearPaint }) addAndMakeVisible (*b);
    partView.onClick = [this] { setView (View::Partials); };
    specView.onClick = [this] { setView (View::Spectrogram); };
    posTool.setTooltip ("Click / drag on the picture: start point (Scan mode: the scan position)");
    loopTool.setTooltip ("Drag across the picture: loop region (switches Playback to Loop)");
    loopAll.onClick = [this]
    {
        if (auto n = nodePtr()) { proc.pushUndo ("loop"); n->setParam (RXN::pLoopStart, 0.0f); n->setParam (RXN::pLoopEnd, 1.0f); }
        repaint();
    };
    freezeBtn.setClickingTogglesState (true);
    freezeBtn.setTooltip ("Freeze: stop at the current frame (Speed 0); release to restore the speed");
    freezeBtn.onClick = [this]
    {
        auto n = nodePtr();
        if (n == nullptr) return;
        proc.pushUndo ("freeze");
        if (! frozen) { speedBeforeFreeze = n->p (RXN::pSpeed); if (speedBeforeFreeze == 0.0f) speedBeforeFreeze = 1.0f; n->setParam (RXN::pSpeed, 0.0f); frozen = true; }
        else { n->setParam (RXN::pSpeed, speedBeforeFreeze); frozen = false; }
        freezeBtn.setToggleState (frozen, juce::dontSendNotification);
    };
    auditionBtn.setTooltip ("Click: play C4 through the whole patch for 2 s - hold to keep playing");
    auditionBtn.onStateChange = [this]
    {
        const bool down = auditionBtn.isDown();
        if (down && auditionNote < 0)
        {
            auditionNote = 60;
            proc.keyboardState.noteOn (1, auditionNote, 0.8f);
            auditionStartMs (&auditionBtn) = juce::Time::getMillisecondCounter();
            const auto press = ++auditionPress;
            juce::Component::SafePointer<ResynthXEditor> safe (this);
            juce::Timer::callAfterDelay ((int) kAuditionMs, [safe, press]
            {
                if (safe == nullptr || safe->auditionPress != press || safe->auditionNote < 0) return;
                if (safe->auditionBtn.isDown()) return;          // still held: plays until release
                safe->proc.keyboardState.noteOff (1, safe->auditionNote, 0.0f);
                safe->auditionNote = -1;
            });
        }
        else if (! down && auditionNote >= 0 && auditionMayStop (&auditionBtn)) { proc.keyboardState.noteOff (1, auditionNote, 0.0f); auditionNote = -1; }   // a short click keeps playing to 2 s
    };
    startTimerHz (30);
}

ResynthXEditor::~ResynthXEditor() { if (auditionNote >= 0) proc.keyboardState.noteOff (1, auditionNote, 0.0f); }

std::shared_ptr<sg::Node> ResynthXEditor::nodePtr() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}

sg::ResynthXNode* ResynthXEditor::rx (std::shared_ptr<sg::Node>& keep) const
{
    keep = nodePtr();
    return dynamic_cast<RXN*> (keep.get());
}

bool ResynthXEditor::open (int id)
{
    nodeId = id;
    std::shared_ptr<sg::Node> keep;
    if (rx (keep) == nullptr) { nodeId = -1; return false; }
    const juce::Colour cPlay (0xfffeca57), cPitch (0xff7bdcff), cTone (0xff5ee8d2), cNet (0xffb48ead), cOut (0xffff7b72);
    panel.setNode (id, {
        { "Playback", { RXN::pPosition, RXN::pSpeed, RXN::pPlay, RXN::pLoopStart, RXN::pLoopEnd, RXN::pLoopFade }, cPlay },
        { "Pitch & formant", { RXN::pTune, RXN::pFine, RXN::pRoot, RXN::pPitchTrack, RXN::pFormant, RXN::pFShift }, cPitch },
        { "Oscillator engine", { RXN::pSynthesis, RXN::pPartials }, cTone },
        { "Partials / noisiness / transients", { RXN::pTonal, RXN::pNoise, RXN::pTrans, RXN::pBright, RXN::pLock, RXN::pStretch, RXN::pBlur }, cTone },
        { "Neural net & morph", { RXN::pNeural, RXN::pLatX, RXN::pLatY, RXN::pDrift, RXN::pMorph }, cNet },
        { "Unison & output", { RXN::pUnison, RXN::pDetune, RXN::pStereo, RXN::pAttack, RXN::pRelease, RXN::pLevel }, cOut } }, "spectra x");
    frozen = false;
    freezeBtn.setToggleState (false, juce::dontSendNotification);
    imgFor = bImgFor = nullptr;
    resized();
    repaint();
    return true;
}

void ResynthXEditor::setTool (Tool t)
{
    tool = t;
    posTool.setToggleState (t == Tool::Position, juce::dontSendNotification);
    loopTool.setToggleState (t == Tool::Loop, juce::dontSendNotification);
    paintTool.setToggleState (t == Tool::Paint, juce::dontSendNotification);
    eraseTool.setToggleState (t == Tool::Erase, juce::dontSendNotification);
    repaint();
}

// v29.30: one brush dab at a picture point. The picture's frequency axis is 30 Hz .. 18 kHz (log); the paint map's bands
// span the OG Model's 30 Hz .. 23.9 kHz (log)
void ResynthXEditor::paintAt (juce::Point<float> pt, bool erase, bool boost)
{
    std::shared_ptr<sg::Node> keep;
    auto* r = rx (keep);
    if (r == nullptr || ! specArea.contains (pt)) return;
    const float t = xToPos (pt.x);
    const float frac = 1.0f - (pt.y - specArea.getY()) / std::max (1.0f, specArea.getHeight());
    const float hz = 30.0f * std::pow (600.0f, juce::jlimit (0.0f, 1.0f, frac));
    const float band = std::log (hz / 30.0f) / std::log (23900.0f / 30.0f);
    auto pm = r->paintCopy();
    const float radT = 14.0f / std::max (1.0f, specArea.getWidth()), radB = 14.0f / std::max (1.0f, specArea.getHeight()) * std::log (600.0f) / std::log (23900.0f / 30.0f);
    pm.stroke (t, band, radT, radB, boost ? 1.5f : -3.0f, erase);
    r->setPaint (pm);
    if (r->pi (RXN::pSynthesis) != 2) r->setParam (RXN::pSynthesis, 2.0f);
    paintSig = -1;
}

void ResynthXEditor::setView (View v)
{
    view = v;
    partView.setToggleState (v == View::Partials, juce::dontSendNotification);
    specView.setToggleState (v == View::Spectrogram, juce::dontSendNotification);
    lutView.setToggleState (v == View::Lut, juce::dontSendNotification);
    lutEd.setVisible (v == View::Lut);
    repaint();
}

void ResynthXEditor::chooseFile (bool slotB)
{
    chooser = std::make_unique<juce::FileChooser> (slotB ? "Load morph target (B): sound or image" : "Load a sound or an image",
                                                   juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.png;*.jpg;*.jpeg;*.gif;*.bmp");
    const int id = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, id, slotB] (const juce::FileChooser& fc)
    {
        if (fc.getResult().existsAsFile()) { loadIntoResynthX (proc, id, fc.getResult(), slotB); repaint(); }
    });
}

bool ResynthXEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files) if (isAudioFile (f) || isImageFile (f)) return true;
    return false;
}

void ResynthXEditor::fileDragMove (const juce::StringArray&, int x, int y)
{
    const bool b = bArea.contains ((float) x, (float) y) || juce::ModifierKeys::getCurrentModifiers().isShiftDown();
    if (b != dropOnB || ! dropHover) { dropOnB = b; dropHover = true; repaint(); }
}

void ResynthXEditor::filesDropped (const juce::StringArray& files, int x, int y)
{
    const bool toB = bArea.contains ((float) x, (float) y) || juce::ModifierKeys::getCurrentModifiers().isShiftDown();
    dropHover = false;
    for (auto& f : files)
        if (isAudioFile (f) || isImageFile (f)) { loadIntoResynthX (proc, nodeId, juce::File (f), toB); break; }
    repaint();
}

void ResynthXEditor::resized()
{
    auto r = getLocalBounds().reduced (12);
    topArea = r.removeFromTop (40);
    auto t = topArea.withTrimmedLeft (150);
    closeBtn.setBounds (t.removeFromRight (70).reduced (0, 6)); t.removeFromRight (8);
    modulePresetsButton.setBounds (t.removeFromRight (120).reduced (0, 6));
    t.removeFromRight (6);
    auditionBtn.setBounds (t.removeFromRight (80).reduced (0, 6)); t.removeFromRight (12);
    loadBtn.setBounds (t.removeFromLeft (150).reduced (2, 6));
    loadBBtn.setBounds (t.removeFromLeft (84).reduced (2, 6));
    clearBBtn.setBounds (t.removeFromLeft (70).reduced (2, 6));
    retrainBtn.setBounds (t.removeFromLeft (96).reduced (2, 6));
    r.removeFromTop (4);
    toolArea = r.removeFromTop (34);
    auto tb = toolArea.withTrimmedLeft (52);
    posTool.setBounds (tb.removeFromLeft (80).reduced (2, 4));
    loopTool.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    loopAll.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    tb.removeFromLeft (14);
    freezeBtn.setBounds (tb.removeFromLeft (70).reduced (2, 4));
    tb.removeFromLeft (14);
    partView.setBounds (tb.removeFromLeft (84).reduced (2, 4));
    specView.setBounds (tb.removeFromLeft (104).reduced (2, 4));
    lutView.setBounds (tb.removeFromLeft (104).reduced (2, 4));
    tb.removeFromLeft (14);
    paintTool.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    eraseTool.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    clearPaint.setBounds (tb.removeFromLeft (92).reduced (2, 4));
    r.removeFromTop (6);
    const int pw = juce::jlimit (300, 480, r.getWidth() * 32 / 100);
    panel.cellW = juce::jmax (60, (pw - 12) / 5);
    auto right = r.removeFromRight (pw);
    const int latH = juce::jlimit (150, 280, right.getHeight() * 36 / 100);
    latArea = right.removeFromTop (latH).toFloat().reduced (0.0f, 2.0f);
    right.removeFromTop (8);
    panelView.setBounds (right);
    const int inner = right.getWidth() - 10;
    panel.setSize (inner, juce::jmax (right.getHeight(), panel.idealHeight (inner)));
    r.removeFromRight (10);
    auto rf = r.toFloat();
    infoArea = rf.removeFromBottom (18.0f);
    bArea = rf.removeFromBottom (juce::jlimit (54.0f, 96.0f, rf.getHeight() * 0.16f));
    rf.removeFromBottom (6.0f);
    specArea = rf;
    lutEd.setBounds (specArea.toNearestInt());
}

void ResynthXEditor::buildImages (const rx::Model& m, juce::Image& spec, juce::Image& parts)
{
    const int W = juce::jlimit (1, 1600, m.frames);
    spec = juce::Image (juce::Image::RGB, W, rx::S, true);
    for (int x = 0; x < W; ++x)
    {
        const int f = x * m.frames / W;
        for (int s = 0; s < rx::S; ++s)
        {
            const float v = m.spec[(size_t) f * rx::S + (size_t) s];
            spec.setPixelAt (x, rx::S - 1 - s, m.fromImage ? juce::Colour::fromHSV (0.12f, 0.15f, v, 1.0f)
                                                           : juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, std::pow (v, 1.3f), 1.0f));
        }
    }
    // partials: one dot per tracked partial per column, brightness = level (dB), on the same log-frequency axis
    const int H = 320;
    parts = juce::Image (juce::Image::ARGB, W, H, true);
    float mx = 1.0e-9f; for (float a : m.am) mx = std::max (mx, a);
    for (int x = 0; x < W; ++x)
    {
        const int f = x * m.frames / W;
        for (int k = 0; k < rx::K; ++k)
        {
            const float a = m.am[(size_t) f * rx::K + (size_t) k];
            if (a <= 0.0f) continue;
            const float hz = m.fr[(size_t) f * rx::K + (size_t) k];
            const float frac = std::log (juce::jmax (30.0f, hz) / 30.0f) / std::log (600.0f);
            const int y = H - 1 - juce::jlimit (0, H - 1, (int) (frac * (float) (H - 1)));
            const float v = juce::jlimit (0.0f, 1.0f, 1.0f + 20.0f * std::log10 (a / mx) / 66.0f);
            if (v <= 0.02f) continue;
            // colourful: the hue follows the pitch (red in the bass .. violet in the highs), brightness the level
            const auto c = juce::Colour::fromHSV (0.86f * juce::jlimit (0.0f, 1.0f, frac), 0.62f + 0.3f * v, 0.4f + 0.6f * v, 0.35f + 0.65f * v);
            parts.setPixelAt (x, y, c);
            if (y + 1 < H) parts.setPixelAt (x, y + 1, c.withMultipliedAlpha (0.5f));
        }
    }
}

float ResynthXEditor::xToPos (float x) const { return juce::jlimit (0.0f, 1.0f, (x - specArea.getX()) / specArea.getWidth()); }
float ResynthXEditor::posToX (float p) const { return specArea.getX() + p * specArea.getWidth(); }

juce::Point<float> ResynthXEditor::latToPx (float x, float y) const
{
    // the map spans +-3 standard deviations of the latent codes
    const auto a = latArea.reduced (8.0f).withTrimmedTop (16.0f);
    return { a.getCentreX() + juce::jlimit (-1.0f, 1.0f, x / 3.0f) * a.getWidth() * 0.5f, a.getCentreY() - juce::jlimit (-1.0f, 1.0f, y / 3.0f) * a.getHeight() * 0.5f };
}

void ResynthXEditor::setLatentFrom (juce::Point<float> p)
{
    auto n = nodePtr();
    if (n == nullptr) return;
    const auto a = latArea.reduced (8.0f).withTrimmedTop (16.0f);
    // the cross is the Latent X / Y offset (added to the playing frame's code); the knob range -1..1 = +-2 standard deviations
    const float px = (p.x - a.getCentreX()) / (a.getWidth() * 0.5f) * 3.0f, py = (a.getCentreY() - p.y) / (a.getHeight() * 0.5f) * 3.0f;
    n->setParam (RXN::pLatX, juce::jlimit (-1.0f, 1.0f, px / 2.0f));
    n->setParam (RXN::pLatY, juce::jlimit (-1.0f, 1.0f, py / 2.0f));
    if (n->p (RXN::pNeural) < 0.01f) n->setParam (RXN::pNeural, 1.0f);       // exploring the map makes no sound without the net
}

juce::String ResynthXEditor::statusText() const
{
    std::shared_ptr<sg::Node> keep;
    auto* r = rx (keep);
    if (r == nullptr) return {};
    const int st = r->stage();
    if (st == 1) return "analysing...";
    auto net = r->net();
    if (st == 2) return "neural net learning the timbre space... " + juce::String ((int) std::lround (r->progress() * 100.0f)) + " %";
    if (net && net->trained) return "neural net: " + juce::String (rx::Net::kParams) + " weights, " + juce::String (net->steps) + " steps, error " + juce::String (net->loss, 4);
    return r->modelA() ? "neural net: not trained" : "empty";
}

void ResynthXEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    std::shared_ptr<sg::Node> keep;
    auto* r = rx (keep);
    if (r == nullptr) return;
    const auto accent = categoryColour (r->spec.cat);
    g.setColour (accent); g.setFont (uiFont (19.0f, true));
    g.drawText (juce::String (r->spec.name).toUpperCase(), topArea.withWidth (180), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f, true));
    g.drawText ("TOOLS", toolArea.withWidth (50), juce::Justification::centredLeft);
    g.setColour (col::panel);
    g.fillRoundedRectangle (specArea, 6.0f); g.fillRoundedRectangle (bArea, 6.0f); g.fillRoundedRectangle (latArea, 6.0f);
    auto A = r->modelA(); auto B = r->modelB(); auto net = r->net();
    const int st = r->stage();
    // ---- main picture
    if (A == nullptr || A->frames == 0)
    {
        g.setColour (col::textDim); g.setFont (uiFont (15.0f));
        g.drawFittedText (st == 1 ? juce::String ("Analysing...")
                                  : juce::String ("Drop a sound or an image here (or Load sound / image...).\nSounds become up to 1200 tracked partials + noise + transients; "
                                                  "images are played like a spectrogram: x = time, y = pitch, brightness = level, red / green = left / right."),
                          specArea.reduced (30.0f).toNearestInt(), juce::Justification::centred, 4);
    }
    else
    {
        if (imgFor != A.get()) { buildImages (*A, specImg, partImg); imgFor = A.get(); }
        {
            juce::Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (specArea.toNearestInt());
            g.drawImage (specImg, specArea, juce::RectanglePlacement::stretchToFit);
            if (view == View::Partials)
            {
                g.setColour (juce::Colours::black.withAlpha (0.55f)); g.fillRect (specArea);
                g.setOpacity (1.0f);
                g.drawImage (partImg, specArea, juce::RectanglePlacement::stretchToFit);
            }
            // v29.30 the paint map: red = turned down / erased, green = turned up
            {
                const auto pm = r->paintCopy();
                if (! pm.empty())
                {
                    const int W = ::ogmodel::PaintMap::kCols, Hh = 160;
                    if (paintSig != 1 || paintImg.getWidth() != W)
                    {
                        paintImg = juce::Image (juce::Image::ARGB, W, Hh, true);
                        for (int y = 0; y < Hh; ++y)
                        {
                            const float frac = 1.0f - (float) y / (float) (Hh - 1);
                            const float hz = 30.0f * std::pow (600.0f, frac);
                            const int b = juce::jlimit (0, ::ogmodel::kBands - 1, (int) (std::log (hz / 30.0f) / std::log (23900.0f / 30.0f) * ::ogmodel::kBands));
                            for (int x = 0; x < W; ++x)
                            {
                                const float v = pm.dB[(size_t) x * ::ogmodel::kBands + (size_t) b];
                                if (std::abs (v) < 0.5f) continue;
                                paintImg.setPixelAt (x, y, v < 0.0f ? juce::Colour (0xffff5c5c).withAlpha (juce::jlimit (0.1f, 0.6f, -v / 60.0f))
                                                                     : juce::Colour (0xff5ee87a).withAlpha (juce::jlimit (0.1f, 0.6f, v / 24.0f)));
                            }
                        }
                        paintSig = 1;
                    }
                    g.drawImage (paintImg, specArea, juce::RectanglePlacement::stretchToFit);
                }
            }
        }
        const int F = std::max (1, A->frames - 1);
        // transients
        g.setColour (juce::Colour (0xfffeca57).withAlpha (0.85f));
        for (int f : A->onsetFrame)
        {
            const float x = posToX ((float) f / (float) F);
            g.fillPath ([&] { juce::Path p; p.addTriangle (x - 4.0f, specArea.getY(), x + 4.0f, specArea.getY(), x, specArea.getY() + 7.0f); return p; }());
        }
        // loop region
        const float ls = std::min (r->p (RXN::pLoopStart), r->p (RXN::pLoopEnd)), le = std::max (r->p (RXN::pLoopStart), r->p (RXN::pLoopEnd));
        const int mode = r->pi (RXN::pPlay);
        if (ls > 0.0f || le < 1.0f || tool == Tool::Loop)
        {
            const float x0 = posToX (ls), x1 = posToX (le);
            g.setColour (juce::Colours::black.withAlpha (0.45f));
            g.fillRect (juce::Rectangle<float> (specArea.getX(), specArea.getY(), x0 - specArea.getX(), specArea.getHeight()));
            g.fillRect (juce::Rectangle<float> (x1, specArea.getY(), specArea.getRight() - x1, specArea.getHeight()));
            g.setColour (col::accent2.withAlpha (mode == 1 || mode == 2 ? 1.0f : 0.5f));
            g.drawLine (x0, specArea.getY(), x0, specArea.getBottom(), 2.0f); g.drawLine (x1, specArea.getY(), x1, specArea.getBottom(), 2.0f);
            // crossfade zone
            if (mode == 1 && r->p (RXN::pLoopFade) > 0.0f)
            {
                const float xf = posToX (le - (le - ls) * r->p (RXN::pLoopFade));
                g.setColour (col::accent2.withAlpha (0.15f)); g.fillRect (juce::Rectangle<float> (xf, specArea.getY(), x1 - xf, specArea.getHeight()));
            }
            g.setColour (col::accent2); g.setFont (uiFont (10.0f, true));
            g.drawText (mode == 1 ? "LOOP" : mode == 2 ? "PING-PONG" : "LOOP (Playback is not Loop)", juce::Rectangle<float> (x0 + 4.0f, specArea.getY() + 9.0f, 200.0f, 12.0f), juce::Justification::left);
        }
        // start point, playhead
        const float pos = r->p (RXN::pPosition);
        g.setColour (juce::Colour (0xffff9f43)); g.drawLine (posToX (pos), specArea.getY(), posToX (pos), specArea.getBottom(), 2.0f);
        g.fillRect (juce::Rectangle<float> (posToX (pos) - 5.0f, specArea.getBottom() - 8.0f, 10.0f, 8.0f));
        const float ph = r->uiPlayhead();
        const bool playing = proc.engine.stats.activeVoices.load() > 0;
        if (ph >= 0.0f && playing) { g.setColour (col::select); g.drawLine (posToX (ph / (float) F), specArea.getY(), posToX (ph / (float) F), specArea.getBottom(), 1.6f); }
        if (hoverPos >= 0.0f) { g.setColour (juce::Colours::white.withAlpha (0.3f)); g.drawVerticalLine ((int) posToX (hoverPos), specArea.getY(), specArea.getBottom()); }
        // frequency labels
        g.setColour (juce::Colours::white.withAlpha (0.45f)); g.setFont (uiFont (9.5f));
        for (float hz : { 100.0f, 1000.0f, 10000.0f })
        {
            const float y = specArea.getBottom() - specArea.getHeight() * std::log (hz / 30.0f) / std::log (600.0f);
            g.drawHorizontalLine ((int) y, specArea.getX(), specArea.getX() + 6.0f);
            g.drawText (hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz), juce::Rectangle<float> (specArea.getX() + 8.0f, y - 6.0f, 40.0f, 12.0f), juce::Justification::left);
        }
    }
    // ---- B strip
    if (B != nullptr && B->frames > 0)
    {
        if (bImgFor != B.get()) { buildImages (*B, bImg, bPartImg); bImgFor = B.get(); }
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (bArea.toNearestInt());
        g.drawImage (bImg, bArea, juce::RectanglePlacement::stretchToFit);
        g.setColour (juce::Colour (0xffff9f43)); g.setFont (uiFont (11.0f, true));
        g.drawText ("B: " + juce::String (B->name) + "   morph " + juce::String ((int) std::lround (r->p (RXN::pMorph) * 100.0f)) + " %",
                    bArea.reduced (8.0f, 4.0f), juce::Justification::topLeft);
    }
    else
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.0f));
        g.drawText ("B (morph target): drop a sound or an image here", bArea, juce::Justification::centred);
    }
    // ---- latent map
    {
        const auto a = latArea.reduced (8.0f).withTrimmedTop (16.0f);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f, true));
        g.drawText ("NEURAL LATENT MAP", latArea.reduced (8.0f, 3.0f).removeFromTop (14.0f), juce::Justification::left);
        g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (a, 4.0f);
        g.setColour (col::outline); g.drawVerticalLine ((int) a.getCentreX(), a.getY(), a.getBottom()); g.drawHorizontalLine ((int) a.getCentreY(), a.getX(), a.getRight());
        if (net && net->trained)
        {
            auto dots = [&] (const rx::Model& m, juce::Colour c)
            {
                if ((int) m.lat.size() != m.frames * rx::Net::Z) return;
                const int step = std::max (1, m.frames / 900);
                for (int f = 0; f < m.frames; f += step)
                {
                    const auto p = latToPx (m.lat[(size_t) f * rx::Net::Z] / net->zStd[0], m.lat[(size_t) f * rx::Net::Z + 1] / net->zStd[1]);
                    g.setColour (c.withAlpha (0.25f + 0.5f * (float) f / (float) m.frames));
                    g.fillRect (p.x - 1.0f, p.y - 1.0f, 2.2f, 2.2f);
                }
            };
            if (A) dots (*A, juce::Colour (0xff5ee8d2));
            if (B) dots (*B, juce::Colour (0xffff9f43));
            const bool playing = proc.engine.stats.activeVoices.load() > 0;
            const float lx = r->p (RXN::pLatX) * 2.0f, ly = r->p (RXN::pLatY) * 2.0f;
            const auto knob = latToPx (lx, ly);
            if (playing)
            {
                const auto hp = latToPx (r->uiLatent (0), r->uiLatent (1));
                g.setColour (col::select); g.fillEllipse (hp.x - 5.0f, hp.y - 5.0f, 10.0f, 10.0f);
            }
            g.setColour (juce::Colours::white.withAlpha (r->p (RXN::pNeural) > 0.01f ? 0.9f : 0.35f));
            g.drawEllipse (knob.x - 7.0f, knob.y - 7.0f, 14.0f, 14.0f, 1.5f);
            g.drawLine (knob.x - 10.0f, knob.y, knob.x + 10.0f, knob.y, 1.0f); g.drawLine (knob.x, knob.y - 10.0f, knob.x, knob.y + 10.0f, 1.0f);
            g.setColour (col::textDim); g.setFont (uiFont (9.5f));
            g.drawText ("dots: frames of A / B   filled: playing   cross: Latent X / Y offset (drag, double-click resets)", a.reduced (4.0f, 2.0f), juce::Justification::bottomLeft, true);
        }
        else
        {
            g.setColour (col::textDim); g.setFont (uiFont (11.0f));
            g.drawFittedText (st == 2 ? "learning... " + juce::String ((int) std::lround (r->progress() * 100.0f)) + " %" : juce::String ("the net trains after a sound or an image is loaded"),
                              a.toNearestInt().reduced (8), juce::Justification::centred, 3);
            if (st == 2)
            {
                auto bar = a.reduced (16.0f).removeFromBottom (6.0f);
                g.setColour (col::outline); g.fillRoundedRectangle (bar, 3.0f);
                g.setColour (accent); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * r->progress()), 3.0f);
            }
        }
    }
    // ---- info line
    g.setColour (col::textDim); g.setFont (uiFont (11.5f));
    juce::String info;
    if (A)
    {
        int live = 0;
        const int f = juce::jlimit (0, A->frames - 1, (int) std::lround (r->p (RXN::pPosition) * (float) (A->frames - 1)));
        for (int k = 0; k < rx::K; ++k) live += A->am[(size_t) f * rx::K + (size_t) k] > 0.0f;
        info << A->name << "   |   " << juce::String (A->duration, 2) << " s, " << A->frames << " frames"
             << (A->fromImage ? juce::String ("   |   image ") + juce::String (A->imgW) + "x" + juce::String (A->imgH)
                              : "   |   root " + juce::MidiMessage::getMidiNoteName ((int) std::lround (A->rootPitch), true, true, 4) + ", " + juce::String (live) + " partials here, "
                                + juce::String ((int) A->onsetFrame.size()) + " transients")
             << "   |   " << statusText();
    }
    else info = statusText();
    g.drawText (info, infoArea, juce::Justification::centredLeft, true);
    if (dropHover)
    {
        const auto zone = dropOnB ? bArea : specArea;
        g.setColour (accent.withAlpha (0.18f)); g.fillRoundedRectangle (zone, 6.0f);
        g.setColour (accent); g.drawRoundedRectangle (zone.reduced (1.0f), 6.0f, 2.0f);
        g.setFont (uiFont (16.0f, true));
        g.drawText (dropOnB ? "drop: load as B (morph target)" : "drop: load sound / image", zone, juce::Justification::centred);
    }
}

void ResynthXEditor::timerCallback()
{
    if (! isShowing()) return;
    uint64_t sig = 1469598103934665603ull;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* pn = proc.patch.find (nodeId);
        if (pn == nullptr) { if (onClose) onClose(); return; }
        auto mixf = [&sig] (float f) { uint32_t u; std::memcpy (&u, &f, 4); sig = (sig ^ u) * 1099511628211ull; };
        for (int i = 0; i < pn->node->numParams(); ++i) mixf (pn->node->p (i));
        mixf (pn->node->displayValue.load (std::memory_order_relaxed));
    }
    // v26: repaint while sound plays, when a parameter changed, or twice a second (background analysis results)
    if (proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0 || sig != liveSig || ++slowTick >= 15)
    {
        liveSig = sig; slowTick = 0;
        repaint (specArea.getUnion (latArea).getUnion (bArea).getUnion (infoArea).toNearestInt().expanded (2));
    }
}

void ResynthXEditor::mouseDown (const juce::MouseEvent& e)
{
    auto n = nodePtr();
    if (n == nullptr) return;
    if (latArea.contains (e.position)) { proc.pushUndo ("latent"); draggingLatent = true; setLatentFrom (e.position); repaint(); return; }
    if (! specArea.contains (e.position)) return;
    if (tool == Tool::Paint || tool == Tool::Erase)
    { proc.pushUndo ("paint"); paintAt (e.position, tool == Tool::Erase, e.mods.isAltDown()); repaint(); return; }
    const float p = xToPos (e.position.x);
    if (tool == Tool::Loop || e.mods.isShiftDown())
    {
        proc.pushUndo ("loop");
        loopAnchor = p;
        n->setParam (RXN::pLoopStart, p); n->setParam (RXN::pLoopEnd, p);
        if (n->pi (RXN::pPlay) == 0) n->setParam (RXN::pPlay, 1.0f);
    }
    else { proc.pushUndo ("position"); n->setParam (RXN::pPosition, p); }
    repaint();
}

void ResynthXEditor::mouseDrag (const juce::MouseEvent& e)
{
    auto n = nodePtr();
    if (n == nullptr) return;
    if (draggingLatent) { setLatentFrom (e.position); repaint(); return; }
    if (! specArea.contains (e.getMouseDownPosition().toFloat())) return;
    if (tool == Tool::Paint || tool == Tool::Erase) { paintAt (e.position, tool == Tool::Erase, e.mods.isAltDown()); repaint(); return; }
    const float p = xToPos (e.position.x);
    if (tool == Tool::Loop || e.mods.isShiftDown())
    {
        n->setParam (RXN::pLoopStart, std::min (loopAnchor, p));
        n->setParam (RXN::pLoopEnd, std::max (loopAnchor, p));
    }
    else n->setParam (RXN::pPosition, p);
    hoverPos = p;
    repaint();
}

void ResynthXEditor::mouseUp (const juce::MouseEvent&)
{
    draggingLatent = false;
    auto n = nodePtr();
    if (n && n->p (RXN::pLoopEnd) - n->p (RXN::pLoopStart) < 0.002f) { n->setParam (RXN::pLoopStart, 0.0f); n->setParam (RXN::pLoopEnd, 1.0f); }
    repaint();
}

void ResynthXEditor::mouseMove (const juce::MouseEvent& e)
{
    const float hp = specArea.contains (e.position) ? xToPos (e.position.x) : -1.0f;
    if (hp != hoverPos) { hoverPos = hp; repaint(); }
}

void ResynthXEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! latArea.contains (e.position)) return;
    if (auto n = nodePtr()) { proc.pushUndo ("latent"); n->setParam (RXN::pLatX, 0.0f); n->setParam (RXN::pLatY, 0.0f); }
    repaint();
}
} // namespace sgui
