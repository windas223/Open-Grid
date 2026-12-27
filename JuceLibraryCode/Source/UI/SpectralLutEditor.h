// =============================================================================
//  Open Grid - Spectra X spectral LUT editor (v29.10)
//  The (frequency x level) map of SGResynthX.h's SpectralLut as a colour grid, painted with the mouse:
//  left-drag raises, right-drag (or Alt) lowers the selected layer (Gain dB / Pitch semitones) under a soft brush.
//  Any edit is written to the node's Custom map and switches the LUT to "Custom".
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "../Core/SGResynthX.h"

namespace sgui
{
class SpectralLutEditor : public juce::Component
{
public:
    // getNode: the Spectra X node (or null); beforeEdit: called once per stroke (undo snapshot); selectCustom: switch the LUT
    std::function<sg::ResynthXNode*()> getNode;
    std::function<void()> beforeEdit, selectCustom;
    std::function<int()> currentPreset;

    SpectralLutEditor()
    {
        for (auto* b : { &gainBtn, &pitchBtn, &fromPresetBtn, &smoothBtn, &clearBtn }) addAndMakeVisible (*b);
        for (auto* b : { &gainBtn, &pitchBtn }) { b->setClickingTogglesState (true); b->setRadioGroupId (7301); }
        gainBtn.setToggleState (true, juce::dontSendNotification);
        gainBtn.onClick = [this] { pitchLayer = false; repaint(); };
        pitchBtn.onClick = [this] { pitchLayer = true; repaint(); };
        fromPresetBtn.setTooltip ("Copy the selected built-in map into Custom, to edit it");
        fromPresetBtn.onClick = [this]
        {
            auto* n = node(); if (n == nullptr) return;
            const int pr = currentPreset ? currentPreset() : 0;
            if (pr <= 0 || pr >= sg::rx::kLutPresets - 1) return;
            if (beforeEdit) beforeEdit();
            n->setCustomLut (sg::rx::lutPreset (pr));
            if (selectCustom) selectCustom();
            repaint();
        };
        smoothBtn.onClick = [this] { edit ([] (sg::rx::SpectralLut& t, bool pitch)
        {
            float* a = pitch ? t.semis : t.gainDb; std::vector<float> c (a, a + sg::rx::SpectralLut::NL * sg::rx::SpectralLut::NF);
            for (int r = 0; r < sg::rx::SpectralLut::NL; ++r)
                for (int k = 0; k < sg::rx::SpectralLut::NF; ++k)
                {
                    float s = 0, w = 0;
                    for (int dr = -1; dr <= 1; ++dr) for (int dk = -1; dk <= 1; ++dk)
                    {
                        const int rr = r + dr, kk = k + dk;
                        if (rr < 0 || kk < 0 || rr >= sg::rx::SpectralLut::NL || kk >= sg::rx::SpectralLut::NF) continue;
                        const float ww = (dr == 0 && dk == 0) ? 4.0f : (dr == 0 || dk == 0) ? 2.0f : 1.0f;
                        s += ww * c[(size_t) (rr * sg::rx::SpectralLut::NF + kk)]; w += ww;
                    }
                    a[r * sg::rx::SpectralLut::NF + k] = s / w;
                }
        }); };
        clearBtn.onClick = [this] { edit ([] (sg::rx::SpectralLut& t, bool pitch) { float* a = pitch ? t.semis : t.gainDb; std::fill (a, a + sg::rx::SpectralLut::NL * sg::rx::SpectralLut::NF, 0.0f); }); };
        gainBtn.setTooltip ("Paint gain (dB): left-drag raises, right-drag lowers");
        pitchBtn.setTooltip ("Paint pitch (semitones): left-drag up, right-drag down");
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto bar = r.removeFromTop (28);
        gainBtn.setBounds (bar.removeFromLeft (70).reduced (2));
        pitchBtn.setBounds (bar.removeFromLeft (70).reduced (2));
        bar.removeFromLeft (10);
        fromPresetBtn.setBounds (bar.removeFromLeft (130).reduced (2));
        smoothBtn.setBounds (bar.removeFromLeft (70).reduced (2));
        clearBtn.setBounds (bar.removeFromLeft (60).reduced (2));
        grid = r.toFloat().withTrimmedLeft (40.0f).withTrimmedBottom (18.0f).reduced (2.0f);
    }

    void paint (juce::Graphics& g) override
    {
        using L = sg::rx::SpectralLut;
        g.fillAll (juce::Colour (0xff15171c));
        auto* n = node();
        const int pr = currentPreset ? currentPreset() : 0;
        const L t = n != nullptr ? (pr == sg::rx::kLutPresets - 1 || pr == 0 ? n->customLut() : sg::rx::lutPreset (pr)) : L();
        const float* a = pitchLayer ? t.semis : t.gainDb;
        const float range = pitchLayer ? 12.0f : 24.0f;
        const float cw = grid.getWidth() / (float) L::NF, ch = grid.getHeight() / (float) L::NL;
        for (int r = 0; r < L::NL; ++r)
            for (int k = 0; k < L::NF; ++k)
            {
                const float v = juce::jlimit (-1.0f, 1.0f, a[r * L::NF + k] / range);
                const auto c = v >= 0 ? juce::Colour (0xff1d2026).interpolatedWith (juce::Colour (0xffff8a3d), v)
                                      : juce::Colour (0xff1d2026).interpolatedWith (juce::Colour (0xff3d9bff), -v);
                g.setColour (c);
                g.fillRect (grid.getX() + (float) k * cw, grid.getBottom() - (float) (r + 1) * ch, cw + 0.5f, ch + 0.5f);
            }
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        for (int k = 0; k <= L::NF; k += 4) g.drawVerticalLine ((int) (grid.getX() + (float) k * cw), grid.getY(), grid.getBottom());
        for (int r = 0; r <= L::NL; r += 3) g.drawHorizontalLine ((int) (grid.getBottom() - (float) r * ch), grid.getX(), grid.getRight());
        // axes
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.setFont (11.0f);
        for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = grid.getX() + (L::colOf (hz) + 0.5f) * cw;
            g.drawText (hz >= 1000.0f ? juce::String (hz / 1000.0f, 0) + "k" : juce::String ((int) hz), juce::Rectangle<float> (x - 20, grid.getBottom() + 2, 40, 14), juce::Justification::centred);
        }
        for (int db = -96; db <= 0; db += 24)
        {
            const float y = grid.getBottom() - (L::rowOf ((float) db) + 0.5f) * ch;
            g.drawText (juce::String (db) + " dB", juce::Rectangle<float> (0, y - 7, 38, 14), juce::Justification::centredRight);
        }
        if (hover.x >= 0)
        {
            const float hz = 20.0f * std::pow (1000.0f, (hover.x - grid.getX()) / grid.getWidth()), db = -96.0f + 96.0f * (grid.getBottom() - hover.y) / grid.getHeight();
            float gg = 0, st = 0; t.lookup (hz, db, gg, st);
            g.drawText (juce::String ((int) hz) + " Hz, " + juce::String ((int) db) + " dB:  " + juce::String (gg, 1) + " dB, " + juce::String (st, 1) + " st",
                        grid.withHeight (16.0f).translated (0, 2), juce::Justification::topRight);
        }
        if (pr != sg::rx::kLutPresets - 1)
        {
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.drawText (pr == 0 ? "LUT is Off - paint to create a Custom map" : juce::String ("Showing \"") + sg::rx::lutPresetName (pr) + "\" - paint or \"Edit current map\" to customise",
                        grid.reduced (6.0f).withHeight (16.0f), juce::Justification::topLeft);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { hover = e.position; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = { -1, -1 }; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override { strokeStarted = false; paintAt (e); }
    void mouseDrag (const juce::MouseEvent& e) override { hover = e.position; paintAt (e); }

private:
    sg::ResynthXNode* node() const { return getNode ? getNode() : nullptr; }
    template <typename F> void edit (F&& f)
    {
        auto* n = node(); if (n == nullptr) return;
        if (beforeEdit) beforeEdit();
        auto t = startingTable (*n);
        f (t, pitchLayer);
        n->setCustomLut (t);
        if (selectCustom) selectCustom();
        repaint();
    }
    // editing a built-in map edits a Custom copy of it
    sg::rx::SpectralLut startingTable (sg::ResynthXNode& n) const
    {
        const int pr = currentPreset ? currentPreset() : 0;
        return (pr > 0 && pr < sg::rx::kLutPresets - 1) ? sg::rx::lutPreset (pr) : n.customLut();
    }
    void paintAt (const juce::MouseEvent& e)
    {
        using L = sg::rx::SpectralLut;
        if (! grid.contains (e.position)) return;
        auto* n = node(); if (n == nullptr) return;
        if (! strokeStarted) { strokeStarted = true; if (beforeEdit) beforeEdit(); }
        auto t = startingTable (*n);
        const float cx = (e.position.x - grid.getX()) / grid.getWidth() * L::NF - 0.5f, cy = (grid.getBottom() - e.position.y) / grid.getHeight() * L::NL - 0.5f;
        const float sign = (e.mods.isRightButtonDown() || e.mods.isAltDown()) ? -1.0f : 1.0f;
        const float step = pitchLayer ? 0.5f : 1.0f, lim = pitchLayer ? 24.0f : 36.0f;
        float* a = pitchLayer ? t.semis : t.gainDb;
        for (int r = 0; r < L::NL; ++r)
            for (int k = 0; k < L::NF; ++k)
            {
                const float d2 = (k - cx) * (k - cx) + (r - cy) * (r - cy);
                if (d2 > 6.25f) continue;
                const float w = std::exp (-d2 / 2.0f);
                a[r * L::NF + k] = juce::jlimit (-lim, lim, a[r * L::NF + k] + sign * step * w);
            }
        n->setCustomLut (t);
        if (selectCustom) selectCustom();
        repaint();
    }

    juce::TextButton gainBtn { "Gain" }, pitchBtn { "Pitch" }, fromPresetBtn { "Edit current map" }, smoothBtn { "Smooth" }, clearBtn { "Clear" };
    juce::Rectangle<float> grid;
    juce::Point<float> hover { -1, -1 };
    bool pitchLayer = false, strokeStarted = false;
};
} // namespace sgui
