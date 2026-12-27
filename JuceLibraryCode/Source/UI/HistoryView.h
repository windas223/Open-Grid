#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include <algorithm>
namespace sgui {
    struct HistoryView : juce::Component, juce::ListBoxModel
    {
        HistoryView();
        void refresh (SpectraGridProcessor&);
        void paint (juce::Graphics&) override;
        void resized() override;
        int getNumRows() override { return (int) rows.size(); }
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        juce::String getNameForRow (int) override;
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { activate (row); }
        void returnKeyPressed (int row) override { activate (row); }
        void selectedRowsChanged (int row) override;
        void activate (int row);
        std::function<void (int)> onRestore;
        juce::TextButton close { "Close" }, restore { "Restore selected" };
        std::vector<SpectraGridProcessor::HistoryRow> rows;
        sgui::ZoomListBox list { "Edit history", this };
        float textScale = 1.0f;                              // v35: Ctrl + wheel
        void zoomText (float d) { textScale = sgui::zoomStep (textScale, d); list.setRowHeight (juce::roundToInt (38.0f * textScale)); list.updateContent(); repaint(); }
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
        { if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && sgui::wheelOf (d) != 0.0f) zoomText (sgui::wheelOf (d)); else juce::Component::mouseWheelMove (e, d); }
        int version = -1;
    };

inline HistoryView::HistoryView()
{
    setOpaque (true);
    addAndMakeVisible (list);
    addAndMakeVisible (close);
    addAndMakeVisible (restore);
    list.setRowHeight (32);
    list.onZoomWheel = [this] (float d) { zoomText (d); };
    // borderless list on the card surface (no dark frame around the area)
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    list.setOutlineThickness (0);
    restore.setButtonText ("Restore state");
    restore.setTooltip ("Restore the selected state (double-click a row does the same)");
    close.setTooltip ("Close the history (Esc)");
    restore.setColour (juce::TextButton::buttonColourId, sgui::col::accent.withAlpha (0.28f));
    restore.onClick = [this] { activate (list.getSelectedRow()); };
    restore.setEnabled (false);
}

inline void HistoryView::refresh (SpectraGridProcessor& proc)
{
    if (version == proc.getHistoryVersion()) return;
    version = proc.getHistoryVersion();
    rows = proc.historyRows();
    resized();
    list.updateContent();
    const auto current = std::find_if (rows.begin(), rows.end(), [] (const auto& row) { return row.steps == 0; });
    list.selectRow ((int) std::distance (rows.begin(), current));
    selectedRowsChanged (list.getSelectedRow());
    list.repaint();
    repaint();
}

inline static juce::Rectangle<int> historyCard (juce::Rectangle<int> bounds, int contentHeight)
{
    auto r = bounds.reduced (12);
    return r.removeFromTop (juce::jmin (r.getHeight(), 90 + contentHeight));
}

inline void HistoryView::paint (juce::Graphics& g)
{
    const sgui::ScopedTextScale sts (textScale);
    g.fillAll (col::bg);
    auto card = historyCard (getLocalBounds(), list.getRowHeight() * juce::jmax (1, getNumRows())).toFloat();
    g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (card, 10.0f);
    g.setColour (juce::Colour (0xff303a45)); g.drawRoundedRectangle (card.reduced (0.5f), 10.0f, 1.0f);
    auto area = card.reduced (20.0f, 16.0f);
    auto head = area.removeFromTop (44.0f);
    g.setColour (col::text); g.setFont (uiFont (19.0f, true));
    g.drawText ("Edit History", head.removeFromTop (26.0f), juce::Justification::centredLeft);
    int earlier = 0, redo = 0;
    for (auto& r : rows) { earlier += r.steps < 0 ? 1 : 0; redo += r.steps > 0 ? 1 : 0; }
    g.setColour (col::textDim); g.setFont (uiFont (12.0f));
    g.drawText (juce::String (earlier) + " earlier  " + juce::String::fromUTF8 ("\xc2\xb7") + "  " + juce::String (redo) + " redo  "
                + juce::String::fromUTF8 ("\xc2\xb7") + "  double-click a row to restore it", head, juce::Justification::centredLeft, true);
    g.setColour (juce::Colour (0xff303a45));
    g.fillRect (juce::Rectangle<float> (area.getX(), area.getY() + 6.0f, area.getWidth(), 1.0f));
}

inline void HistoryView::resized()
{
    list.setRowHeight (juce::jmax (32, juce::roundToInt (25.0f * textScale)));
    auto area = historyCard (getLocalBounds(), list.getRowHeight() * juce::jmax (1, getNumRows())).reduced (20, 16);
    auto bar = area.removeFromTop (44).removeFromTop (30);
    close.setBounds (bar.removeFromRight (72));
    bar.removeFromRight (8);
    restore.setBounds (bar.removeFromRight (130));
    area.removeFromTop (14);
    list.setBounds (area);
}

inline juce::String HistoryView::getNameForRow (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumRows())) return {};
    const auto& row = rows[(size_t) index];
    return (row.steps == 0 ? "Current: " : row.steps > 0 ? "Redo: " : "Earlier: ") + row.label;
}

inline void HistoryView::paintListBoxItem (int index, juce::Graphics& g, int w, int h, bool selected)
{
    const sgui::ScopedTextScale sts (textScale);
    if (! juce::isPositiveAndBelow (index, getNumRows())) return;
    const auto& row = rows[(size_t) index];
    const bool current = row.steps == 0, isRedo = row.steps > 0;
    auto rr = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (2.0f, 2.0f);
    if (selected || current)
    {
        g.setColour (col::accent.withAlpha (selected ? 0.14f : 0.07f)); g.fillRoundedRectangle (rr, 6.0f);
        if (selected) { g.setColour (col::accent.withAlpha (0.35f)); g.drawRoundedRectangle (rr.reduced (0.5f), 6.0f, 1.0f); }
    }
    // timeline: a line through every row, a dot per state (filled = current, hollow = redo)
    const float lx = 18.0f, cy = (float) h * 0.5f;
    g.setColour (juce::Colour (0xff303a45));
    g.fillRect (lx - 0.75f, index == 0 ? cy : 0.0f, 1.5f, index == getNumRows() - 1 ? cy : (float) h - (index == 0 ? cy : 0.0f));
    const auto dot = juce::Rectangle<float> (lx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
    g.setColour (col::bg); g.fillEllipse (dot);
    if (current) { g.setColour (col::accent); g.fillEllipse (dot); g.setColour (col::accent.withAlpha (0.25f)); g.drawEllipse (dot.expanded (3.0f), 2.0f); }
    else { g.setColour (isRedo ? col::textDim.withAlpha (0.6f) : juce::Colour (0xff9ba9b9)); g.drawEllipse (dot.reduced (1.0f), 1.6f); }
    auto area = juce::Rectangle<int> (w, h).withTrimmedLeft (36).withTrimmedRight (12);
    // state chip
    const juce::String chip = current ? "CURRENT" : isRedo ? "REDO" : "EARLIER";
    g.setFont (uiFont (10.0f, true));
    const int cw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), chip) + 16;
    auto chipR = area.removeFromLeft (juce::jmax (cw, juce::roundToInt (70.0f * textScale))).withSizeKeepingCentre (cw, juce::roundToInt (18.0f * textScale)).toFloat();
    const auto cc = current ? col::accent : isRedo ? col::textDim : juce::Colour (0xff9ba9b9);
    g.setColour (cc.withAlpha (0.14f)); g.fillRoundedRectangle (chipR, chipR.getHeight() * 0.5f);
    g.setColour (cc); g.drawText (chip, chipR, juce::Justification::centred);
    area.removeFromLeft (10);
    if (row.time.toMilliseconds() > 0)
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.5f));
        g.drawText (row.time.formatted ("%H:%M:%S"), area.removeFromRight (juce::roundToInt (70.0f * textScale)), juce::Justification::centredRight);
    }
    g.setFont (uiFont (13.0f, current));
    g.setColour (current ? col::text : isRedo ? col::textDim : juce::Colour (0xffc5cdd7));
    g.drawText (row.label, area, juce::Justification::centredLeft, true);
}

inline void HistoryView::selectedRowsChanged (int row)
{
    restore.setEnabled (juce::isPositiveAndBelow (row, getNumRows()) && rows[(size_t) row].steps != 0);
}

inline void HistoryView::activate (int row)
{
    if (onRestore && juce::isPositiveAndBelow (row, getNumRows()) && rows[(size_t) row].steps != 0)
        onRestore (rows[(size_t) row].steps);
}


}
