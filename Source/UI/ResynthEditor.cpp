// =============================================================================
//  Spectra Grid - Resynth full-window editor (see ResynthEditor.h)
// =============================================================================
#include <cstring>
#include "ResynthEditor.h"
#include "ModuleEditors.h"

namespace sgui
{
using RN = sg::ResynthNode;
using RD = sg::ResynthData;

ResynthEditor::ResynthEditor (SpectraGridProcessor& p) : proc (p), panel (p)
{
    addAndMakeVisible (panel);
    for (auto* b : { &loadBtn, &loadBBtn, &clearBBtn, &closeBtn, &posTool, &loopTool, &rootTool, &specView, &harmView, &freezeBtn, &auditionBtn, &loopAll })
        addAndMakeVisible (*b);
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    loadBtn.onClick = [this] { loadA(); };
    loadBBtn.onClick = [this] { loadB(); };
    clearBBtn.onClick = [this]
    {
        std::shared_ptr<sg::Node> keep;
        if (auto* r = resynth (keep)) { proc.pushUndo ("clear B"); r->clearB(); }
        repaint();
    };
    for (auto* b : { &posTool, &loopTool, &rootTool }) { b->setClickingTogglesState (true); b->setRadioGroupId (701); }
    for (auto* b : { &specView, &harmView }) { b->setClickingTogglesState (true); b->setRadioGroupId (702); }
    posTool.setToggleState (true, juce::dontSendNotification);
    specView.setToggleState (true, juce::dontSendNotification);
    posTool.onClick = [this] { setTool (Tool::Position); };
    loopTool.onClick = [this] { setTool (Tool::Loop); };
    rootTool.onClick = [this] { setTool (Tool::Root); };
    specView.onClick = [this] { setView (View::Spectrogram); };
    harmView.onClick = [this] { setView (View::Harmonics); };
    posTool.setTooltip ("Position tool: click or drag on the picture to set the start point");
    loopTool.setTooltip ("Loop tool: drag across the picture to set a loop region (switches Playback to Loop)");
    rootTool.setTooltip ("Root tool: click at a pitch to set the root note the sample is played back from");
    loopAll.setTooltip ("Loop the whole sample again");
    loopAll.onClick = [this]
    {
        if (auto n = nodePtr()) { proc.pushUndo ("loop"); n->setParam (RN::pLoopStart, 0.0f); n->setParam (RN::pLoopEnd, 1.0f); }
        repaint();
    };
    freezeBtn.setClickingTogglesState (true);
    freezeBtn.setTooltip ("Freeze: stop the scan at the current frame (Speed 0); release to restore the speed");
    freezeBtn.onClick = [this] { if (freezeBtn.getToggleState() != frozen) toggleFreeze(); };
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
            juce::Component::SafePointer<ResynthEditor> safe (this);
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

ResynthEditor::~ResynthEditor() { if (auditionNote >= 0) proc.keyboardState.noteOff (1, auditionNote, 0.0f); }

std::shared_ptr<sg::Node> ResynthEditor::nodePtr() const
{
    const juce::ScopedLock sl (proc.patchLock);
    if (auto* n = proc.patch.find (nodeId)) return n->node;
    return nullptr;
}

sg::ResynthNode* ResynthEditor::resynth (std::shared_ptr<sg::Node>& keep) const
{
    keep = nodePtr();
    return dynamic_cast<RN*> (keep.get());
}

bool ResynthEditor::open (int id)
{
    nodeId = id;
    std::shared_ptr<sg::Node> keep;
    if (resynth (keep) == nullptr) { nodeId = -1; return false; }
    const juce::Colour cPlay (0xfffeca57), cPitch (0xff7bdcff), cTone (0xff5ee8d2), cSpec (0xffb48ead), cOut (0xffff7b72);
    panel.setNode (id, {
        { "Playback", { RN::pPosition, RN::pSpeed, RN::pPlay, RN::pLoopStart, RN::pLoopEnd }, cPlay },
        { "Pitch", { RN::pTune, RN::pFine, RN::pRoot, RN::pPitchTrack }, cPitch },
        { "Tone", { RN::pMode, RN::pHarmonics, RN::pTonal, RN::pNoise, RN::pBright, RN::pBlur }, cTone },
        { "Spectrum & formant", { RN::pOddEven, RN::pHShift, RN::pStretch, RN::pFormant, RN::pFShift }, cSpec },
        { "Morph, unison & output", { RN::pMorph, RN::pUnison, RN::pDetune, RN::pStereo, RN::pLevel }, cOut } }, "resynth");
    frozen = false;
    freezeBtn.setToggleState (false, juce::dontSendNotification);
    imgFor = nullptr;
    resized();
    repaint();
    return true;
}

void ResynthEditor::setTool (Tool t)
{
    tool = t;
    posTool.setToggleState (t == Tool::Position, juce::dontSendNotification);
    loopTool.setToggleState (t == Tool::Loop, juce::dontSendNotification);
    rootTool.setToggleState (t == Tool::Root, juce::dontSendNotification);
    setMouseCursor (t == Tool::Root ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void ResynthEditor::setView (View v)
{
    view = v;
    specView.setToggleState (v == View::Spectrogram, juce::dontSendNotification);
    harmView.setToggleState (v == View::Harmonics, juce::dontSendNotification);
    repaint();
}

void ResynthEditor::toggleFreeze()
{
    auto n = nodePtr();
    if (n == nullptr) return;
    proc.pushUndo ("freeze");
    if (! frozen) { speedBeforeFreeze = n->p (RN::pSpeed); if (speedBeforeFreeze == 0.0f) speedBeforeFreeze = 1.0f; n->setParam (RN::pSpeed, 0.0f); frozen = true; }
    else { n->setParam (RN::pSpeed, speedBeforeFreeze); frozen = false; }
    freezeBtn.setToggleState (frozen, juce::dontSendNotification);
    repaint();
}

void ResynthEditor::loadA()
{
    chooser = std::make_unique<juce::FileChooser> ("Load audio (A)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    const int id = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, id] (const juce::FileChooser& fc)
    {
        if (fc.getResult().existsAsFile()) { loadFileIntoNode (proc, id, fc.getResult()); imgFor = nullptr; repaint(); }
    });
}

void ResynthEditor::loadB()
{
    chooser = std::make_unique<juce::FileChooser> ("Load morph target (B)", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    const int id = nodeId;
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, id] (const juce::FileChooser& fc)
    {
        if (! fc.getResult().existsAsFile()) return;
        auto a = loadAudioFile (fc.getResult(), 30.0);
        if (! a.ok) return;
        std::vector<float> mono (a.l.size());
        for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (a.l[i] + a.r[i]);
        proc.pushUndo ("load B");
        std::shared_ptr<sg::Node> keep;
        {
            const juce::ScopedLock sl (proc.patchLock);
            if (auto* n = proc.patch.find (id)) keep = n->node;
        }
        if (auto* r = dynamic_cast<RN*> (keep.get())) r->loadAudioB (std::move (mono), (float) a.sampleRate, a.name.toStdString());
        repaint();
    });
}

void ResynthEditor::resized()
{
    auto r = getLocalBounds().reduced (12);
    topArea = r.removeFromTop (40);
    auto t = topArea.withTrimmedLeft (130);
    closeBtn.setBounds (t.removeFromRight (70).reduced (0, 6)); t.removeFromRight (8);
    modulePresetsButton.setBounds (t.removeFromRight (120).reduced (0, 6));
    t.removeFromRight (6);
    auditionBtn.setBounds (t.removeFromRight (80).reduced (0, 6)); t.removeFromRight (12);
    loadBtn.setBounds (t.removeFromLeft (90).reduced (2, 6));
    loadBBtn.setBounds (t.removeFromLeft (86).reduced (2, 6));
    clearBBtn.setBounds (t.removeFromLeft (70).reduced (2, 6));
    r.removeFromTop (4);
    // tool bar
    toolArea = r.removeFromTop (34);
    auto tb = toolArea.withTrimmedLeft (52);
    posTool.setBounds (tb.removeFromLeft (80).reduced (2, 4));
    loopTool.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    loopAll.setBounds (tb.removeFromLeft (64).reduced (2, 4));
    rootTool.setBounds (tb.removeFromLeft (60).reduced (2, 4));
    tb.removeFromLeft (14);
    freezeBtn.setBounds (tb.removeFromLeft (70).reduced (2, 4));
    tb.removeFromLeft (14);
    specView.setBounds (tb.removeFromLeft (104).reduced (2, 4));
    harmView.setBounds (tb.removeFromLeft (96).reduced (2, 4));
    r.removeFromTop (6);
    const int pw = juce::jlimit (300, 470, r.getWidth() * 32 / 100);
    panel.cellW = juce::jmax (60, (pw - 12) / 5);
    panel.setBounds (r.removeFromRight (pw));
    r.removeFromRight (10);
    auto rf = r.toFloat();
    rf.removeFromBottom (18.0f);                                           // info line
    frameArea = rf.removeFromBottom (juce::jlimit (110.0f, 190.0f, rf.getHeight() * 0.3f));
    rf.removeFromBottom (8.0f);
    specArea = rf;
}

void ResynthEditor::buildImages (const RD& d)
{
    imgFor = &d;
    specImg = juce::Image (juce::Image::RGB, juce::jmax (1, d.numFrames), RD::S, true);
    for (int f = 0; f < d.numFrames; ++f)
        for (int s = 0; s < RD::S; ++s)
        {
            const float v = d.spec[(size_t) f * RD::S + (size_t) s];
            specImg.setPixelAt (f, RD::S - 1 - s, juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, std::pow (v, 1.3f), 1.0f));
        }
    // harmonic matrix: harmonic 1 at the bottom, dB relative to the loudest harmonic of the whole sample
    harmImg = juce::Image (juce::Image::RGB, juce::jmax (1, d.numFrames), RD::H, true);
    float mx = 1.0e-9f; for (float a : d.harm) mx = std::max (mx, a);
    for (int f = 0; f < d.numFrames; ++f)
        for (int h = 0; h < RD::H; ++h)
        {
            const float a = d.harm[(size_t) f * RD::H + (size_t) h];
            const float v = juce::jlimit (0.0f, 1.0f, 1.0f + 20.0f * std::log10 (std::max (1.0e-9f, a / mx)) / 72.0f);
            harmImg.setPixelAt (f, RD::H - 1 - h, juce::Colour::fromHSV (0.52f - 0.42f * v, 0.8f, std::pow (v, 1.2f), 1.0f));
        }
}

float ResynthEditor::xToPos (float x) const { return juce::jlimit (0.0f, 1.0f, (x - specArea.getX()) / specArea.getWidth()); }
float ResynthEditor::posToX (float p) const { return specArea.getX() + p * specArea.getWidth(); }
float ResynthEditor::yToPitch (float y) const
{
    const float frac = juce::jlimit (0.0f, 1.0f, (specArea.getBottom() - y) / specArea.getHeight());
    const float hz = 30.0f * std::pow (600.0f, frac);
    return 69.0f + 12.0f * std::log2 (hz / 440.0f);
}
float ResynthEditor::pitchToY (float midi) const
{
    const float hz = 440.0f * std::pow (2.0f, (midi - 69.0f) / 12.0f);
    return specArea.getBottom() - specArea.getHeight() * std::log (juce::jmax (30.0f, hz) / 30.0f) / std::log (600.0f);
}

void ResynthEditor::drawFrame (juce::Graphics& g, const RD& d, int f, juce::Rectangle<float> r)
{
    g.setColour (juce::Colour (0xff0d1014)); g.fillRoundedRectangle (r, 6.0f);
    auto a = r.reduced (8.0f);
    auto head = a.removeFromTop (14.0f);
    f = juce::jlimit (0, d.numFrames - 1, f);
    g.setColour (col::text); g.setFont (uiFont (11.0f, true));
    g.drawText ("FRAME " + juce::String (f + 1) + " / " + juce::String (d.numFrames) + "   (" + juce::String ((float) f / d.frameRate, 2) + " s, f0 "
                + juce::String (d.f0[(size_t) f], 1) + " Hz)", head, juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText ("bars: 128 harmonics   line: spectral envelope   orange: noise bands", head, juce::Justification::centredRight);
    a.removeFromTop (4.0f);
    const float* H = &d.harm[(size_t) f * RD::H];
    float mx = 1.0e-9f; for (int h = 0; h < RD::H; ++h) mx = std::max (mx, H[h]);
    auto yDb = [&a] (float db) { return a.getBottom() - a.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 72.0f) / 72.0f); };
    // harmonics on a linear harmonic-number axis
    const float bw = a.getWidth() / (float) RD::H;
    const auto c = categoryColour (sg::Category::Spectral);
    for (int h = 0; h < RD::H; ++h)
    {
        const float db = 20.0f * std::log10 (std::max (1.0e-9f, H[h] / mx));
        const float y = yDb (db);
        if (y >= a.getBottom() - 0.5f) continue;
        g.setColour (c.withAlpha (0.5f + 0.5f * juce::jlimit (0.0f, 1.0f, (db + 72.0f) / 72.0f)));
        g.fillRect (juce::Rectangle<float> (a.getX() + (float) h * bw, y, std::max (1.0f, bw - 1.0f), a.getBottom() - y));
    }
    // spectral envelope and noise on the same harmonic axis (frequency / f0)
    const float f0 = std::max (20.0f, d.f0[(size_t) f]);
    const float* E = &d.env[(size_t) f * RD::E];
    float emx = 1.0e-9f; for (int e = 0; e < RD::E; ++e) emx = std::max (emx, E[e]);
    juce::Path env; bool started = false;
    for (int e = 0; e < RD::E; ++e)
    {
        const float hn = RD::envFreq (e) / f0;
        if (hn < 1.0f || hn > (float) RD::H) continue;
        const float x = a.getX() + (hn - 1.0f) * bw;
        const float y = yDb (20.0f * std::log10 (std::max (1.0e-9f, E[e] / emx)));
        if (! started) { env.startNewSubPath (x, y); started = true; } else env.lineTo (x, y);
    }
    g.setColour (juce::Colours::white.withAlpha (0.8f)); g.strokePath (env, juce::PathStrokeType (1.5f));
    const float* N = &d.noise[(size_t) f * RD::B];
    float nmx = 1.0e-9f; for (int b = 0; b < RD::B; ++b) nmx = std::max (nmx, N[b]);
    for (int b = 0; b < RD::B; ++b)
    {
        const float hn = RD::bandFreq (b) / f0;
        if (hn < 1.0f || hn > (float) RD::H) continue;
        const float x = a.getX() + (hn - 1.0f) * bw;
        const float y = yDb (20.0f * std::log10 (std::max (1.0e-9f, N[b] / std::max (nmx, mx))) );
        g.setColour (juce::Colour (0xffff9f43)); g.fillEllipse (x - 2.5f, y - 2.5f, 5.0f, 5.0f);
    }
}

void ResynthEditor::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    const auto accent = categoryColour (sg::Category::Spectral);
    g.setColour (accent); g.setFont (uiFont (19.0f, true));
    g.drawText ("RESYNTH", topArea.withWidth (130), juce::Justification::centredLeft);
    g.setColour (col::textDim); g.setFont (uiFont (11.0f, true));
    g.drawText ("TOOLS", toolArea.withWidth (50), juce::Justification::centredLeft);
    std::shared_ptr<sg::Node> keep;
    auto* rs = resynth (keep);
    g.setColour (col::panel); g.fillRoundedRectangle (specArea, 6.0f);
    g.setColour (col::panel); g.fillRoundedRectangle (frameArea, 6.0f);
    if (rs == nullptr) return;
    const auto* d = rs->uiData();
    if (d == nullptr || d->numFrames == 0)
    {
        g.setColour (col::textDim); g.setFont (uiFont (15.0f));
        g.drawText ("Load a sound (Load A..., or drop a file on the module): it is analysed into 128 harmonics, a spectral envelope and noise",
                    specArea.reduced (20.0f), juce::Justification::centred, true);
        return;
    }
    if (imgFor != d) buildImages (*d);
    {
        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (specArea.toNearestInt());
        g.drawImage (view == View::Spectrogram ? specImg : harmImg, specArea, juce::RectanglePlacement::stretchToFit);
    }
    // loop region
    const float ls = std::min (rs->p (RN::pLoopStart), rs->p (RN::pLoopEnd)), le = std::max (rs->p (RN::pLoopStart), rs->p (RN::pLoopEnd));
    const bool loopOn = rs->pi (RN::pPlay) == 1;
    if (ls > 0.0f || le < 1.0f || tool == Tool::Loop)
    {
        const float x0 = posToX (ls), x1 = posToX (le);
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRect (juce::Rectangle<float> (specArea.getX(), specArea.getY(), x0 - specArea.getX(), specArea.getHeight()));
        g.fillRect (juce::Rectangle<float> (x1, specArea.getY(), specArea.getRight() - x1, specArea.getHeight()));
        g.setColour (col::accent2.withAlpha (loopOn ? 1.0f : 0.5f));
        g.drawLine (x0, specArea.getY(), x0, specArea.getBottom(), 2.0f); g.drawLine (x1, specArea.getY(), x1, specArea.getBottom(), 2.0f);
        g.setFont (uiFont (10.0f, true));
        g.drawText (loopOn ? "LOOP" : "LOOP (Playback is not Loop)", juce::Rectangle<float> (x0 + 4.0f, specArea.getY() + 2.0f, 200.0f, 12.0f), juce::Justification::left);
    }
    if (view == View::Spectrogram)
    {
        // f0 track
        juce::Path f0;
        for (int f = 0; f < d->numFrames; ++f)
        {
            const float x = specArea.getX() + specArea.getWidth() * (float) f / (float) juce::jmax (1, d->numFrames - 1);
            const float y = specArea.getBottom() - specArea.getHeight() * std::log (juce::jmax (30.0f, d->f0[(size_t) f]) / 30.0f) / std::log (600.0f);
            if (f == 0) f0.startNewSubPath (x, y); else f0.lineTo (x, y);
        }
        g.setColour (juce::Colours::white.withAlpha (0.6f)); g.strokePath (f0, juce::PathStrokeType (1.2f));
        // root
        const int rootP = rs->pi (RN::pRoot);
        const float root = rootP > 0 ? (float) rootP : d->rootPitch;
        const float ry = pitchToY (root);
        g.setColour (juce::Colour (0xff7bdcff).withAlpha (tool == Tool::Root ? 1.0f : 0.55f));
        const float dl[] = { 6.0f, 4.0f };
        g.drawDashedLine (juce::Line<float> (specArea.getX(), ry, specArea.getRight(), ry), dl, 2, tool == Tool::Root ? 1.6f : 1.0f);
        g.setFont (uiFont (10.0f, true));
        g.drawText ("ROOT " + juce::MidiMessage::getMidiNoteName ((int) std::lround (root), true, true, 4) + (rootP > 0 ? "" : " (auto)"),
                    juce::Rectangle<float> (specArea.getRight() - 120.0f, ry - 13.0f, 116.0f, 12.0f), juce::Justification::right);
        if (tool == Tool::Root && hoverFrame >= 0)
        {
            const auto mp = getMouseXYRelative().toFloat();
            if (specArea.contains (mp))
            {
                g.setColour (juce::Colour (0xff7bdcff)); g.drawHorizontalLine ((int) mp.y, specArea.getX(), specArea.getRight());
                g.drawText (juce::MidiMessage::getMidiNoteName ((int) std::lround (yToPitch (mp.y)), true, true, 4),
                            juce::Rectangle<float> (mp.x + 8.0f, mp.y - 14.0f, 60.0f, 12.0f), juce::Justification::left);
            }
        }
    }
    else
    {
        g.setColour (juce::Colours::white.withAlpha (0.5f)); g.setFont (uiFont (10.0f));
        for (int h : { 1, 16, 32, 64, 128 })
            g.drawText ("H" + juce::String (h), juce::Rectangle<float> (specArea.getX() + 4.0f, specArea.getBottom() - specArea.getHeight() * ((float) h - 0.5f) / (float) RD::H - 6.0f, 40.0f, 12.0f), juce::Justification::left);
    }
    // start point and playhead
    const float pos = rs->p (RN::pPosition);
    g.setColour (juce::Colour (0xffff9f43)); g.drawLine (posToX (pos), specArea.getY(), posToX (pos), specArea.getBottom(), 2.0f);
    g.fillRect (juce::Rectangle<float> (posToX (pos) - 5.0f, specArea.getY(), 10.0f, 8.0f));
    const float ph = rs->uiPlayhead();
    const bool playing = proc.engine.stats.activeVoices.load() > 0;
    if (ph >= 0.0f && playing)
    {
        g.setColour (col::select); g.drawLine (posToX (ph), specArea.getY(), posToX (ph), specArea.getBottom(), 1.6f);
    }
    if (hoverFrame >= 0 && tool != Tool::Root)
    {
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawVerticalLine ((int) posToX ((float) hoverFrame / (float) juce::jmax (1, d->numFrames - 1)), specArea.getY(), specArea.getBottom());
    }
    // frame inspector
    frameShown = hoverFrame >= 0 ? hoverFrame : (int) std::lround (pos * (float) (d->numFrames - 1));
    if (g.getClipBounds().intersects (frameArea.getSmallestIntegerContainer()))
        drawFrame (g, *d, frameShown, frameArea);
    // info line
    const auto* dB = rs->uiDataB();
    g.setColour (col::textDim); g.setFont (uiFont (11.5f));
    g.drawText (juce::String (d->name) + "   |   " + juce::String (d->duration, 2) + " s, " + juce::String (d->numFrames) + " frames   |   detected root "
                + juce::MidiMessage::getMidiNoteName ((int) std::lround (d->rootPitch), true, true, 4)
                + (dB && dB->numFrames > 0 ? "   |   B: " + juce::String (dB->name) + " (morph " + juce::String ((int) std::lround (rs->p (RN::pMorph) * 100)) + "%)" : juce::String ("   |   no B loaded"))
                + "   |   " + (tool == Tool::Position ? "click / drag: start point" : tool == Tool::Loop ? "drag: loop region" : "click: root pitch"),
                juce::Rectangle<float> (specArea.getX(), frameArea.getBottom() + 3.0f, specArea.getWidth(), 15.0f), juce::Justification::centredLeft, true);
}

void ResynthEditor::timerCallback()
{
    if (! isShowing()) return;
    uint64_t sig = 1469598103934665603ull;
    bool frameChanged = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* pn = proc.patch.find (nodeId);
        if (pn == nullptr) { if (onClose) onClose(); return; }
        auto mixf = [&sig] (float f) { uint32_t u; std::memcpy (&u, &f, 4); sig = (sig ^ u) * 1099511628211ull; };
        for (int i = 0; i < pn->node->numParams(); ++i) mixf (pn->node->p (i));
        mixf (pn->node->displayValue.load (std::memory_order_relaxed));
        if (auto* resynthNode = dynamic_cast<RN*> (pn->node.get()))
        {
            const auto* data = resynthNode->uiData();
            frameChanged = data != imgFor;
            if (data != nullptr && data->numFrames > 0)
            {
                const int selected = hoverFrame >= 0 ? hoverFrame
                    : (int) std::lround (resynthNode->p (RN::pPosition) * (float) (data->numFrames - 1));
                frameChanged |= selected != frameShown;
            }
        }
    }
    // v26: repaint while sound plays, when a parameter changed, or twice a second (background analysis results)
    if (proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0 || sig != liveSig || ++slowTick >= 15)
    {
        liveSig = sig; slowTick = 0;
        repaint (specArea.expanded (2.0f).toNearestInt());
    }
    if (frameChanged) repaint (frameArea.expanded (2.0f).toNearestInt());
}

void ResynthEditor::mouseMove (const juce::MouseEvent& e)
{
    std::shared_ptr<sg::Node> keep;
    auto* rs = resynth (keep);
    const auto* d = rs ? rs->uiData() : nullptr;
    hoverFrame = (d && d->numFrames > 0 && specArea.contains (e.position)) ? (int) std::lround (xToPos (e.position.x) * (float) (d->numFrames - 1)) : -1;
}

void ResynthEditor::mouseExit (const juce::MouseEvent&) { hoverFrame = -1; }

void ResynthEditor::mouseDown (const juce::MouseEvent& e)
{
    if (! specArea.contains (e.position)) return;
    auto n = nodePtr();
    if (n == nullptr) return;
    undoPushed = false;
    const float x = xToPos (e.position.x);
    if (tool == Tool::Loop)
    {
        proc.pushUndo ("loop"); undoPushed = true;
        // grab the nearer edge if close to one, else start a new region
        const float ls = n->p (RN::pLoopStart), le = n->p (RN::pLoopEnd);
        if (std::abs (posToX (ls) - e.position.x) < 8.0f) loopAnchor = le;
        else if (std::abs (posToX (le) - e.position.x) < 8.0f) loopAnchor = ls;
        else loopAnchor = x;
        n->setParam (RN::pLoopStart, std::min (loopAnchor, x)); n->setParam (RN::pLoopEnd, std::max (loopAnchor, x));
        if (n->pi (RN::pPlay) != 1) n->setParam (RN::pPlay, 1.0f);
    }
    else if (tool == Tool::Root)
    {
        proc.pushUndo ("root"); undoPushed = true;
        n->setParam (RN::pRoot, (float) juce::jlimit (1, 128, (int) std::lround (yToPitch (e.position.y))));
    }
    else
    {
        proc.pushUndo ("position"); undoPushed = true;
        n->setParam (RN::pPosition, x);
    }
    ++proc.patchVersion;
    repaint();
}

void ResynthEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (! undoPushed) return;
    auto n = nodePtr();
    if (n == nullptr) return;
    const float x = xToPos (e.position.x);
    if (tool == Tool::Loop) { n->setParam (RN::pLoopStart, std::min (loopAnchor, x)); n->setParam (RN::pLoopEnd, std::max (loopAnchor, x)); }
    else if (tool == Tool::Root) n->setParam (RN::pRoot, (float) juce::jlimit (1, 128, (int) std::lround (yToPitch (e.position.y))));
    else n->setParam (RN::pPosition, x);
    mouseMove (e);
    repaint();
}

void ResynthEditor::mouseUp (const juce::MouseEvent&)
{
    if (tool == Tool::Loop)
        if (auto n = nodePtr())
            if (n->p (RN::pLoopEnd) - n->p (RN::pLoopStart) < 0.005f) { n->setParam (RN::pLoopStart, 0.0f); n->setParam (RN::pLoopEnd, 1.0f); }   // a click clears the loop
    undoPushed = false;
}
} // namespace sgui
