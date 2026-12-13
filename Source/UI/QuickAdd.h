// =============================================================================
//  Spectra Grid - quick-add popup: type to search, browse by
//  category, keyboard driven (Up/Down/Enter/Esc), plugins included
// =============================================================================
#pragma once
#include "Theme.h"
#include "UserPresetTrash.h"
#include "../Core/SGSearch.h"
#include <set>
#include <map>
#include <utility>

namespace sgui
{
class QuickAdd : public juce::Component, private juce::TextEditor::Listener
{
public:
    struct Item
    {
        juce::String name, id, help, sub;   // id = module type, or plugin identifier for plugins
        int cat = 0;
        bool plugin = false;
        bool compatible = true;
        float fit = 1.0f;                   // v37: 0..1 how well it fits the dragged cable
    };

    QuickAdd()
    {
        addAndMakeVisible (search);
        addAndMakeVisible (closeBtn);
        closeBtn.setButtonText ("x");
        closeBtn.setTooltip ("Close this browser (Esc)");
        closeBtn.onClick = [this] { dismiss(); };
        addChildComponent (compatBtn);                    // v37
        compatBtn.setTooltip ("Show only modules that can take (or feed) the cable you are connecting");
        compatBtn.setWantsKeyboardFocus (false);
        compatBtn.onClick = [this] { compatOnly = compatBtn.getToggleState(); sel = 0; scroll = 0; refilter(); search.grabKeyboardFocus(); };
        search.setFont (uiFont (15.0f));
        search.setTextToShowWhenEmpty ("Type to search modules and plugins...", col::textDim);
        search.setColour (juce::TextEditor::backgroundColourId, col::bg);
        search.setColour (juce::TextEditor::outlineColourId, col::outline);
        search.setColour (juce::TextEditor::focusedOutlineColourId, col::accent);
        search.addListener (this);
        search.addMouseListener (&wheelForwarder, false);
        search.setWantsKeyboardFocus (true);
        setWantsKeyboardFocus (false);
        search.onReturnKey = [this] { pickSelected(); };
        search.onEscapeKey = [this] { dismiss(); };
    }

    // items: all modules + plugins; filterType >= 0: rank modules that have a matching port first
    void open (std::vector<Item> allItems, juce::Point<int> at, const juce::String& title)
    {
        items = std::move (allItems);
        pressedResult = -1;
        heading = title;
        filtering = std::any_of (items.begin(), items.end(), [] (const Item& i) { return ! i.compatible; });   // v37
        compatOnly = filtering;
        compatBtn.setVisible (filtering);
        compatBtn.setToggleState (compatOnly, juce::dontSendNotification);
        cat = -1; sel = 0; scroll = 0; multi.clear(); anchor = -1;
        search.setText ({}, juce::dontSendNotification);
        refilter();
        auto* parent = getParentComponent();
        const int w = 600, h = 480;
        auto r = juce::Rectangle<int> (at.x - 20, at.y - 16, w, h);
        if (parent) r = r.constrainedWithin (parent->getLocalBounds().reduced (4));
        setBounds (r);
        resized();                                         // v37: the compatible-only toggle may have appeared
        setVisible (true);
        toFront (false);
        search.grabKeyboardFocus();
    }

    std::function<void (const Item&)> onPick;
    std::function<void()> onDismiss;
    bool dragResults = false;
    // categories: the module categories by default; the panel editor uses its own
    // v16.13: categories >= kUserCat are your own (saved code / macros); their names are in userCats
    static constexpr int kUserCat = 1000;
    std::map<int, juce::String> userCats;
    std::function<juce::String (int)> catName = [this] (int c) { return c >= kUserCat ? (userCats.count (c) ? userCats[c] : juce::String ("Mine")) : juce::String (sg::categoryName ((sg::Category) c)); };
    std::function<juce::Colour (int)> catColour = [] (int c) { return c >= kUserCat ? juce::Colour (0xffffd166) : categoryColour ((sg::Category) c); };
    int numCats = (int) sg::Category::NumCategories;
    void setPlaceholder (const juce::String& t) { search.setTextToShowWhenEmpty (t, col::textDim); }
    static std::vector<juce::String>& recent() { static std::vector<juce::String> r; return r; }

    void dismiss() { setVisible (false); if (onDismiss) onDismiss(); }

    void scaleText (float delta)
    {
        if (delta == 0.0f) return;
        textScale = juce::jlimit (0.75f, 2.0f, textScale * (delta > 0.0f ? 1.1f : 1.0f / 1.1f));
        search.setFont (uiFont (15.0f * textScale));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (juce::Colours::black.withAlpha (0.45f)); g.fillRoundedRectangle (b.translated (0, 4), 9.0f);
        g.setColour (col::panel.withAlpha (0.98f)); g.fillRoundedRectangle (b.reduced (1.0f), 8.0f);
        g.setColour (col::accent.withAlpha (0.5f)); g.drawRoundedRectangle (b.reduced (1.0f), 8.0f, 1.0f);

        g.setColour (col::textDim); g.setFont (uiFont (10.5f * textScale, true));
        g.drawText (heading.toUpperCase(), titleArea, juce::Justification::centredLeft);
        g.drawText (juce::String ((int) shown.size()) + " results", titleArea, juce::Justification::centredRight);

        // categories
        g.setFont (uiFont (12.0f * textScale));
        g.saveState();
        g.reduceClipRegion (catArea);
        for (int i = catScroll; i < (int) catRows.size(); ++i)
        {
            auto r = catRect (i);
            if (r.getY() > catArea.getBottom()) break;
            const int c = catRows[(size_t) i];
            const bool on = c == cat, hot = hoverCat == i;
            if (on || hot) { g.setColour ((on ? col::accent.withAlpha (0.22f) : col::panel2)); g.fillRoundedRectangle (r.toFloat(), 4.0f); }
            g.setColour (c < 0 ? col::text : catColour (c));
            g.fillEllipse ((float) r.getX() + 6.0f, (float) r.getCentreY() - 3.0f, 6.0f, 6.0f);
            g.setColour (c < 0 ? (on ? col::text : col::textDim) : catColour (c).withAlpha (on || hot ? 1.0f : 0.85f));   // shared Grid category colour
            const int count = countFor (c);
            g.drawText (c < 0 ? juce::String ("All") : catName (c), r.withTrimmedLeft (18), juce::Justification::centredLeft);
            g.setColour (col::textDim.withAlpha (0.7f)); g.setFont (uiFont (10.0f * textScale));
            g.drawText (juce::String (count), r.withTrimmedRight (6), juce::Justification::centredRight);
            g.setFont (uiFont (12.0f * textScale));
        }
        g.restoreState();
        if (catScroll > 0 || (int) catRows.size() - catScroll > catArea.getHeight() / catH())
        {
            // a small "more" marker inside the category column (wheel scrolls it)
            g.setColour (col::accent.withAlpha (0.8f)); g.setFont (uiFont (9.0f * textScale, true));
            auto more = catArea.withTrimmedRight (4);
            if ((int) catRows.size() - catScroll > catArea.getHeight() / catH()) g.drawText ("more v", more.removeFromBottom (11), juce::Justification::bottomRight);
            if (catScroll > 0) g.drawText ("^ more", catArea.withTrimmedRight (4).removeFromTop (11), juce::Justification::topRight);
        }
        g.setColour (col::outline); g.drawVerticalLine (listArea.getX() - 4, (float) listArea.getY(), (float) listArea.getBottom());

        // results
        g.saveState();
        g.reduceClipRegion (listArea);
        const int rows = listArea.getHeight() / rowH();
        for (int k = 0; k < rows + 1; ++k)
        {
            const int idx = scroll + k;
            if (idx >= (int) shown.size()) break;
            const auto& it = items[(size_t) shown[(size_t) idx]];
            auto r = juce::Rectangle<int> (listArea.getX(), listArea.getY() + k * rowH(), listArea.getWidth(), rowH());
            if (idx == sel || multi.count (shown[(size_t) idx])) { g.setColour (col::accent.withAlpha (idx == sel ? 0.25f : 0.18f)); g.fillRoundedRectangle (r.toFloat().reduced (1.0f), 4.0f); }
            else if (idx == hoverRow) { g.setColour (col::panel2); g.fillRoundedRectangle (r.toFloat().reduced (1.0f), 4.0f); }
            const auto cc = catColour (it.cat);
            g.setColour (cc); g.fillRoundedRectangle ((float) r.getX() + 6.0f, (float) r.getY() + 6.0f, 3.0f, (float) kRowH - 12.0f, 1.5f);
            g.setColour (it.compatible ? col::text : col::textDim);
            g.setFont (uiFont (13.0f * textScale, idx == sel));
            g.drawText (it.name, r.withTrimmedLeft (16).withWidth (r.getWidth() / 2), juce::Justification::centredLeft, true);
            g.setColour (col::textDim); g.setFont (uiFont (10.5f * textScale));
            g.drawText (it.sub, r.withTrimmedRight (8).withTrimmedLeft (r.getWidth() / 2), juce::Justification::centredRight, true);
        }
        if (marquee && ! band.isEmpty()) { g.setColour (col::accent.withAlpha (0.15f)); g.fillRect (band); g.setColour (col::accent); g.drawRect (band); }
        g.restoreState();
        if (shown.empty())
        {
            g.setColour (col::textDim); g.setFont (uiFont (12.5f * textScale));
            g.drawText ("Nothing found", listArea, juce::Justification::centred);
        }
        // help strip
        g.setColour (col::outline); g.drawHorizontalLine (helpArea.getY() - 3, 8.0f, (float) getWidth() - 8.0f);
        if (sel >= 0 && sel < (int) shown.size())
        {
            const auto& it = items[(size_t) shown[(size_t) sel]];
            g.setColour (col::textDim); g.setFont (uiFont (11.0f * textScale));
            g.drawFittedText (it.help, helpArea, juce::Justification::topLeft, 3, 0.9f);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 8);
        titleArea = r.removeFromTop (16);
        closeBtn.setBounds (getWidth() - 34, 4, 22, 20);
        titleArea = titleArea.withTrimmedRight (30);
        if (compatBtn.isVisible()) compatBtn.setBounds (titleArea.removeFromRight (150).withHeight (18).translated (0, -1));
        r.removeFromTop (4);
        search.setBounds (r.removeFromTop (juce::jmax (30, juce::roundToInt (15.0f * textScale * juce::jmax (1.0f, textScaleRef()) + 14.0f))));   // grows with the text size
        r.removeFromTop (8);
        helpArea = r.removeFromBottom (44);
        r.removeFromBottom (6);
        catArea = r.removeFromLeft (150);
        r.removeFromLeft (8);
        listArea = r;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int hc = catAt (e.getPosition()), hr = rowAt (e.getPosition());
        if (hc != hoverCat || hr != hoverRow) { hoverCat = hc; hoverRow = hr; repaint(); }
    }
    void mouseExit (const juce::MouseEvent&) override { hoverCat = hoverRow = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        pressedResult = -1; rightPressed = -1; marquee = false; band = {};
        const int c = catAt (e.getPosition());
        if (c >= 0) { cat = catRows[(size_t) c]; sel = 0; scroll = 0; multi.clear(); refilter (false); search.grabKeyboardFocus(); return; }
        const int r = rowAt (e.getPosition());
        const bool ctrl = e.mods.isCtrlDown() || e.mods.isCommandDown(), shift = e.mods.isShiftDown();
        // Windows-style selection of your own items (saved code, DSP Lab discoveries, Macros)
        if (listArea.contains (e.getPosition()) && r < 0)
        {
            // empty space: rubber band (left or right button); Ctrl / Shift keep the current selection
            marquee = true; bandStart = e.getPosition(); bandBase = (ctrl || shift) ? multi : std::set<int> {};
            if (! (ctrl || shift)) multi.clear();
            repaint(); return;
        }
        if (r >= 0 && isUser (shown[(size_t) r]))
        {
            const int item = shown[(size_t) r];
            if (e.mods.isPopupMenu())
            {
                if (! multi.count (item)) { multi = { item }; anchor = r; }
                sel = r; rightPressed = r; repaint(); return;            // menu on release, band on drag
            }
            if (shift)
            {
                if (anchor < 0 || anchor >= (int) shown.size()) anchor = r;
                if (! ctrl) multi.clear();
                for (int i = juce::jmin (anchor, r); i <= juce::jmax (anchor, r); ++i) if (isUser (shown[(size_t) i])) multi.insert (shown[(size_t) i]);
                sel = r; repaint(); return;
            }
            if (ctrl)
            {
                if (! multi.erase (item)) multi.insert (item);
                anchor = r; sel = r; repaint(); return;
            }
            if (! multi.count (item) || multi.size() == 1) multi = { item };
            anchor = r;
        }
        else if (r >= 0) multi.clear();
        if (r >= 0 && e.mods.isPopupMenu()) { sel = r; repaint(); return; }
        if (r >= 0)
        {
            sel = r; repaint();
            if (dragResults && e.mods.isLeftButtonDown()) pressedResult = r;
            else if (! dragResults) pickSelected();
        }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (rightPressed >= 0 && ! marquee && e.getDistanceFromDragStart() > 4)
        { marquee = true; bandStart = e.getMouseDownPosition(); bandBase = (e.mods.isCtrlDown() || e.mods.isShiftDown()) ? multi : std::set<int> {}; }
        if (marquee)
        {
            band = juce::Rectangle<int> (bandStart, e.getPosition()).getIntersection (listArea);
            multi = bandBase;
            for (int k = 0; k <= visibleRows(); ++k)
            {
                const int idx = scroll + k;
                if (idx >= (int) shown.size()) break;
                const juce::Rectangle<int> rr (listArea.getX(), listArea.getY() + k * rowH(), listArea.getWidth(), rowH());
                if (rr.intersects (band) && isUser (shown[(size_t) idx])) multi.insert (shown[(size_t) idx]);
            }
            repaint(); return;
        }
        if (! dragResults || pressedResult < 0 || e.getDistanceFromDragStart() < 5
            || pressedResult >= (int) shown.size()) return;
        auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this);
        if (! container || container->isDragAndDropActive()) return;
        const auto& item = items[(size_t) shown[(size_t) pressedResult]];
        juce::Image preview (juce::Image::ARGB, 168, 25, true);
        juce::Graphics g (preview);
        g.setColour (col::accent);
        g.fillRoundedRectangle (preview.getBounds().toFloat(), 5.0f);
        g.setColour (col::bg);
        g.setFont (uiFont (11.0f, true));
        g.drawText (item.name, preview.getBounds().reduced (6, 0), juce::Justification::centredLeft, true);
        pressedResult = -1;
        container->startDragging (item.id, this, juce::ScaledImage (preview), false);
        if (container->isDragAndDropActive()) setVisible (false);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (marquee) { marquee = false; band = {}; rightPressed = -1; repaint(); search.grabKeyboardFocus(); return; }
        if (const int rp = std::exchange (rightPressed, -1); rp >= 0 && e.mods.isPopupMenu()) { showUserMenu (rp); return; }
        const int pressed = std::exchange (pressedResult, -1);
        if (dragResults && pressed >= 0 && pressed == rowAt (e.getPosition()) && e.getDistanceFromDragStart() < 5)
        {
            sel = pressed;
            pickSelected();
        }
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown())
        {
            const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
            if (dy != 0.0f) { scaleText (dy); return; }
        }
        if (catArea.contains (e.getPosition()))
        {
            const int vis = juce::jmax (1, catArea.getHeight() / catH());
            catScroll = juce::jlimit (0, juce::jmax (0, (int) catRows.size() - vis), catScroll - (int) std::round (d.deltaY * 8.0f));
            repaint(); return;
        }
        scroll = juce::jlimit (0, juce::jmax (0, (int) shown.size() - visibleRows()), scroll - (int) std::round (d.deltaY * 12.0f));
        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override { return handleKey (k); }

    // fuzzy score: prefix > word start > substring > subsequence; higher is better, < 0 = no match
    static int score (const juce::String& query, const Item& it)
    {
        if (query.isEmpty()) return 1;
        const auto name = it.name.toLowerCase();
        int best = -1;
        juce::StringArray words; words.addTokens (query, " ", {});
        int total = 0;
        for (auto& w : words)
        {
            if (w.isEmpty()) continue;
            int s = -1;
            if (name.startsWith (w)) s = 100;
            else if (name.contains (" " + w) || name.contains ("-" + w)) s = 80;
            else if (name.contains (w)) s = 60;
            else if (it.id.toLowerCase().contains (w)) s = 45;
            else if (it.sub.toLowerCase().contains (w)) s = 35;
            else if (w.length() > 2 && it.help.toLowerCase().contains (w)) s = 20;
            else
            {
                int pos = 0, hit = 0;
                for (auto ch : w) { const int f = name.indexOfChar (pos, ch); if (f < 0) break; pos = f + 1; ++hit; }
                if (hit == w.length() && w.length() > 1) s = 10;
            }
            if (s < 0)
            {
                // v37: typo tolerance - the same fuzzy scorer as the module browser
                const float f = sg::search::score (w.toStdString(), { it.name.toStdString(), it.id.toStdString(), it.sub.toStdString(), it.help.toStdString() });
                if (f < 0.5f) return -1;
                s = juce::roundToInt (f * 40.0f);
            }
            total += s;
        }
        best = total;
        return best;
    }
    // v37: "compatible only" toggle (shown while a cable is being connected)
    juce::ToggleButton compatBtn { "Compatible only" };
    bool compatOnly = false, filtering = false;

private:
    struct WheelForwarder : juce::MouseListener
    {
        QuickAdd& owner;
        explicit WheelForwarder (QuickAdd& q) : owner (q) {}
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
        {
            if (e.mods.isCtrlDown() || e.mods.isCommandDown())
            {
                const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
                if (dy != 0.0f) owner.scaleText (dy);
            }
        }
    } wheelForwarder { *this };

    static constexpr int kRowH = 24, kCatH = 19;
    bool handleKey (const juce::KeyPress& k)
    {
        if (k.isKeyCode (juce::KeyPress::downKey)) { setSel (sel + 1); return true; }
        if (k.isKeyCode (juce::KeyPress::upKey)) { setSel (sel - 1); return true; }
        if (k.isKeyCode (juce::KeyPress::pageDownKey)) { setSel (sel + visibleRows()); return true; }
        if (k.isKeyCode (juce::KeyPress::pageUpKey)) { setSel (sel - visibleRows()); return true; }
        if (k.isKeyCode (juce::KeyPress::tabKey))
        {
            int i = 0; for (; i < (int) catRows.size(); ++i) if (catRows[(size_t) i] == cat) break;
            i = (i + (k.getModifiers().isShiftDown() ? -1 : 1) + (int) catRows.size()) % (int) catRows.size();
            cat = catRows[(size_t) i]; sel = 0; scroll = 0; refilter (false); return true;
        }
        if (k.isKeyCode (juce::KeyPress::escapeKey)) { dismiss(); return true; }
        if (k.isKeyCode (juce::KeyPress::returnKey)) { pickSelected(); return true; }
        return false;
    }
    struct SearchKeys : public juce::KeyListener
    {
        QuickAdd& o; explicit SearchKeys (QuickAdd& q) : o (q) {}
        bool keyPressed (const juce::KeyPress& k, juce::Component*) override
        {
            if (k.isKeyCode (juce::KeyPress::deleteKey) && ! o.multi.empty() && o.search.getText().isEmpty()) { o.deleteSelectedUserItems(); return true; }
            if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::tabKey)
                || k.isKeyCode (juce::KeyPress::pageUpKey) || k.isKeyCode (juce::KeyPress::pageDownKey)) return o.handleKey (k);
            return false;
        }
    } searchKeys { *this };

    void parentHierarchyChanged() override { search.removeKeyListener (&searchKeys); search.addKeyListener (&searchKeys); }
    void textEditorTextChanged (juce::TextEditor&) override { sel = 0; scroll = 0; refilter(); }

    int rowH() const { return juce::jmax (18, juce::roundToInt (kRowH * textScale)); }
    int visibleRows() const { return juce::jmax (1, listArea.getHeight() / rowH()); }
    void setSel (int s)
    {
        if (shown.empty()) return;
        sel = juce::jlimit (0, (int) shown.size() - 1, s);
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + visibleRows()) scroll = sel - visibleRows() + 1;
        repaint();
    }
    // the category column shrinks its rows to fit (and scrolls with the wheel if it still does not)
    int catH() const { return juce::jmax (juce::roundToInt (kCatH * textScale), catRows.empty() ? kCatH : catArea.getHeight() / juce::jmax (1, (int) catRows.size())); }
    juce::Rectangle<int> catRect (int i) const { return { catArea.getX(), catArea.getY() + (i - catScroll) * catH(), catArea.getWidth(), catH() }; }
    int catAt (juce::Point<int> p) const
    {
        if (! catArea.contains (p)) return -1;
        for (int i = catScroll; i < (int) catRows.size(); ++i) if (catRect (i).contains (p)) return i;
        return -1;
    }
    int rowAt (juce::Point<int> p) const
    {
        if (! listArea.contains (p)) return -1;
        const int idx = scroll + (p.y - listArea.getY()) / rowH();
        return idx < (int) shown.size() ? idx : -1;
    }
    int countFor (int c) const
    {
        const auto q = search.getText().trim().toLowerCase();
        int n = 0;
        for (auto& it : items) if ((c < 0 || it.cat == c) && score (q, it) >= 0) ++n;
        return n;
    }
    void refilter (bool rebuildCats = true)
    {
        const auto q = search.getText().trim().toLowerCase();
        std::vector<std::pair<int, int>> scored;
        for (int i = 0; i < (int) items.size(); ++i)
        {
            const auto& it = items[(size_t) i];
            if (cat >= 0 && it.cat != cat) continue;
            if (compatOnly && ! it.compatible) continue;            // v37: only modules that fit the cable
            int s = score (q, it);
            if (s < 0) continue;
            if (it.compatible) s += 30;
            s += juce::roundToInt (it.fit * 40.0f);
            if (q.isEmpty())
            {
                auto& rc = recent();
                const auto f = std::find (rc.begin(), rc.end(), it.id);
                if (f != rc.end()) s += 200 - (int) (f - rc.begin());
                s -= it.cat;                   // keep category order when idle
            }
            scored.push_back ({ s, i });
        }
        std::stable_sort (scored.begin(), scored.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        shown.clear();
        for (auto& [s, i] : scored) shown.push_back (i);
        if (rebuildCats)
        {
            catRows.clear(); catRows.push_back (-1);
            std::set<int> used;
            for (auto& it : items) used.insert (it.cat);
            for (int c : used) if (c < numCats || c >= kUserCat) catRows.push_back (c);      // built-in order, then yours
            catScroll = 0;
        }
        sel = juce::jlimit (0, juce::jmax (0, (int) shown.size() - 1), sel);
        repaint();
    }
    void pickSelected()
    {
        if (sel < 0 || sel >= (int) shown.size()) return;
        const auto it = items[(size_t) shown[(size_t) sel]];
        auto& rc = recent();
        rc.erase (std::remove (rc.begin(), rc.end(), it.id), rc.end());
        rc.insert (rc.begin(), it.id);
        if (rc.size() > 12) rc.resize (12);
        setVisible (false);
        if (onPick) onPick (it);
    }

    // ---- your own items: selection and the standard context menu --------------------------------------------
    bool isUser (int item) const
    {
        if (item < 0 || item >= (int) items.size()) return false;
        const auto& id = items[(size_t) item].id;
        return id.startsWith ("sgcode:") || id.startsWith ("sgmacro:");
    }
    static juce::File fileOf (const Item& it) { return juce::File (it.id.fromFirstOccurrenceOf (":", false, false)); }
    juce::Array<juce::File> selectedFiles() const
    {
        juce::Array<juce::File> f;
        for (int i : multi) if (isUser (i)) f.addIfNotAlreadyThere (fileOf (items[(size_t) i]));
        return f;
    }
    void removeItemsFor (const juce::Array<juce::File>& gone)
    {
        items.erase (std::remove_if (items.begin(), items.end(), [&] (const Item& it)
                     { return (it.id.startsWith ("sgcode:") || it.id.startsWith ("sgmacro:")) && gone.contains (fileOf (it)) && ! fileOf (it).existsAsFile(); }), items.end());
        multi.clear(); anchor = -1; sel = 0; refilter (false);
    }
    void deleteSelectedUserItems()
    {
        const auto files = selectedFiles();
        if (files.isEmpty()) return;
        juce::Component::SafePointer<QuickAdd> safe (this);
        trashUserItems (*this, files, [safe, files] { if (safe != nullptr) safe->removeItemsFor (files); });
    }
    void showUserMenu (int row)
    {
        if (row < 0 || row >= (int) shown.size()) return;
        const auto item = items[(size_t) shown[(size_t) row]];
        const auto file = fileOf (item);
        const auto files = selectedFiles();
        juce::PopupMenu m;
        m.addItem (1, "Add to Grid", files.size() <= 1);
        m.addSeparator();
        m.addItem (2, "Rename...", files.size() == 1);
        m.addItem (3, files.size() > 1 ? "Duplicate " + juce::String (files.size()) + " selected items" : juce::String ("Duplicate"), ! files.isEmpty());
        m.addItem (4, files.size() > 1 ? "Delete " + juce::String (files.size()) + " selected items..." : juce::String ("Delete..."), ! files.isEmpty());
        m.addSeparator();
        m.addItem (5, "Show in Explorer", file.exists());
        m.addItem (6, "Copy name");
        m.addItem (7, "Select all of your items in this view");
        juce::Component::SafePointer<QuickAdd> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, row, item, file, files] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (r == 1) { safe->sel = row; safe->pickSelected(); return; }
            if (r == 2) askText (safe.getComponent(), "Rename", "New file name:", file.getFileNameWithoutExtension(), [safe, item, file] (const juce::String& nm)
            {
                juce::File renamed;
                if (safe == nullptr || ! renameFile (file, nm, &renamed)) return;
                for (auto& it : safe->items)
                    if (it.id == item.id) { it.id = item.id.upToFirstOccurrenceOf (":", true, false) + renamed.getFullPathName(); it.name = renamed.getFileNameWithoutExtension(); }
                safe->refilter (false);
            }, true);
            if (r == 3)
            {
                for (const auto& f : files)
                {
                    const auto copy = f.getParentDirectory().getNonexistentChildFile (f.getFileNameWithoutExtension() + " Copy", f.getFileExtension());
                    if (! f.copyFileTo (copy)) continue;
                    for (const auto& it : std::vector<Item> (safe->items))
                        if ((it.id.startsWith ("sgcode:") || it.id.startsWith ("sgmacro:")) && fileOf (it) == f)
                        { auto dup = it; dup.id = it.id.upToFirstOccurrenceOf (":", true, false) + copy.getFullPathName(); dup.name = copy.getFileNameWithoutExtension(); safe->items.push_back (dup); break; }
                }
                safe->refilter (false);
            }
            if (r == 4) safe->deleteSelectedUserItems();
            if (r == 5) file.revealToUser();
            if (r == 6) juce::SystemClipboard::copyTextToClipboard (item.name);
            if (r == 7) { safe->multi.clear(); for (int i : safe->shown) if (safe->isUser (i)) safe->multi.insert (i); safe->repaint(); }
        });
    }
    std::set<int> multi, bandBase;             // item indices of your selected items
    int anchor = -1, rightPressed = -1;
    bool marquee = false;
    juce::Point<int> bandStart;
    juce::Rectangle<int> band;

    juce::TextEditor search;
    juce::TextButton closeBtn;
    std::vector<Item> items;
    std::vector<int> shown, catRows;
    int cat = -1, sel = 0, scroll = 0, hoverCat = -1, hoverRow = -1, catScroll = 0;
    int pressedResult = -1;
    juce::String heading;
    float textScale = 1.0f;
    juce::Rectangle<int> titleArea, catArea, listArea, helpArea;
};

} // namespace sgui
