// =============================================================================
//  Open Grid - Help Center: native, offline documentation browser (no WebView).
//  Markdown rendering (headings, bold/italic, lists, tables, links, quotes,
//  syntax-highlighted code with Copy Code), icon categories, full-text search
//  with highlighted matches, breadcrumbs, Back / Forward and article contents.
// =============================================================================
#pragma once
#include "Theme.h"
#include "CodeLibrary.h"
#include "BuildSystem.h"
#include <set>

namespace sgui
{
//==============================================================================
//  Markdown view: lays the document out into blocks for a given width
class MarkdownView final : public juce::Component
{
public:
    juce::Colour headColour { col::text };        // v70: headings in the help chapter's colour
public:
    struct Card { juce::String title, text, target; int icon = 0; juce::Rectangle<float> r; };
    std::function<void (const juce::String&)> onLink;           // "doc:N", "#anchor", "cat:Name", "home", or a URL
    std::function<void (int)> onDrawIcon;                       // unused hook (icons are drawn by the panel helper)

    void setMarkdown (const juce::String& md, const juce::String& query, float scale)
    {
        source = md; highlight = query.trim(); textScale = scale; cards.clear(); relayout();
    }
    void setCards (const juce::String& introMd, std::vector<Card> c, float scale)
    {
        source = introMd; highlight = {}; textScale = scale; cards = std::move (c); relayout();
    }
    void setScale (float s) { textScale = s; relayout(); }
    // headings for the article contents (title, y)
    std::vector<std::pair<juce::String, float>> headings() const
    {
        std::vector<std::pair<juce::String, float>> h;
        for (auto& b : blocks) if (b.type == Heading && b.level <= 3) h.push_back ({ b.plain, b.y });
        return h;
    }
    float anchorY (const juce::String& slug) const
    {
        for (auto& b : blocks) if (b.type == Heading && slugOf (b.plain) == slug) return b.y;
        return -1.0f;
    }
    float firstHighlightY() const
    {
        for (auto& b : blocks) if (! b.marks.empty()) return b.y + b.marks.front().getY();
        return -1.0f;
    }
    static juce::String slugOf (juce::String t)
    {
        t = t.toLowerCase().trim();
        juce::String out;
        for (auto c : t)
        {
            if (juce::CharacterFunctions::isLetterOrDigit (c)) out << juce::String::charToString (c);
            else if (c == ' ' || c == '-') out << "-";
        }
        return out;
    }

    void resized() override { if (getWidth() != lastW) relayout(); }

    void paint (juce::Graphics& g) override
    {
        const auto clip = g.getClipBounds().toFloat();
        for (auto& b : blocks)
        {
            if (b.y > clip.getBottom() || b.y + b.h < clip.getY()) continue;
            paintBlock (g, b);
        }
        for (auto& c : cards) paintCard (g, c);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (hitLink (e.position).isNotEmpty() || hitCopy (e.position) >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        const int hc = hitCard (e.position);
        if (hc != hoverCard) { hoverCard = hc; repaint(); }
    }
    void mouseExit (const juce::MouseEvent&) override { if (hoverCard >= 0) { hoverCard = -1; repaint(); } }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown()) return;
        if (const int c = hitCopy (e.position); c >= 0)
        {
            juce::SystemClipboard::copyTextToClipboard (blocks[(size_t) c].code);
            copiedBlock = c; repaint();
            juce::Timer::callAfterDelay (1400, [safe = juce::Component::SafePointer<MarkdownView> (this)] { if (safe) { safe->copiedBlock = -1; safe->repaint(); } });
            return;
        }
        if (const int c = hitCard (e.position); c >= 0) { if (onLink) onLink (cards[(size_t) c].target); return; }
        if (auto l = hitLink (e.position); l.isNotEmpty() && onLink) onLink (l);
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (cards.empty()) return false;
        if (k.isKeyCode (juce::KeyPress::rightKey) || k.isKeyCode (juce::KeyPress::tabKey)) { focusCard = (focusCard + 1) % (int) cards.size(); repaint(); return true; }
        if (k.isKeyCode (juce::KeyPress::leftKey)) { focusCard = (focusCard + (int) cards.size() - 1) % (int) cards.size(); repaint(); return true; }
        if (k.isKeyCode (juce::KeyPress::returnKey) && focusCard >= 0 && onLink) { onLink (cards[(size_t) focusCard].target); return true; }
        return false;
    }

    // small vector icons shared by categories and cards
    static void drawIcon (juce::Graphics& g, juce::Rectangle<float> r, int kind, juce::Colour c)
    {
        juce::Path p;
        const float x = r.getX(), y = r.getY(), w = r.getWidth(), h = r.getHeight();
        switch (kind)
        {
            case 0: // book
                p.addRoundedRectangle (x + w * 0.12f, y + h * 0.12f, w * 0.76f, h * 0.76f, 2.0f);
                p.startNewSubPath (x + w * 0.5f, y + h * 0.12f); p.lineTo (x + w * 0.5f, y + h * 0.88f); break;
            case 1: // star
                p.addStar ({ x + w * 0.5f, y + h * 0.52f }, 5, w * 0.2f, w * 0.46f, 0.0f); break;
            case 2: // play
                p.addTriangle (x + w * 0.25f, y + h * 0.15f, x + w * 0.25f, y + h * 0.85f, x + w * 0.85f, y + h * 0.5f); break;
            case 3: // patch: two nodes and a cable
                p.addRoundedRectangle (x, y + h * 0.2f, w * 0.36f, h * 0.36f, 2.0f);
                p.addRoundedRectangle (x + w * 0.64f, y + h * 0.44f, w * 0.36f, h * 0.36f, 2.0f);
                p.startNewSubPath (x + w * 0.36f, y + h * 0.38f); p.cubicTo (x + w * 0.55f, y + h * 0.38f, x + w * 0.45f, y + h * 0.62f, x + w * 0.64f, y + h * 0.62f); break;
            case 4: // pencil / editor
                p.startNewSubPath (x + w * 0.15f, y + h * 0.85f); p.lineTo (x + w * 0.25f, y + h * 0.6f); p.lineTo (x + w * 0.7f, y + h * 0.15f);
                p.lineTo (x + w * 0.85f, y + h * 0.3f); p.lineTo (x + w * 0.4f, y + h * 0.75f); p.closeSubPath(); break;
            case 5: // list / reference
                for (int i = 0; i < 3; ++i) { const float yy = y + h * (0.25f + 0.25f * (float) i); p.addEllipse (x + w * 0.08f, yy - 1.5f, 3.0f, 3.0f); p.startNewSubPath (x + w * 0.3f, yy); p.lineTo (x + w * 0.92f, yy); }
                break;
            case 6: // flask (DSP Lab)
                p.startNewSubPath (x + w * 0.38f, y + h * 0.1f); p.lineTo (x + w * 0.38f, y + h * 0.42f); p.lineTo (x + w * 0.12f, y + h * 0.88f);
                p.lineTo (x + w * 0.88f, y + h * 0.88f); p.lineTo (x + w * 0.62f, y + h * 0.42f); p.lineTo (x + w * 0.62f, y + h * 0.1f); break;
            case 7: // wave
                p.startNewSubPath (x, y + h * 0.5f);
                for (int i = 1; i <= 16; ++i) p.lineTo (x + w * (float) i / 16.0f, y + h * (0.5f - 0.32f * std::sin ((float) i / 16.0f * juce::MathConstants<float>::twoPi)));
                break;
            case 8: // cube (modules)
                p.addRoundedRectangle (x + w * 0.15f, y + h * 0.15f, w * 0.7f, h * 0.7f, 3.0f);
                p.addRectangle (x + w * 0.15f, y + h * 0.15f, w * 0.7f, h * 0.18f); break;
            case 9: // panel (sliders)
                for (int i = 0; i < 3; ++i) { const float xx = x + w * (0.22f + 0.28f * (float) i); p.startNewSubPath (xx, y + h * 0.12f); p.lineTo (xx, y + h * 0.88f);
                                              p.addEllipse (xx - 2.5f, y + h * (0.3f + 0.2f * (float) i) - 2.5f, 5.0f, 5.0f); }
                break;
            default: // build (box with arrow)
                p.addRoundedRectangle (x + w * 0.12f, y + h * 0.4f, w * 0.76f, h * 0.5f, 2.0f);
                p.startNewSubPath (x + w * 0.5f, y + h * 0.08f); p.lineTo (x + w * 0.5f, y + h * 0.62f);
                p.startNewSubPath (x + w * 0.32f, y + h * 0.44f); p.lineTo (x + w * 0.5f, y + h * 0.62f); p.lineTo (x + w * 0.68f, y + h * 0.44f); break;
        }
        g.setColour (c);
        g.strokePath (p, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

private:
    enum Type { Para, Heading, Bullet, Number, Quote, Code, Table, Rule };
    struct LinkRun { juce::Range<int> chars; juce::String target; };
    struct Cell { std::unique_ptr<juce::TextLayout> layout; std::vector<LinkRun> links; std::vector<juce::Range<int>> hits; };
    struct Block
    {
        Type type = Para; int level = 0, indent = 0;
        juce::String plain, code, marker;
        std::unique_ptr<juce::TextLayout> layout;
        std::vector<LinkRun> links; std::vector<juce::Range<int>> hits;
        float y = 0, h = 0, textX = 0, textY = 0;
        std::vector<juce::Rectangle<float>> marks;                     // search highlights (block-local)
        std::vector<std::pair<juce::Rectangle<float>, juce::String>> linkRects;
        std::vector<std::vector<Cell>> rows; std::vector<float> colW, rowH;
        juce::Rectangle<float> copyR;
    };
    std::vector<Block> blocks;
    std::vector<Card> cards;
    juce::String source, highlight;
    float textScale = 1.0f;
    int lastW = -1, hoverCard = -1, focusCard = -1, copiedBlock = -1;

    float S() const noexcept { return textScale * juce::jmax (0.5f, textScaleRef()); }
    juce::Font body() const { return juce::Font (juce::FontOptions (14.0f * S())); }
    juce::Font mono() const { return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.5f * S(), juce::Font::plain)); }

    // ---------------------------------------------------------------- inline markdown -> attributed string
    struct Builder
    {
        juce::AttributedString as; juce::String plain;
        std::vector<LinkRun> links; std::vector<juce::Range<int>> hits;
        juce::String query;
        void emit (const juce::String& t, const juce::Font& f, juce::Colour c, const juce::String& link = {})
        {
            if (t.isEmpty()) return;
            const int start = plain.length();
            // split around search matches so they become their own runs
            juce::String rest = t;
            int offset = 0;
            while (rest.isNotEmpty())
            {
                const int m = query.length() >= 2 ? rest.indexOfIgnoreCase (query) : -1;
                if (m < 0) { as.append (rest, f, c); plain << rest; break; }
                if (m > 0) { as.append (rest.substring (0, m), f, c); plain << rest.substring (0, m); }
                const int hs = start + offset + m;
                as.append (rest.substring (m, m + query.length()), f, col::bg);
                plain << rest.substring (m, m + query.length());
                hits.push_back ({ hs, hs + query.length() });
                offset += m + query.length();
                rest = rest.substring (m + query.length());
            }
            if (link.isNotEmpty()) links.push_back ({ { start, plain.length() }, link });
        }
        void inlineMd (const juce::String& s, const juce::Font& f, juce::Colour c, const juce::Font& monoF)
        {
            juce::String cur; bool bold = false, ital = false;
            auto fontNow = [&] { auto x = f; if (bold) x = x.boldened(); if (ital) x = x.italicised(); return x; };
            auto flush = [&] { emit (cur, fontNow(), bold ? col::text : c); cur.clear(); };
            for (int i = 0; i < s.length(); ++i)
            {
                const auto ch = s[i];
                if (ch == '\\' && i + 1 < s.length()) { cur << juce::String::charToString (s[++i]); continue; }
                if (ch == '*' && s[i + 1] == '*') { flush(); bold = ! bold; ++i; continue; }
                if (ch == '*' && i + 1 < s.length() && s[i + 1] != ' ' && (ital || s.indexOf (i + 1, "*") > i + 1)) { flush(); ital = ! ital; continue; }
                if (ch == '`')
                {
                    const int e = s.indexOf (i + 1, "`");
                    if (e > i) { flush(); emit (s.substring (i + 1, e), monoF, juce::Colour (0xffe6c07b)); i = e; continue; }
                }
                if (ch == '[')
                {
                    const int close = s.indexOf (i, "](");
                    const int end = close > 0 ? s.indexOf (close, ")") : -1;
                    if (close > i && end > close)
                    {
                        flush();
                        emit (s.substring (i + 1, close), f, col::accent, s.substring (close + 2, end).trim());
                        i = end; continue;
                    }
                }
                cur << juce::String::charToString (ch);
            }
            flush();
        }
    };

    std::unique_ptr<juce::TextLayout> make (Builder& b, float width, juce::Justification j = juce::Justification::topLeft) const
    {
        b.as.setWordWrap (juce::AttributedString::byWord);
        b.as.setJustification (j);
        b.as.setLineSpacing (3.0f * S());
        auto l = std::make_unique<juce::TextLayout>();
        l->createLayout (b.as, juce::jmax (40.0f, width));
        return l;
    }

    // rectangles of the runs covering a character range (runs are split at link / match boundaries)
    static std::vector<juce::Rectangle<float>> rangeRects (const juce::TextLayout& l, juce::Range<int> r)
    {
        std::vector<juce::Rectangle<float>> out;
        for (int i = 0; i < l.getNumLines(); ++i)
        {
            const auto& line = l.getLine (i);
            const auto ly = line.getLineBoundsY();
            for (auto* run : line.runs)
                if (run->stringRange.intersects (r) || (run->stringRange.getStart() >= r.getStart() && run->stringRange.getEnd() <= r.getEnd() && ! run->stringRange.isEmpty()))
                {
                    const auto rx = run->getRunBoundsX();
                    out.push_back ({ line.lineOrigin.x + rx.getStart(), ly.getStart(), rx.getLength(), ly.getLength() });
                }
        }
        return out;
    }

    void syntax (Builder& b, const juce::String& code) const
    {
        static const juce::StringArray kw { "void","int","float","double","bool","auto","const","return","if","else","for","while","struct","class","static","inline",
                                            "true","false","in","out","param","var","buffer","namespace","template","typename","switch","case","break","std","SG_NAME",
                                            "SG_INPUT","SG_OUTPUT","SG_PARAM","SG_CHOICE","SG_TOGGLE","SG_UI","SG_DISPLAY","@init","@block","@sample","@draw","ui" };
        const auto mf = mono();
        juce::String tok;
        int i = 0;
        const int n = code.length();
        while (i < n)
        {
            const auto c = code[i];
            if (c == '/' && i + 1 < n && code[i + 1] == '/')
            {
                int e = code.indexOf (i, "\n"); if (e < 0) e = n;
                b.emit (code.substring (i, e), mf, col::textDim); i = e; continue;
            }
            if (c == '"' || c == '\'')
            {
                int e = i + 1; while (e < n && code[e] != c && code[e] != '\n') { if (code[e] == '\\') ++e; ++e; }
                e = juce::jmin (n, e + 1);
                b.emit (code.substring (i, e), mf, juce::Colour (0xff98c379)); i = e; continue;
            }
            if (juce::CharacterFunctions::isDigit (c))
            {
                int e = i; while (e < n && (juce::CharacterFunctions::isLetterOrDigit (code[e]) || code[e] == '.')) ++e;
                b.emit (code.substring (i, e), mf, juce::Colour (0xffd19a66)); i = e; continue;
            }
            if (juce::CharacterFunctions::isLetter (c) || c == '_' || c == '@')
            {
                int e = i + 1; while (e < n && (juce::CharacterFunctions::isLetterOrDigit (code[e]) || code[e] == '_')) ++e;
                const auto w = code.substring (i, e);
                b.emit (w, mf, kw.contains (w) ? col::accent : col::text); i = e; continue;
            }
            int e = i + 1;
            while (e < n && ! juce::CharacterFunctions::isLetterOrDigit (code[e]) && code[e] != '_' && code[e] != '@' && code[e] != '"' && code[e] != '\'' && code[e] != '/') ++e;
            b.emit (code.substring (i, e), mf, col::text.withAlpha (0.85f)); i = e;
        }
    }

    void relayout()
    {
        lastW = getWidth();
        blocks.clear();
        const float W = (float) juce::jmax (120, getWidth());
        const float pad = 4.0f, gap = 10.0f * S();
        float y = pad;
        const auto lines = juce::StringArray::fromLines (source);
        const auto bodyF = body();

        auto finishText = [&] (Block&& b, Builder& bd, float x, float width, float extraTop = 0, float extraBottom = 0)
        {
            b.plain = bd.plain; b.links = bd.links; b.hits = bd.hits;
            b.layout = make (bd, width);
            b.textX = x; b.textY = extraTop;
            b.h = b.layout->getHeight() + extraTop + extraBottom;
            b.y = y;
            for (auto& h : b.hits) for (auto r : rangeRects (*b.layout, h)) b.marks.push_back (r.translated (x, extraTop));
            for (auto& l : b.links) for (auto r : rangeRects (*b.layout, l.chars)) b.linkRects.push_back ({ r.translated (x, extraTop), l.target });
            y += b.h + gap;
            blocks.push_back (std::move (b));
        };

        for (int i = 0; i < lines.size(); )
        {
            auto line = lines[i];
            const auto t = line.trim();
            if (t.isEmpty()) { ++i; continue; }
            // fenced code
            if (t.startsWith ("```"))
            {
                juce::String code;
                ++i;
                while (i < lines.size() && ! lines[i].trim().startsWith ("```")) { code << lines[i] << "\n"; ++i; }
                ++i;
                code = code.trimEnd();
                Block b; b.type = Code; b.code = code;
                Builder bd; bd.query = highlight; syntax (bd, code);
                const float cp = 12.0f * S();
                finishText (std::move (b), bd, cp, W - 2 * cp, 30.0f * S(), cp);
                auto& bb = blocks.back();
                bb.copyR = { W - 88.0f * S(), 6.0f, 80.0f * S(), 20.0f * S() };
                continue;
            }
            // horizontal rule
            if (t == "---" || t == "***" || t == "___") { Block b; b.type = Rule; b.y = y; b.h = 10.0f; y += b.h + gap; blocks.push_back (std::move (b)); ++i; continue; }
            // heading
            if (t.startsWith ("#"))
            {
                int lv = 0; while (lv < t.length() && t[lv] == '#') ++lv;
                Block b; b.type = Heading; b.level = juce::jlimit (1, 6, lv);
                const float sz = lv <= 1 ? 23.0f : lv == 2 ? 19.0f : lv == 3 ? 16.0f : 14.5f;
                Builder bd; bd.query = highlight;
                bd.inlineMd (t.substring (lv).trim(), juce::Font (juce::FontOptions (sz * S(), juce::Font::bold)), headColour, mono());
                y += (lv <= 2 ? 8.0f : 4.0f) * S();
                finishText (std::move (b), bd, 0, W, 0, lv <= 2 ? 6.0f * S() : 0.0f);
                ++i; continue;
            }
            // table
            if (t.startsWith ("|"))
            {
                Block b; b.type = Table; b.y = y;
                std::vector<juce::StringArray> raw;
                while (i < lines.size() && lines[i].trim().startsWith ("|"))
                {
                    auto r = lines[i].trim();
                    if (! r.containsOnly ("|-: ")) { auto cells = juce::StringArray::fromTokens (r.substring (1, r.endsWith ("|") ? r.length() - 1 : r.length()), "|", ""); for (auto& c : cells) c = c.trim(); raw.push_back (cells); }
                    ++i;
                }
                int nc = 0; for (auto& r : raw) nc = juce::jmax (nc, r.size());
                if (nc == 0) continue;
                std::vector<float> len ((size_t) nc, 4.0f);
                for (auto& r : raw) for (int c = 0; c < r.size(); ++c) len[(size_t) c] = juce::jmax (len[(size_t) c], (float) juce::jmin (60, r[c].length()));
                float tot = 0; for (auto l : len) tot += l;
                const float cellPad = 8.0f * S();
                for (auto l : len) b.colW.push_back (juce::jmax (60.0f, W * l / tot));
                float sum = 0; for (auto w : b.colW) sum += w;
                for (auto& w : b.colW) w *= W / sum;
                for (size_t r = 0; r < raw.size(); ++r)
                {
                    std::vector<Cell> row; float rh = 0;
                    for (int c = 0; c < nc; ++c)
                    {
                        Builder bd; bd.query = highlight;
                        bd.inlineMd (raw[r][c], r == 0 ? bodyF.boldened() : bodyF, r == 0 ? col::text : col::text.withAlpha (0.92f), mono());
                        Cell cell; cell.links = bd.links; cell.hits = bd.hits;
                        cell.layout = make (bd, b.colW[(size_t) c] - 2 * cellPad);
                        rh = juce::jmax (rh, cell.layout->getHeight() + 2 * cellPad);
                        row.push_back (std::move (cell));
                    }
                    b.rows.push_back (std::move (row)); b.rowH.push_back (rh);
                }
                // links and highlights in cells -> block-local rectangles
                float ry = 0;
                for (size_t r = 0; r < b.rows.size(); ++r)
                {
                    float cx = 0;
                    for (size_t c = 0; c < b.rows[r].size(); ++c)
                    {
                        auto& cell = b.rows[r][c];
                        for (auto& h : cell.hits) for (auto rr : rangeRects (*cell.layout, h)) b.marks.push_back (rr.translated (cx + cellPad, ry + cellPad));
                        for (auto& l : cell.links) for (auto rr : rangeRects (*cell.layout, l.chars)) b.linkRects.push_back ({ rr.translated (cx + cellPad, ry + cellPad), l.target });
                        cx += b.colW[c];
                    }
                    ry += b.rowH[r];
                }
                b.h = ry; y += b.h + gap;
                blocks.push_back (std::move (b));
                continue;
            }
            // quote
            if (t.startsWith (">"))
            {
                juce::String q;
                while (i < lines.size() && lines[i].trim().startsWith (">")) { q << (q.isEmpty() ? "" : "\n") << lines[i].trim().substring (1).trim(); ++i; }
                Block b; b.type = Quote;
                Builder bd; bd.query = highlight; bd.inlineMd (q, bodyF.italicised(), col::text.withAlpha (0.8f), mono());
                const float qp = 12.0f * S();
                finishText (std::move (b), bd, qp + 4.0f, W - 2 * qp - 4.0f, qp * 0.7f, qp * 0.7f);
                continue;
            }
            // list items
            const int lead = line.length() - line.trimStart().length();
            const bool bullet = t.startsWith ("- ") || t.startsWith ("* ") || t.startsWith ("+ ");
            int dot = t.indexOfChar ('.');
            const bool number = dot > 0 && dot <= 3 && t.substring (0, dot).containsOnly ("0123456789") && t.length() > dot + 1 && t[dot + 1] == ' ';
            if (bullet || number)
            {
                Block b; b.type = bullet ? Bullet : Number; b.indent = juce::jmin (4, lead / 2);
                b.marker = bullet ? juce::String::fromUTF8 ("\xe2\x80\xa2") : t.substring (0, dot + 1);
                Builder bd; bd.query = highlight;
                bd.inlineMd (t.substring (bullet ? 2 : dot + 2).trim(), bodyF, col::text, mono());
                const float x = (22.0f + 18.0f * (float) b.indent) * S();
                y -= gap * 0.6f;
                finishText (std::move (b), bd, x, W - x, 0, 0);
                ++i;
                // continuation lines of the same item
                continue;
            }
            // paragraph: consecutive non-special lines; single newlines are kept as line breaks
            juce::String para;
            while (i < lines.size())
            {
                const auto l2 = lines[i].trim();
                if (l2.isEmpty() || l2.startsWith ("#") || l2.startsWith ("```") || l2.startsWith ("|") || l2.startsWith (">")
                    || l2.startsWith ("- ") || l2.startsWith ("* ") || l2.startsWith ("+ ")) break;
                const int d2 = l2.indexOfChar ('.');
                if (para.isNotEmpty() && d2 > 0 && d2 <= 3 && l2.substring (0, d2).containsOnly ("0123456789") && l2.length() > d2 + 1 && l2[d2 + 1] == ' ') break;
                para << (para.isEmpty() ? "" : "\n") << l2;
                ++i;
            }
            Block b; b.type = Para;
            Builder bd; bd.query = highlight; bd.inlineMd (para, bodyF, col::text.withAlpha (0.92f), mono());
            finishText (std::move (b), bd, 0, W, 0, 0);
        }
        // cards (home page)
        if (! cards.empty())
        {
            const float cg = 12.0f * S(), ch = 104.0f * S();
            const int per = W > 720 ? 4 : (W > 360 ? 2 : 1);
            const float cw = (W - cg * (float) (per - 1)) / (float) per;
            for (size_t c = 0; c < cards.size(); ++c)
            {
                const int cx = (int) c % per, cy = (int) c / per;
                cards[c].r = { (cw + cg) * (float) cx, y + (ch + cg) * (float) cy, cw, ch };
            }
            y += (ch + cg) * (float) ((cards.size() + (size_t) per - 1) / (size_t) per);
        }
        setSize (getWidth(), juce::roundToInt (y + 20.0f));
        repaint();
    }

    void paintBlock (juce::Graphics& g, const Block& b) const
    {
        const float W = (float) getWidth();
        auto at = [&] (juce::Rectangle<float> r) { return r.translated (0, b.y); };
        switch (b.type)
        {
            case Code:
            {
                auto r = juce::Rectangle<float> (0, b.y, W, b.h);
                g.setColour (juce::Colour (0xff0b1016)); g.fillRoundedRectangle (r, 6.0f);
                g.setColour (col::outline); g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
                auto cr = at (b.copyR);
                g.setColour (col::panel2); g.fillRoundedRectangle (cr, 4.0f);
                g.setColour (copiedBlock >= 0 && &blocks[(size_t) copiedBlock] == &b ? col::accent : col::textDim);
                g.setFont (uiFont (11.0f * textScale, true));
                g.drawText (copiedBlock >= 0 && &blocks[(size_t) copiedBlock] == &b ? "Copied" : "Copy Code", cr, juce::Justification::centred);
                break;
            }
            case Quote:
            {
                auto r = juce::Rectangle<float> (0, b.y, W, b.h);
                g.setColour (col::panel2); g.fillRoundedRectangle (r, 5.0f);
                g.setColour (col::accent.withAlpha (0.7f)); g.fillRect (r.removeFromLeft (3.0f));
                break;
            }
            case Rule: g.setColour (col::outline); g.drawHorizontalLine (juce::roundToInt (b.y + b.h * 0.5f), 0.0f, W); return;
            case Heading:
                if (b.level <= 2) { g.setColour (col::outline); g.drawHorizontalLine (juce::roundToInt (b.y + b.h - 2.0f), 0.0f, W); }
                break;
            case Bullet: case Number:
                g.setColour (col::accent); g.setFont (body());
                g.drawText (b.marker, juce::Rectangle<float> (b.textX - 22.0f * S(), b.y, 20.0f * S(), body().getHeight()), juce::Justification::centredRight);
                break;
            case Table:
            {
                float ry = b.y;
                for (size_t r = 0; r < b.rows.size(); ++r)
                {
                    auto rowR = juce::Rectangle<float> (0, ry, W, b.rowH[r]);
                    g.setColour (r == 0 ? col::panel2 : (r % 2 ? col::panel.withAlpha (0.6f) : col::bg));
                    g.fillRect (rowR);
                    ry += b.rowH[r];
                }
                g.setColour (col::outline); g.drawRect (juce::Rectangle<float> (0, b.y, W, b.h), 1.0f);
                for (auto& m : b.marks) { g.setColour (col::warn.withAlpha (0.85f)); g.fillRoundedRectangle (at (m).expanded (1.0f, 0), 2.0f); }
                ry = b.y;
                for (size_t r = 0; r < b.rows.size(); ++r)
                {
                    float cx = 0;
                    for (size_t c = 0; c < b.rows[r].size(); ++c)
                    {
                        const float cp = 8.0f * S();
                        b.rows[r][c].layout->draw (g, { cx + cp, ry + cp, b.colW[c] - 2 * cp, b.rowH[r] - 2 * cp });
                        cx += b.colW[c];
                        if (c + 1 < b.rows[r].size()) { g.setColour (col::outline); g.drawVerticalLine (juce::roundToInt (cx), ry, ry + b.rowH[r]); }
                    }
                    ry += b.rowH[r];
                }
                for (auto& [lr, t] : b.linkRects) { g.setColour (col::accent.withAlpha (0.6f)); g.drawHorizontalLine (juce::roundToInt (at (lr).getBottom() - 1.0f), at (lr).getX(), at (lr).getRight()); }
                return;
            }
            default: break;
        }
        for (auto& m : b.marks) { g.setColour (col::warn.withAlpha (0.85f)); g.fillRoundedRectangle (at (m).expanded (1.0f, 0), 2.0f); }
        if (b.layout) b.layout->draw (g, { b.textX, b.y + b.textY, W - b.textX, b.layout->getHeight() });
        for (auto& [lr, t] : b.linkRects) { g.setColour (col::accent.withAlpha (0.6f)); g.drawHorizontalLine (juce::roundToInt (at (lr).getBottom() - 1.0f), at (lr).getX(), at (lr).getRight()); }
    }

    void paintCard (juce::Graphics& g, const Card& c) const
    {
        const int idx = (int) (&c - cards.data());
        const bool hot = idx == hoverCard || idx == focusCard;
        g.setColour (hot ? col::accent.withAlpha (0.12f) : col::panel2); g.fillRoundedRectangle (c.r, 8.0f);
        g.setColour (hot ? col::accent.withAlpha (0.7f) : col::outline); g.drawRoundedRectangle (c.r.reduced (0.5f), 8.0f, 1.0f);
        auto in = c.r.reduced (14.0f * S(), 12.0f * S());
        auto ic = in.removeFromTop (24.0f * S());
        auto box = ic.removeFromLeft (24.0f * S());
        g.setColour (col::accent.withAlpha (0.16f)); g.fillRoundedRectangle (box, 5.0f);
        drawIcon (g, box.reduced (5.0f * S()), c.icon, col::accent);
        g.setColour (col::text); g.setFont (uiFont (14.0f * textScale, true));
        g.drawText (c.title, ic.withTrimmedLeft (10.0f), juce::Justification::centredLeft, true);
        in.removeFromTop (6.0f);
        g.setColour (col::textDim); g.setFont (uiFont (12.0f * textScale));
        g.drawFittedText (c.text, in.toNearestInt(), juce::Justification::topLeft, 3, 0.9f);
    }

    juce::String hitLink (juce::Point<float> p) const
    {
        for (auto& b : blocks)
            if (p.y >= b.y && p.y <= b.y + b.h)
                for (auto& [r, t] : b.linkRects) if (r.translated (0, b.y).expanded (1.0f).contains (p)) return t;
        return {};
    }
    int hitCopy (juce::Point<float> p) const
    {
        for (size_t i = 0; i < blocks.size(); ++i)
            if (blocks[i].type == Code && blocks[i].copyR.translated (0, blocks[i].y).contains (p)) return (int) i;
        return -1;
    }
    int hitCard (juce::Point<float> p) const
    {
        for (size_t i = 0; i < cards.size(); ++i) if (cards[i].r.contains (p)) return (int) i;
        return -1;
    }
};

//==============================================================================
class HelpPanel final : public juce::Component,
                        private juce::ListBoxModel,
                        private juce::TextEditor::Listener
{
public:
    HelpPanel()
    {
        addAndMakeVisible (search);
        search.setTextToShowWhenEmpty ("Search help, shortcuts, modules...", col::textDim);
        search.setFont (uiFont (13.0f));
        search.addListener (this);
        search.setTitle ("Search help");
        addAndMakeVisible (tree);
        tree.setModel (this);
        tree.setColour (juce::ListBox::backgroundColourId, col::panel);
        tree.setTitle ("Help categories");
        addAndMakeVisible (viewport);
        viewport.setViewedComponent (&view, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (10);
        view.onLink = [this] (const juce::String& t) { followLink (t); };
        view.setWantsKeyboardFocus (true);
        addAndMakeVisible (contents);
        contents.owner = this;
        for (auto* b : { &backButton, &forwardButton, &homeButton, &closeButton, &fontDownButton, &fontUpButton }) addAndMakeVisible (b);
        backButton.setTitle ("Back"); forwardButton.setTitle ("Forward");
        backButton.setTooltip ("Back (Alt+Left)"); forwardButton.setTooltip ("Forward (Alt+Right)"); homeButton.setTooltip ("Help home");
        backButton.onClick = [this] { go (-1); };
        forwardButton.onClick = [this] { go (1); };
        homeButton.onClick = [this] { navigate ({ Home }); };
        fontDownButton.setTooltip ("Make Help text smaller (Ctrl+mouse-wheel also works)");
        fontUpButton.setTooltip ("Make Help text larger (Ctrl+mouse-wheel also works)");
        fontDownButton.onClick = [this] { scaleText (-1.0f); };
        fontUpButton.onClick = [this] { scaleText (1.0f); };
        closeButton.onClick = [this] { if (onClose) onClose(); };
        treeW = toolchain::settings().getIntValue ("uiHelpTreeWidth", 0);
        addAndMakeVisible (treeSplit);
        treeSplit.setTooltip ("Drag to resize the categories (double-click resets)");
        treeSplit.onDrag = [this] (int dx) { treeW = tree.getWidth() + dx; resized(); };
        treeSplit.onEnd = [this] { toolchain::settings().setValue ("uiHelpTreeWidth", treeW); toolchain::settings().saveIfNeeded(); };
        treeSplit.onDoubleClick = [this] { treeW = 0; treeSplit.onEnd(); resized(); };
        addTopics();
        buildCategories();
        rebuildTree();
        navigate ({ Home });
        userNavigated = false;              // v70: the start page does not open a chapter
    }

    std::function<void()> onClose;

    void focusSearch() { search.grabKeyboardFocus(); search.selectAll(); }

    // F1 on a selected module: open its live reference entry
    bool showModule (const juce::String& moduleName)
    {
        for (int i = 0; i < (int) docs.size(); ++i)
            if (docs[(size_t) i].group.startsWith ("Module reference") && docs[(size_t) i].title.equalsIgnoreCase (moduleName))
            { navigate ({ Article, i }); return true; }
        return false;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (col::bg);
        auto header = getLocalBounds().removeFromTop (headerH());
        g.setColour (col::panel); g.fillRect (header);
        g.setColour (col::outline); g.drawHorizontalLine (header.getBottom() - 1, 0.0f, (float) getWidth());
        g.setColour (col::text); g.setFont (uiFont (17.0f, true));
        g.drawText ("Help Center", titleArea, juce::Justification::centredLeft);
        // breadcrumbs
        crumbHits.clear();
        if (! crumbArea.isEmpty())
        {
            auto r = crumbArea;
            g.setFont (uiFont (12.0f * textScale));
            const auto sep = juce::String::fromUTF8 ("  \xe2\x80\xba  ");
            auto put = [&] (const juce::String& t, const juce::String& link, bool last)
            {
                const int w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), t) + 2;
                auto cell = r.removeFromLeft (juce::jmin (w, r.getWidth()));
                g.setColour (last ? view.headColour.interpolatedWith (col::text, 0.35f) : view.headColour == col::text ? col::accent : view.headColour);   // v70: chapter colour
                g.drawText (t, cell, juce::Justification::centredLeft, true);
                if (link.isNotEmpty()) crumbHits.push_back ({ cell, link });
                if (! last)
                {
                    const int sw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), sep);
                    g.setColour (col::textDim); g.drawText (sep, r.removeFromLeft (sw), juce::Justification::centredLeft);
                }
            };
            const auto& p = page();
            if (p.kind == Home) put ("Help", {}, true);
            else
            {
                put ("Help", "home", false);
                if (p.kind == Search) put ("Search", {}, true);
                else if (p.kind == Category) put (p.cat, {}, true);
                else if (juce::isPositiveAndBelow (p.doc, (int) docs.size()))
                {
                    const auto& d = docs[(size_t) p.doc];
                    const auto& c = categoryOf (d.group);
                    put (c.name, "cat:" + c.name, false);
                    if (c.name == "Module Reference") put (subOf (d.group), "cat:" + c.name, false);
                    put (d.title, {}, true);
                }
            }
        }
        g.setColour (col::outline); g.drawVerticalLine (tree.getRight(), (float) tree.getY(), (float) tree.getBottom());
        auto footer = getLocalBounds().removeFromBottom (24);
        g.setColour (col::panel); g.fillRect (footer);
        g.setColour (col::textDim); g.setFont (uiFont (10.5f));
        g.drawText (juce::String::fromUTF8 ("Offline documentation built into the app, the VST3 and the standalone  \xc2\xb7  F1 opens help for the selected module  \xc2\xb7  Alt+Left / Alt+Right: Back / Forward"),
                    footer.reduced (12, 0), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        const float s = juce::jmax (1.0f, textScaleRef());
        auto top = getLocalBounds().removeFromTop (headerH()).reduced (10, 8);
        // navigation group: Back, Forward, Home, A-, A+, Close side by side; the search fills the rest
        titleArea = top.removeFromLeft (juce::roundToInt (120 * s));
        backButton.setBounds (top.removeFromLeft (32)); top.removeFromLeft (4);
        forwardButton.setBounds (top.removeFromLeft (32)); top.removeFromLeft (4);
        homeButton.setBounds (top.removeFromLeft (juce::roundToInt (58 * s))); top.removeFromLeft (8);
        fontDownButton.setBounds (top.removeFromLeft (34)); top.removeFromLeft (4);
        fontUpButton.setBounds (top.removeFromLeft (34)); top.removeFromLeft (8);
        closeButton.setBounds (top.removeFromLeft (juce::roundToInt (64 * s))); top.removeFromLeft (16);
        search.setBounds (top.withWidth (juce::jmin (top.getWidth(), juce::roundToInt (520 * s))));
        auto r = getLocalBounds().withTrimmedTop (headerH()).withTrimmedBottom (24);
        {
            const int minT = juce::roundToInt (200 * s), def = juce::jlimit (210, 340, getWidth() / 4);
            const int tw = juce::jlimit (minT, juce::jmax (minT, juce::jmin (560, getWidth() - 480)), treeW > 0 ? treeW : def);
            tree.setBounds (r.removeFromLeft (tw));
            treeSplit.setBounds (r.removeFromLeft (6));
        }
        tree.setRowHeight (juce::roundToInt (28.0f * textScale * s));
        r.reduce (18, 10);
        crumbArea = r.removeFromTop (juce::roundToInt (24 * textScale * s));
        r.removeFromTop (6);
        const auto hs = view.headings();
        const bool showContents = hs.size() >= 2 && r.getWidth() > 760;
        contents.setVisible (showContents);
        if (showContents) { contents.setBounds (r.removeFromRight (220)); r.removeFromRight (16); }
        viewport.setBounds (r);
        view.setSize (juce::jmax (120, r.getWidth() - viewport.getScrollBarThickness() - 4), view.getHeight());
        contents.repaint();
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        for (auto& [r, l] : crumbHits) if (r.contains (e.getPosition())) { followLink (l); return; }
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown())
        {
            const float delta = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
            if (delta != 0.0f) { scaleText (delta); return; }
        }
        juce::Component::mouseWheelMove (e, d);
    }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k.getModifiers().isAltDown() && k.isKeyCode (juce::KeyPress::leftKey)) { go (-1); return true; }
        if (k.getModifiers().isAltDown() && k.isKeyCode (juce::KeyPress::rightKey)) { go (1); return true; }
        if (k.getModifiers().isCommandDown() && k.getKeyCode() == 'F') { focusSearch(); return true; }
        return false;
    }

private:
    struct Topic { juce::String group, title, body; };
    struct Cat { juce::String name; int icon = 0; std::vector<int> docs; };
    enum Kind { Home, Article, Search, Category };
    struct Page { Kind kind = Home; int doc = -1; juce::String query, cat; };
    struct Row { int cat = -1; int doc = -1; juce::String sub; int count = 0; };

    // "On this page" list of the article's headings
    struct Contents : juce::Component
    {
        HelpPanel* owner = nullptr;
        void paint (juce::Graphics& g) override
        {
            if (owner == nullptr) return;
            g.setColour (col::textDim); g.setFont (uiFont (11.0f, true));
            g.drawText ("ON THIS PAGE", 0, 0, getWidth(), 20, juce::Justification::centredLeft);
            g.setFont (uiFont (12.0f * owner->textScale));
            int y = 24;
            for (auto& [t, hy] : owner->view.headings())
            {
                g.setColour (col::text.withAlpha (0.85f));
                g.drawText (t, 8, y, getWidth() - 8, 20, juce::Justification::centredLeft, true);
                g.setColour (col::outline); g.fillRect (0, y + 3, 2, 14);
                y += 22;
            }
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (owner == nullptr) return;
            const auto hs = owner->view.headings();
            const int i = (e.y - 24) / 22;
            if (juce::isPositiveAndBelow (i, (int) hs.size())) owner->viewport.setViewPosition (0, juce::roundToInt (hs[(size_t) i].second));
        }
    };

    juce::TextEditor search;
    juce::ListBox tree { "Help categories", this };
    juce::Viewport viewport;
    MarkdownView view;
    Contents contents;
    juce::TextButton backButton { "<" }, forwardButton { ">" }, homeButton { "Home" }, closeButton { "Close" }, fontDownButton { "A-" }, fontUpButton { "A+" };
    juce::Rectangle<int> titleArea, crumbArea;
    std::vector<std::pair<juce::Rectangle<int>, juce::String>> crumbHits;
    PanelSplitter treeSplit;
    int treeW = 0;                                   // 0 = automatic width
    std::vector<Topic> docs;
    std::vector<Cat> cats;
    std::vector<Row> rows;
    std::set<juce::String> expanded;
    std::vector<Page> history;
    int historyPos = -1;
    float textScale = 1.0f;

    int headerH() const { return juce::roundToInt (50.0f * juce::jmax (1.0f, textScaleRef())); }
    const Page& page() const { static const Page home; return juce::isPositiveAndBelow (historyPos, (int) history.size()) ? history[(size_t) historyPos] : home; }

    void add (const juce::String& group, const juce::String& title, const juce::String& body)
    { docs.push_back ({ group, title, body }); }

    // ---------------------------------------------------------------- categories
    static juce::String catNameOf (const juce::String& g)
    {
        if (g.startsWith ("Module reference")) return "Module Reference";
        if (g == "What's new") return "What's New";
        if (g == "Getting started") return "Getting Started";
        if (g == "Patch workflow") return "Patch Workflow";
        if (g == "Discovered oscillators") return "Discovered Oscillators";
        return g;
    }
    static juce::String subOf (const juce::String& g) { return g.fromFirstOccurrenceOf ("/", false, false).trim(); }
    // each category has its own colour from the shared Grid palette (headers, icons, counts, article dots, breadcrumbs)
    static juce::Colour catColour (int icon)
    {
        static const sg::Category map[] = { sg::Category::Osc, sg::Category::Shaper, sg::Category::IO, sg::Category::Mix, sg::Category::Filter,
                                            sg::Category::Util, sg::Category::Spectral, sg::Category::Envelope, sg::Category::FX, sg::Category::LFO, sg::Category::Note };
        return categoryColour (map[(size_t) juce::jlimit (0, 10, icon)]);
    }
    const Cat& categoryOf (const juce::String& group) const
    {
        const auto n = catNameOf (group);
        for (auto& c : cats) if (c.name == n) return c;
        return cats.front();
    }
    void buildCategories()
    {
        const std::pair<const char*, int> order[] { { "Getting Started", 2 }, { "User Manual", 0 }, { "Patch Workflow", 3 }, { "Editors", 4 }, { "DSP Lab", 6 },
                                                    { "Discovered Oscillators", 7 }, { "Module Reference", 8 }, { "Reference", 5 }, { "What's New", 1 } };
        for (auto& [n, ic] : order) cats.push_back ({ n, ic, {} });
        for (int i = 0; i < (int) docs.size(); ++i)
        {
            const auto n = catNameOf (docs[(size_t) i].group);
            auto it = std::find_if (cats.begin(), cats.end(), [&] (const Cat& c) { return c.name == n; });
            if (it == cats.end()) { cats.push_back ({ n, 5, {} }); it = cats.end() - 1; }
            it->docs.push_back (i);
        }
        cats.erase (std::remove_if (cats.begin(), cats.end(), [] (const Cat& c) { return c.docs.empty(); }), cats.end());
    }
    bool matches (int i, const juce::String& q) const
    {
        const auto& d = docs[(size_t) i];
        return d.title.containsIgnoreCase (q) || d.group.containsIgnoreCase (q) || d.body.containsIgnoreCase (q);
    }
    void rebuildTree()
    {
        rows.clear();
        const auto q = search.getText().trim();
        for (int c = 0; c < (int) cats.size(); ++c)
        {
            std::vector<int> ds;
            for (int i : cats[(size_t) c].docs) if (q.isEmpty() || matches (i, q)) ds.push_back (i);
            if (ds.empty()) continue;
            rows.push_back ({ c, -1, {}, (int) ds.size() });
            if (q.isEmpty() && ! expanded.count (cats[(size_t) c].name)) continue;
            juce::String lastSub;
            for (int i : ds)
            {
                const auto sub = subOf (docs[(size_t) i].group);
                if (cats[(size_t) c].name == "Module Reference" && sub != lastSub) { rows.push_back ({ c, -2, sub }); lastSub = sub; }
                rows.push_back ({ c, i, {} });
            }
        }
        tree.updateContent();
        syncTreeSelection();
        tree.repaint();
    }
    void syncTreeSelection()
    {
        const auto& p = page();
        for (int r = 0; r < (int) rows.size(); ++r)
            if (p.kind == Article && rows[(size_t) r].doc == p.doc) { tree.selectRow (r, true, true); return; }
        tree.deselectAllRows();
    }

    // ---------------------------------------------------------------- list box (categories / articles)
    int getNumRows() override { return (int) rows.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) rows.size())) return;
        const auto& r = rows[(size_t) row];
        const auto& c = cats[(size_t) r.cat];
        if (r.doc == -1)
        {
            const bool open = search.getText().trim().isNotEmpty() || expanded.count (c.name);
            const auto cc = catColour (c.icon);
            g.setColour (cc.withAlpha (open ? 0.10f : 0.07f)); g.fillRoundedRectangle (2.0f, 2.0f, (float) w - 4.0f, (float) h - 4.0f, 5.0f);
            g.setColour (cc); g.fillRoundedRectangle (2.0f, 6.0f, 3.0f, (float) h - 12.0f, 1.5f);
            g.setColour (cc.withAlpha (0.18f)); g.fillRoundedRectangle (8.0f, 3.0f, (float) h - 6.0f, (float) h - 6.0f, 4.0f);
            MarkdownView::drawIcon (g, { 12.0f, 7.0f, (float) h - 14.0f, (float) h - 14.0f }, c.icon, cc);
            g.setColour (col::text); g.setFont (uiFont (12.5f * textScale, true));
            // page count (the matching pages while searching) in a pill wide enough for 3-4 digits
            const juce::String cnt (r.count);
            g.setFont (uiFont (10.5f * textScale, true));
            const int cw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), cnt) + 14;
            auto pill = juce::Rectangle<float> ((float) (w - 22 - cw), (float) h * 0.5f - 8.0f * textScale, (float) cw, 16.0f * textScale);
            g.setColour (cc.withAlpha (0.16f)); g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
            g.setColour (cc); g.drawText (cnt, pill, juce::Justification::centred);
            g.setColour (cc.brighter (0.25f)); g.setFont (uiFont (12.5f * textScale, true));
            g.drawText (c.name, h + 6, 0, (int) pill.getX() - h - 10, h, juce::Justification::centredLeft, false);
            g.setColour (col::textDim); g.setFont (uiFont (10.5f * textScale));
            g.drawText (juce::String::fromUTF8 (open ? "\xe2\x96\xbe" : "\xe2\x96\xb8"), w - 20, 0, 14, h, juce::Justification::centred);
            return;
        }
        if (r.doc == -2)
        {
            g.setColour (col::textDim); g.setFont (uiFont (10.5f * textScale, true));
            g.drawText (r.sub.toUpperCase(), h + 6, 0, w - h - 10, h, juce::Justification::bottomLeft, false);
            return;
        }
        const auto ac = catColour (cats[(size_t) r.cat].icon);
        if (selected) sgui::drawRowHighlight (g, w, h, ac.withAlpha (0.18f));
        g.setColour (ac.withAlpha (selected ? 1.0f : 0.6f)); g.fillEllipse ((float) h - 2.0f, (float) h * 0.5f - 2.5f, 5.0f, 5.0f);
        g.setColour (selected ? ac.brighter (0.3f) : ac.interpolatedWith (col::text, 0.45f)); g.setFont (uiFont (12.5f * textScale));   // v70: chapter colour
        g.drawText (docs[(size_t) r.doc].title, h + 6, 0, w - h - 12, h, juce::Justification::centredLeft, false);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override { activateRow (row); }
    void returnKeyPressed (int row) override { activateRow (row); }
    void activateRow (int row)
    {
        if (! juce::isPositiveAndBelow (row, (int) rows.size())) return;
        const auto r = rows[(size_t) row];
        if (r.doc >= 0) { navigate ({ Article, r.doc }); return; }
        if (r.doc == -1)
        {
            const auto& n = cats[(size_t) r.cat].name;
            if (expanded.count (n)) expanded.erase (n); else expanded.insert (n);
            rebuildTree();
            tree.selectRow (row, true, true);
        }
    }
    juce::String getTooltipForRow (int row) override
    {
        if (juce::isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row].doc >= 0) return docs[(size_t) rows[(size_t) row].doc].title;
        return {};
    }

    // ---------------------------------------------------------------- navigation
    bool userNavigated = false;
    void navigate (Page p)
    {
        userNavigated = true;
        if (historyPos + 1 < (int) history.size()) history.erase (history.begin() + historyPos + 1, history.end());
        history.push_back (p);
        if (history.size() > 200) history.erase (history.begin());
        historyPos = (int) history.size() - 1;
        show();
    }
    void go (int dir)
    {
        const int n = historyPos + dir;
        if (! juce::isPositiveAndBelow (n, (int) history.size())) return;
        historyPos = n;
        show();
    }
    void show()
    {
        const auto& p = page();
        const auto q = search.getText().trim();
        view.headColour = col::text;
        switch (p.kind)
        {
            case Home:     view.setCards (homeMarkdown(), homeCards(), textScale); break;
            case Search:   view.setMarkdown (searchMarkdown (p.query), p.query, textScale); break;
            case Category: view.setMarkdown (categoryMarkdown (p.cat), {}, textScale); break;
            case Article:
            {
                if (! juce::isPositiveAndBelow (p.doc, (int) docs.size())) break;
                const auto& d = docs[(size_t) p.doc];
                if (userNavigated) expanded.insert (catNameOf (d.group));   // v70: chapters start collapsed
                view.headColour = catColour (categoryOf (d.group).icon).brighter (0.25f);   // v70: headings in the chapter colour
                view.setMarkdown ("# " + d.title + "\n\n" + d.body, p.query.isNotEmpty() ? p.query : q, textScale);
                break;
            }
        }
        backButton.setEnabled (historyPos > 0);
        forwardButton.setEnabled (historyPos + 1 < (int) history.size());
        rebuildTree();
        resized();
        int y = 0;
        if (p.kind == Article && (p.query.isNotEmpty() || q.isNotEmpty())) y = juce::jmax (0, juce::roundToInt (view.firstHighlightY()) - 40);
        if (p.kind == Article && p.cat.startsWith ("#")) y = juce::jmax (0, juce::roundToInt (view.anchorY (p.cat.substring (1))));
        viewport.setViewPosition (0, y);
    }
    int findDoc (const juce::String& titlePrefix) const
    {
        for (int i = 0; i < (int) docs.size(); ++i) if (docs[(size_t) i].title.startsWithIgnoreCase (titlePrefix)) return i;
        for (int i = 0; i < (int) docs.size(); ++i) if (docs[(size_t) i].title.containsIgnoreCase (titlePrefix)) return i;
        return -1;
    }
    void followLink (const juce::String& t)
    {
        if (t == "home") { navigate ({ Home }); return; }
        if (t.startsWith ("doc:")) { const int i = t.substring (4).getIntValue(); if (juce::isPositiveAndBelow (i, (int) docs.size())) navigate ({ Article, i, search.getText().trim() }); return; }
        if (t.startsWith ("cat:")) { Page p { Category }; p.cat = t.substring (4); navigate (p); return; }
        if (t.startsWith ("http://") || t.startsWith ("https://") || t.startsWith ("mailto:")) { juce::URL (t).launchInDefaultBrowser(); return; }
        if (t.startsWith ("#"))
        {
            const auto slug = t.substring (1);
            if (view.anchorY (slug) >= 0) { viewport.setViewPosition (0, juce::roundToInt (view.anchorY (slug))); return; }
            for (int i = 0; i < (int) docs.size(); ++i)
                if (MarkdownView::slugOf (docs[(size_t) i].title) == slug) { navigate ({ Article, i }); return; }
            for (int i = 0; i < (int) docs.size(); ++i)                        // a heading inside another article
                if (docs[(size_t) i].body.contains ("#") )
                    for (auto& l : juce::StringArray::fromLines (docs[(size_t) i].body))
                        if (l.trim().startsWith ("#") && MarkdownView::slugOf (l.trim().trimCharactersAtStart ("#")) == slug)
                        { Page p { Article, i }; p.cat = t; navigate (p); return; }
            return;
        }
        // relative file links (e.g. other manuals): search for the name instead
        search.setText (juce::File::createFileWithoutCheckingPath (t).getFileNameWithoutExtension().replaceCharacter ('_', ' '), true);
    }

    // ---------------------------------------------------------------- generated pages
    juce::String homeMarkdown() const
    {
        return "# Welcome to Open Grid\n\nBuild instruments, effects and note processors from modules, design their panels, discover new DSP and export them as plugins. "
               "Start with one of the guides below, browse the categories on the left or search everything at the top.";
    }
    std::vector<MarkdownView::Card> homeCards() const
    {
        auto target = [this] (std::initializer_list<const char*> prefixes) -> juce::String
        {
            for (auto* p : prefixes) if (const int i = findDoc (p); i >= 0) return "doc:" + juce::String (i);
            return "home";
        };
        return { { "Create a Patch", "Place modules on the GRID, connect ports and play your first sound.", target ({ "2. First launch", "4. Building a patch", "Welcome to Open Grid" }), 3 },
                 { "Design a Panel", "Build a playable front panel with knobs, displays and templates.", target ({ "8. Designing a PANEL", "8." }), 9 },
                 { "Discover DSP", "Let DSP Lab research oscillators, filters and instruments for you.", target ({ "DSP Lab current workflow", "Oscillator Discovery" }), 6 },
                 { "Build a Plugin", "Export the patch as its own VST3, CLAP, LV2, AU or standalone app.", target ({ "10. Building a plugin", "Build a VST3" }), 10 } };
    }
    juce::String categoryMarkdown (const juce::String& name) const
    {
        juce::String md = "# " + name + "\n\n";
        for (auto& c : cats)
            if (c.name == name)
            {
                juce::String lastSub;
                for (int i : c.docs)
                {
                    const auto sub = subOf (docs[(size_t) i].group);
                    if (name == "Module Reference" && sub != lastSub) { md << "\n## " << sub << "\n\n"; lastSub = sub; }
                    md << "- [" << docs[(size_t) i].title.replace ("]", ")") << "](doc:" << i << ")\n";
                }
            }
        return md;
    }
    juce::String searchMarkdown (const juce::String& q) const
    {
        juce::String md;
        int n = 0;
        juce::String list;
        for (int i = 0; i < (int) docs.size() && n < 150; ++i)
        {
            if (! matches (i, q)) continue;
            ++n;
            const auto& d = docs[(size_t) i];
            const auto plain = d.body.replace ("**", "").replace ("`", "").replaceCharacters ("\n", " ");
            const int at = plain.indexOfIgnoreCase (q);
            juce::String snip = at < 0 ? plain.substring (0, 160) : plain.substring (juce::jmax (0, at - 70), at + q.length() + 110);
            snip = snip.replace ("[", "(").replace ("]", ")").replace ("|", " ").replace ("*", "").trim();
            list << "**[" << d.title.replace ("]", ")") << "](doc:" << i << ")**\n" << catNameOf (d.group)
                 << (d.group.startsWith ("Module reference") ? " / " + subOf (d.group) : juce::String()) << "\n" << snip << "\n\n";
        }
        md << "# " << n << (n == 1 ? " result" : " results") << " for \"" << q << "\"\n\n";
        if (n == 0) md << "No matching help topics. Try a shorter search or a module name.";
        return md + list;
    }

    void textEditorTextChanged (juce::TextEditor&) override
    {
        const auto q = search.getText().trim();
        if (q.isEmpty()) { rebuildTree(); if (page().kind == Search) go (-1); return; }
        Page p { Search }; p.query = q;
        if (page().kind == Search) { history[(size_t) historyPos] = p; show(); }   // typing refines the same results page
        else navigate (p);
    }
    void textEditorReturnKeyPressed (juce::TextEditor&) override
    {
        for (auto& r : rows) if (r.doc >= 0) { navigate ({ Article, r.doc, search.getText().trim() }); return; }
    }

    void scaleText (float delta)
    {
        textScale = juce::jlimit (0.75f, 1.8f, textScale * (delta > 0.0f ? 1.08f : 1.0f / 1.08f));
        const int y = viewport.getViewPositionY();
        view.setScale (textScale);
        resized();
        tree.updateContent(); tree.repaint();
        viewport.setViewPosition (0, y);
    }

    void addTopics()
    {
        // The full manual is embedded so Help works without external files.
        #include "UserManualTopics.inc"
        // Existing feature and module-specific topics follow.
        add ("What's new", "What's new in this version",
             "Recently added (each item has its own topic below in What's new):\n\n"
             "- Lock, copy, paste and type values: right-click any control in a full-screen module editor.\n"
             "- BUILD > Product UI: Edit layout moves and resizes controls right there; modules added or removed on the grid appear or disappear at once.\n"
             "- Preset browsers: double-click to rename, right-click for Rename / Delete / Move to category, create and delete categories.\n"
             "- Global preset categories are colour-coded (sounds, FX, Code, Init).\n"
             "- Code modules read host macros and MIDI CCs, and can place controls for macros and other modules.\n"
             "- Presets are smaller and the file format is open and documented.\n"
             "- The code editor docks beside the grid, so module displays keep running while you edit code.\n"
             "- Copy log now sits on the BUILD tab row.\n"
             "- PANEL: the </> code icon on module components, the same as on the grid (see below).\n"
             "- Warnings are shown in the status bar; click the warnings counter (bottom right) to read them.\n"
             "- No more crackle from an effect placed between per-voice modules, or from voice stealing / mono retriggers.\n"
             "- Audition buttons: a click plays 2 seconds, holding plays until you let go.\n"
             "- Granular, Wavetable and resynthesis upgraded after VPS Avenger 2, Rapid and Icarus 3 (see below).\n"
             "- Wavetable import: new pitch detection and import modes (Serum 2 / Vital / Phase Plant style).\n"
             "- Neural Voice engine in the Pitch Shifter and Formant Shifter (see below).\n"
             "- New modules: Neural Net (a trainable neural network for modulation) and XYZH (a 3D blend space for 8 sources) - see below.\n"
             "- Signal Analyzer module: scope, spectrum, spectrogram, stereo, EBU R128 loudness and a Plugin Doctor-style measuring lab (see below).\n"
             "- Code editors: BENCH tab with automatic DSP quality tests, and native DC blocking of audio outputs (see below).\n"
             "- Mod Matrix module: VPS Avenger 2-style matrix, any knob as a destination, on the grid, in its editor and in the PANEL tab (see below).\n"
             "- Live code optimizer for Script modules, verified, on by default (see below).\n"
             "- PANEL: Module editor components show the module's own modern display (XYZH, Neural Net, Analyzer, Mod Matrix) and you can play it there.\n"
             "- The </> code icon now sits right after the module name (grid and panel).");
        add ("What's new", "Mod Matrix module",
             "Mod Matrix (Math): 16 modulation slots in one module, after VPS Avenger 2's matrix - modernised.\n\n"
             "+ ADD MODULATION: pick a source (In 1-8, velocity, key track, gate, mod wheel, pitch bend, aftertouch, timbre, random per note, macros, constant), then pick ANY knob of the patch - the cable is made for you and the knob's mod input appears on the grid. Several sources on the same knob share one Dest output.\n\n"
             "Amount is in knob range: 100 % sweeps the whole knob, 50 % half of it, with the knob's own curve - the same on a cutoff in Hz as on a mix in %.\n"
             "Curve bends the response (drag up / down), Via scales the amount by another source (LFO -> Cutoff, Via Mod Wheel), Lag smooths it. "
             "A slot can also modulate the Amount of another slot.\n\n"
             "Slots are grouped by source: click the source of a group to swap it for every slot in it, the arrow folds the group. The white tick in each amount bar is the live value. "
             "The same matrix works on the module face, in its editor window (double-click) and in the PANEL tab: add a Module editor component and bind it to the Mod Matrix.");
        add ("What's new", "Live code optimizer",
             "Script modules are optimised while you type (on by default, also for every new script): work that only depends on knobs, the note or the sample rate (filter coefficients, tan / exp / pow of knob values, divisions) moves out of the sample loop and runs once per block; repeated expressions are computed once, divisions by constants become multiplications, dead code goes.\n\n"
             "It is only used when it is safe: every optimised program is run against the original on random knob settings, notes and input signals, and must give the same outputs and the same internal state. If not (chaotic or order-sensitive code) the original runs - the status line says so. "
             "The status line shows the result, e.g. 'optimized 39 -> 29 ops, 10 per block (1.5x)'. Turn it off for one script with @optimize off.\n"
             "C++ Code modules are compiled with the optimiser of your C++ compiler (O2) as before.");
        add ("What's new", "Signal Analyzer module",
             "Signal Analyzer (Util): put it anywhere in a patch - In passes through to Thru untouched. The module face shows the spectrum, the scope and the loudness; double-click it for the full analyzer and click the tabs:\n\n"
             "INSIGHT - loudness, vectorscope, spectrum, spectrogram and scope at once.\n"
             "SPECTRUM - mid (filled) and side (violet) spectrum with a peak line. Slope tilts it (4.5 dB/oct = a mix looks flat), Speed sets the averaging, Resolution the detail, Peak Hold freezes the peaks.\n"
             "SCOPE - Sync Pitch locks the picture to the played note, Edge to rising zero crossings, Scope Time zooms.\n"
             "SPECTROGRAM - frequency over time.\n"
             "STEREO - vectorscope, correlation and the side spectrum (how wide each frequency is).\n"
             "LOUDNESS - EBU R128 / ITU BS.1770-4: momentary, short-term, integrated, loudness range (LRA), true peak (4x oversampled) and 60 s of history against a target (-23 broadcast, -16 podcast, -14 streaming, -9 club). RESET starts a new measurement.\n"
             "DOCTOR - measure any module: patch Test into it and its output into Return, then choose a signal:\n"
             "  Noise: frequency and phase response, latency, coherence (dark = not linear / time-variant), impulse response.\n"
             "  Sine: THD, THD+N, gain and the 12 harmonics (odd blue, even amber). Drag in the view: left / right = frequency, up / down = level.\n"
             "  Sweep: gain and THD across 20 Hz - 20 kHz (repeats every 8 s).\n"
             "  Level Ramp: the dynamics curve (input level -> output level) of compressors, limiters and saturators.\n"
             "  Impulse: the impulse response and its spectrum.\n"
             "Outputs Loudness (0..1 = -60..0 LUFS) and Correlation can drive other modules (auto gain, ducking, width control).");
        add ("What's new", "Code editor: Bench + native DC blocking",
             "BENCH (next to Run test, also for C++ Code modules): one click runs a full DSP check of your code and shows a report with a graph and fixes:\n"
             "- Effects: frequency + phase response, -3 dB bandwidth, linearity, latency (and whether it is reported), THD / THD+N at -12 and 0 dBFS with the harmonics, aliasing (7 kHz at 0 dBFS), self noise.\n"
             "- Generators: pitch accuracy in cents, aliasing at a high note, harmonic spectrum, click at note start, release tail.\n"
             "- Both: stability (runaway values), DC offset, level / clipping, stereo phase, denormal slowdown, zipper noise of every knob, CPU per voice.\n"
             "While the report is open it re-runs by itself after every apply - type, watch the verdicts change. Wheel scrolls, right-click copies the report.\n\n"
             "Native DC blocking: audio outputs of Script and C++ Code modules now pass a DC blocker (3.5 Hz, inaudible). Mod, pitch and gate outputs are never touched. "
             "Need DC on an audio output (a DC-coupled effect, a control signal)? Script: @dc off   C++: SG_DC_OFF");
        add ("What's new", "Neural Net module",
             "Neural Net (Math): 4 inputs -> a small neural network -> 4 outputs. Click the chips on the module: LEARN / CHAOS / MODEL and S / M / L.\n\n"
             "Size: Small = 1 hidden layer of 8 neurons, Medium = 2 x 16, Large = 3 x 32. Bigger learns more detailed shapes; Small is smoother and learns fastest.\n\n"
             "LEARN (teach by example):\n"
             "1. Patch your controls into In 1..4 (for example the XYZH X / Y outputs, Mod Wheel, Velocity, an LFO).\n"
             "2. Patch what each output should be into Target 1..4 (knobs from Value modules, an envelope, anything).\n"
             "3. Click TEACH (or send a gate into Teach) and move the inputs - about 50 examples per second are recorded.\n"
             "4. Click TEACH again. With Train = On it keeps learning while you play; the fit bar turns green as it gets it right.\n"
             "Now Out 1..4 follow the learned mapping - also for input positions you never taught, smoothly in between. CLEAR (or a gate into Clear) forgets the examples. Weights and examples are saved with the patch.\n\n"
             "CHAOS: a random network (Seed A) morphing into another (Seed B). Feed it slow LFOs and get organic, non-repeating-looking but fully repeatable modulation. Drag the network display to morph, or patch the Morph input.\n\n"
             "MODEL: drop an .ognn file on the module (the same open format as the Neural Voice engine; the first 4 model outputs are used).\n\n"
             "Rate: Control (every 8 samples, smoothed by Smooth) is cheap; Audio runs it every sample - use it as a waveshaper. Drive scales the inputs, Range picks 0..1 or -1..1 outputs, Loss outputs the training error.");
        add ("What's new", "XYZH module",
             "XYZH (Mix): 8 sources on the corners of a cube. The puck at X / Y / Z blends them; H (halo) is how far each source reaches - small H = only the nearest corner, large H = a smooth mix of everything.\n\n"
             "Sources can be audio (oscillators, samples, effects returns) or modulation (LFOs, envelopes, sequences). Patch any modulator into X, Y, Z and H to move it, or set Motion to Orbit, Figure-8 or Wander (Speed, Depth).\n\n"
             "Outputs: Mix, the puck position X / Y / Z and the weight of every source W1..W8 - so XYZH can also act as a 3D controller for other modules (patch W3 into a filter cutoff, X into a Neural Net input, ...).\n\n"
             "On the module: drag the puck (Alt = height). In the full editor (double-click): drag the puck, Alt + drag for height, drag empty space to turn the cube. Orbs grow with their weight and flicker with their signal. Sources = how many corners are used (2..8).");
        add ("What's new", "Neural Voice (Pitch Shifter / Formant Shifter)",
             "A neural resynthesis engine for a single voice or instrument (DDSP-style). Pitch Shifter: Mode = Neural Voice. Formant Shifter: Engine = Neural Voice.\n\n"
             "How it works: the pitch and loudness of the input are measured continuously; from them a small recurrent neural network predicts the levels of up to 64 harmonics and 32 noise bands, and a harmonic oscillator bank plus filtered noise rebuilds the sound - at the new pitch, with the formants where you want them. The output has no frames: amplitudes and pitch glide sample by sample.\n\n"
             "Models: drop an .ognn file on the module (or on the grid - a Pitch Shifter is made for it). The model is saved inside the patch. Train your own voice or instrument with Tools/neural/neural_voice_train.py (PyTorch; 10-30 minutes of dry, monophonic recordings). Without a model the engine measures the harmonics and breath from the input itself, so it works right away.\n\n"
             "Controls: Pitch / Fine / Formant / Keep Formants as usual, Breath = level of the noise part (air, consonants), Mix. Latency: 27 ms (reported to the host).");
        add ("What's new", "Wavetable import: pitch detection",
             "Drop a sample on a Wavetable module (or its editor) and choose how to import it:\n\n"
             "Dynamic pitch - follows the pitch through the sound; each frame is exactly one period at the local pitch. Best for most sounds, also glides and vibrato.\n"
             "Pitch average - one pitch for the whole sound; identical, perfectly stable cycles for steady notes and one-shots.\n"
             "Zero snap - the raw waveform, one period cut at a rising zero crossing (keeps noise and character).\n"
             "Vocode - only the harmonic levels, with fixed phases: very smooth, formant-like morphing.\n"
             "Set the root note yourself - type a note (A3, C#2) or Hz when you know the pitch; a different root gives formant-like effects.\n"
             "Raw slices - 2048-sample pieces, no pitch detection. Files that already are wavetables (multiples of 2048 samples) load directly.\n\n"
             "How the pitch is found: a pitch contour over the whole sound (YIN every 512 samples), octave jumps removed by following the most likely path, unvoiced gaps bridged, then every frame's pitch refined to a fraction of a cent from its harmonics (frequency estimation). Exact periods mean clean high harmonics and no drift between frames. After import, Scan replays the frames over the sound's own length at any pitch.");
        add ("What's new", "Granular, Wavetable and resynthesis upgrades",
             "Granular (in the style of VPS Avenger 2)\n"
             "Mode: Classic grains are read straight from the sound at any size (2 ms - 2 s) with Hermite interpolation - pitch comes from the playback rate. Spectral grains are single FFT frames whose pitch is moved bin by bin, so pitch and time stay independent (grains up to 2048 samples). Before, grain Size also changed the pitch; it no longer does.\n"
             "New: Stereo Pitch (left and right detuned in opposite directions, up to an octave), Pan Mode (Random or Alternate), and the windows Trapezoid, Ramp Up, Ramp Down and their rounded versions. Reverse is the probability of a grain playing backwards (Avenger's direction control).\n\n"
             "Wavetable (in the style of Rapid)\n"
             "Ten new oscillator inserts in Warp Mode: Sync Bend, Formant (tapered sync, vocal-like), Phase Double, Feedback PM, PM Sine and Ring Sine (with Ratio), Chaos Phase, Organic Drift, Tube and Noise. Start Phase sets the phase at note-on. Fade (Icarus' wave fade) goes from hard frame steps (0) to smooth morphing (1). Scan moves through the frames on its own - One Shot, Loop or Ping-Pong over Scan Time - like a wavetable envelope. The new controls are in the Wavetable editor's Warp view.\n\n"
             "Resynthesis (in the style of Icarus 3)\n"
             "Drop any sample on a Wavetable: it is rebuilt into up to 256 pitch-synchronous single-cycle frames that follow the sound's timbre, and Scan is set to replay them over the sound's own length. The result plays at any pitch and any speed (change Scan Time to stretch it), with every warp and insert on top.");
        add ("What's new", "Warnings, crackle protection and voices",
             "Warnings: when the patch compiles, anything worth knowing is reported - the status dot turns amber, the newest warning appears in the status bar and the counter at the bottom right shows how many there are. Click the counter (in the app and in the VST3) to read every warning, copy them or open the Debugger with the full compile report.\n\n"
             "Effects between voices: effects such as the Compressor start as global modules (one shared instance after the voices). If one is placed between per-voice modules - e.g. Sampler -> Compressor -> ADSR (its VCA Out) - a global copy would mix every voice into each voice one block late, which crackles. Open Grid now runs such a module per voice automatically and tells you so in a warning. For one shared instance, put the effect after the per-voice modules (e.g. after the ADSR).\n\n"
             "Voice stealing and retriggers: when a note takes over a voice that is still sounding (more notes than voices, Mono mode, a new note on a releasing voice), the new note now starts where the old waveform was and the difference fades out in a few milliseconds - no click, the attack of the new note is untouched.");
        add ("What's new", "Code icon on PANEL components",
             "In PANEL edit mode every component that belongs to a module shows the same </> code icon as the module header on the GRID. Module cards (frames), module displays and drawn wave tables (ui wavedraw) always show it; knobs, sliders, meters and other bound controls show it when you hover or select them.\n\n"
             "Click it on a Spectra Script or C++ Code module to open its code editor - the module's UI and sound update live as you type. On a built-in module it offers the same choices as on the grid: Edit as code (fork into a live Code node) or View / edit the C++ source. Modules without code (Macros, hosted plugins, the audio output) have no icon, like on the grid.\n\n"
             "The code editor docks on the right of the PANEL with everything it has beside the grid: autocomplete, live diagnostics, the test bench (built-in testing), Apply (F5), examples and the C++ source view - and the panel stays live and playable next to it. Edit as code keeps every connection: cables, macro and MIDI-learn links, locked parameters and the PANEL / product UI controls of the module now drive the new Code module.");
        add ("What's new", "Lock, copy, paste and type values",
             "In every full-screen module editor (double-click a module), right-click a knob or menu:\n\n"
             "Lock / Unlock - a locked control keeps its value when you load a module preset, press Random or morph. It shows a small padlock and an amber name. Locks are saved with the patch.\n"
             "Copy value / Paste value - copy from one control and paste on another, in any editor. Text copied from other apps works too, e.g. \"2.5 kHz\" or \"-6 dB\".\n"
             "Type value... - type an exact value. Units are understood: 440 Hz, 2.5k, 2.5 kHz, 120 ms, 1.5 s, -6 dB, 50 %, a choice name (or the start of it), or on pitch knobs a note number or a frequency in Hz. Values outside the range are clamped.\n"
             "Reset to default - back to the factory value.\n"
             "Lock all / Unlock all - for every control of the module.\n\n"
             "Note: loading a whole global preset replaces the patch, so locks do not apply there.");
        add ("What's new", "Product UI: edit layout, live modules",
             "BUILD > Product UI shows the finished instrument or effect as it will look when exported.\n\n"
             "Click Edit layout (on the tab row) to change it in place: drag controls to move them, drag their corners to resize, add or delete controls - the same editor as the PANEL workspace. Click Done to play it again. Changes are saved with the patch and used by the export.\n\n"
             "When you add a module on the GRID it gets its own card (display plus its main controls) at the bottom of the product UI; when you delete a module its controls and empty frames go with it. This also works while you are editing the layout.");
        add ("What's new", "Preset browsers: rename and categories",
             "Main preset browser (Options > Preset browser):\n"
             "- Double-click a user preset to rename it (factory presets load on double-click).\n"
             "- Right-click a preset: Load, Rename, Delete, Move to category, New category.\n"
             "- + New category at the bottom of the sidebar; empty categories stay visible.\n"
             "- Right-click one of your categories to rename or delete it. Deleting moves its presets to User - nothing is lost.\n"
             "- Categories are colour-coded: sound generators (Bass, Lead, Pad, Keys, Bells, Pluck, Sequence, Texture) each have their own colour, FX is violet, Code is cyan, Init is grey, your own categories get a stable colour. Colours show as dots in the sidebar and chips in the list.\n\n"
             "Module presets (Module Presets button in an editor):\n"
             "- Double-click a saved preset to rename it.\n"
             "- Right-click: Load, Rename, Delete, Move to category, New category. Categories are subfolders and are shown dimmed on the right of each preset.");
        add ("What's new", "Code: macros, MIDI CC and outside controls",
             "Spectra Script\n"
             "macro1 ... macro16 - host macros, 0..1 (read-only).\n"
             "cc(74) - MIDI controller 74 as 0..1, last value on any channel. The number must be a whole number 0..127.\n"
             "Example:  Out = In * (macro1 + cc(1) * 0.5);\n\n"
             "C++ Code\n"
             "ctx.macro[0] ... ctx.macro[15] and ctx.cc(74) inside process().\n\n"
             "Controls for things outside the module\n"
             "ui knob macro3   /   SG_UI (knob, macro3)  - a panel knob for host macro 3.\n"
             "ui slider Filter1.Cutoff \"Cut\"   /   SG_UI (slider, Filter1.Cutoff)  - controls another module's parameter.\n"
             "ui value Env.Out  - shows another module's output.\n"
             "ui xy Level Osc.Pitch  - an XY pad with one local and one outside axis.\n"
             "Modules are found by their label first, then their type name; case, spaces and punctuation are ignored, so Filter1 finds \"Filter 1\". The controls are placed when the module's UI is added to the PANEL.\n\n"
             "The code editor (Spectra Script, C++ and native source) now docks on the right, so the grid, module displays and scopes keep running while you edit.");
        add ("What's new", "Open, small preset files",
             "Patches (.sgpatch) and module presets (.ogmod) are plain XML you can read and edit in any text editor.\n\n"
             "Files now store only the controls that differ from their default (marked sparse=\"1\"), each value written as the shortest number that reads back exactly. Older files that list every control still load.\n\n"
             "Inside a patch: Settings, one Node per module (type, position, label, locked controls, P = parameter name and value in its own units, Extra = base64 float data for drawn waves and samples), Cable (source node/port to destination node/port), MacroMap, CcMap and the Panel layout. The full description is in OPEN_PRESET_FORMAT.md next to the source code.\n\n"
             "User presets live in <user presets>/<Category>/<Name>.sgpatch; module presets in <presets>/<module type>/<Category>/<Name>.ogmod.");
        add ("What's new", "Earlier additions",
             "- Random in the full-screen editors (dice next to the editor tools): new values for the module, with amount, smart ranges, morph and per-control locks in its menu.\n"
             "- Ctrl + mouse-wheel zooms the text in the preset browser, history, module presets and Help, like in a web browser.\n"
             "- Output scope in the top bar before the main gain.\n"
             "- Clear canvas and computer-keyboard playing (standalone only).\n"
             "- Note tools: Arpeggiator, Chord, Strum, Humanize; Pitch Follower and Tuner.\n"
             "- Module browser can filter by port compatibility with the selected port.\n"
             "- PANEL: control styles, templates and automatic anchors.\n"
             "- Single-cycle resynthesis: drop an audio file on a supported oscillator.\n"
             "- New icons for every module, function graphs and spectrum previews.");
        add ("Getting started", "Welcome to Open Grid",
             "Open Grid is a modular audio instrument and effect builder. Create a patch by placing modules on the GRID, connecting their ports, and adjusting their controls. Use PANEL to create a playable front panel. The same editor and help system are included in the standalone app and the VST3 plugin.\n\nQuick start\n1. Choose a starting patch from Options > New patch from template.\n2. Press Tab or Space on the grid, search for a module, then press Enter to add it.\n3. Drag from an output port to a compatible input.\n4. Select a module to see its controls and description in the Inspector. Double-click a module display to open its full editor.\n5. Save from Options. Use BUILD to export the current patch as a separate instrument or effect plugin.");
        add ("Getting started", "The GRID workspace",
             "The GRID is the patching workspace. Modules process audio, modulation, notes, or control signals. A cable carries one signal type; compatible ports highlight while connecting. Inputs can accept multiple cables where the module supports summing.\n\nDrag a module header to move it. Select modules to inspect their controls. The minimap helps move around large patches. Use Fit to frame all modules and Tidy to arrange them by signal flow. The browser on the left searches built-in modules, plugins, macros, and saved code. The Inspector on the right shows the selected module's parameters and actions.");
        add ("Getting started", "The PANEL workspace",
             "PANEL is the user-facing control surface for a patch. Use it to arrange knobs, switches, meters, displays, and module control groups. Enter edit mode to add or arrange controls; use play mode to operate the finished panel. Controls can be bound to module parameters and macros. Save the patch to store panel layout. Ctrl+Tab switches between GRID and PANEL.");
        add ("Getting started", "Working with modules",
             "Add a module from the browser, quick-add search, or by dragging from a port into empty grid space. Select it to view its description, parameters, and available actions. Double-click the module body or header to open its specialized editor when available. Right-click modules, ports, cables, and editor displays for context actions.\n\nModule descriptions in the browser and Inspector explain signal flow, control behavior, and editor gestures. Search this Help window by module name to find the detailed built-in module reference.");
        add ("Patch workflow", "Cables and signal flow",
             "Drag from an output port to an input port to connect modules. Drag from an existing input to change its cable; hold Shift to add another cable when the input supports summing. Drag an output into empty canvas space to quick-add a compatible connected module. Right-click a port or cable to send it to the Debugger probe. Double-click or Alt-click a cable to remove it.\n\nAudio, pitch, gate, MIDI, and modulation ports use distinct colors. Check the port labels and module descriptions when a connection is rejected or produces silence.");
        add ("Patch workflow", "Presets and patch files",
             "Click Preset Browser in the toolbar (or press Ctrl+P) to select, search, step through and favourite presets. The Voices section sits under the Grid tab; the Modules panel and GPU (OpenGL) rendering are switched in Options > Appearance. Pitched oscillators show Octave, Semi and Cents on their grid face. Your own items in the Modules panel and the quick-add browser support Ctrl / Shift selection, rectangle selection with either mouse button (right-drag from an item too) and a right-click menu (Add, Rename, Duplicate, Delete, Show in Explorer). Options > Save stores the current patch; Save as chooses a file location. Patch files keep modules, cables, control values, editable curves, supported sample data, and panel layout.\n\nA built plugin contains the patch state at the time it was exported. Later patch or code changes require another export to update that plugin.");
        add ("Patch workflow", "Instrument, Audio FX, and Note FX",
             "Options > Audio Processing Mode selects Instrument, Audio FX (Polyphonic), Audio FX (Global), or Note FX. Instrument patches receive MIDI notes and produce audio. Audio FX patches process incoming audio; add an Audio In module and connect it through the effect chain. Note FX patches transform or generate MIDI; connect a MIDI Out module and choose MIDI pass-through behavior as needed. The BUILD page uses the selected role when preparing plugin targets.");
        add ("Patch workflow", "MIDI, voices, and performance",
             "The top bar sets polyphony, voice mode, and glide. Poly mode allocates separate voices; Mono and Legato reuse a voice with different note retrigger behavior. MPE can be enabled under Options > Settings > MPE; use an MPE module to route per-note pressure, slide, and bend. The keybed provides audition and performance controls. Its HELD meter shows currently held notes; released voices can continue processing their envelope tails until they become silent.");
        add ("Patch workflow", "Audio setup and safety",
             "In the standalone app, choose the audio device and input/output channels in the device settings. For an audio effect, enable the required input channels and connect Audio In in the patch. Keep the output connected to an output module. The emergency stop button silences the patch and resets modules; press it again to resume. Use conservative feedback and gain settings, especially when monitoring live input.");
        add ("Patch workflow", "CPU, memory, and debugging",
             "The top CPU meter estimates engine load; the keybed HELD meter shows notes still held, while release tails may continue using DSP voices. The Debugger reports compilation warnings, signal probes, and module activity. Right-click a cable or port to probe its signal. The BUILD page reports build stages and compiler output. If audio crackles, reduce oversampling, voice count, grain density, update rates, or other high-cost settings; then inspect the CPU and peak readouts again.");
        add ("Patch workflow", "Build a VST3 or standalone instrument",
             "The BUILD workspace exports the current patch as its own VST3 or standalone product. Choose the product type and build configuration, check the displayed instrument/effect role, and start the build. Build output and errors appear in the log. The exported product contains the patch as it exists at build time. The main Open Grid application/plugin and a patch exported from its BUILD page are different products.");
        add ("Patch workflow", "Use Open Grid as a VST3 plugin",
             "Load Open Grid in a VST3 host to edit and play patches inside the host. The editor, GRID, PANEL, code modules, and this Help window are shared with the standalone version. Host MIDI, transport, sample rate, and audio routing depend on the host and patch mode. Save patches using Options; use the host's project save to preserve the plugin instance and its state. Use the standalone app when you need direct audio-device selection.");
        add ("Patch workflow", "DSP Lab checkpoints and benchmarks",
             "DSP LAB adds a checkpoint dock beside the Grid. Capture saves the current patch. Import adds an existing patch or checkpoint to the list. Load to Grid saves a recovery checkpoint first, then loads the selected graph for editing and audition. Select a built-in module and click DSP Bench to measure a private instance at its current knob values. Use the code editor Bench for custom code.");
        add ("Editors", "Sequencers and MIDI modules",
             "New Sequencer modules wait for pulses at Clock. Run enables playback and Reset restarts the pattern. Choose Host Transport, Free Run, Hold Keys or Arpeggiate for different playback behavior. Signals only sends Pitch, Gate, Velocity and timing through cables. Voices + MIDI plays the grid's voices and generates MIDI. Drop a .mid file onto Sequencer to import it.\n\nDouble-click Step Sequencer to draw bipolar values in the columns and edit gates in the numbered lane. In its compact grid display, Ctrl-drag enables gates and Ctrl+Shift-drag mutes them.");
        add ("Getting started", "Edit History and output Scope",
             "History beside Redo shows the current state, earlier edits and available redo states. Double-click a row to restore it. Scope in the main toolbar shows the left and right channels after master gain. Use the Scope module to monitor a signal elsewhere in a patch.");
        add ("Editors", "Sampler and time stretching",
             "Load an audio file into a Sampler from its editor or the Inspector. The waveform editor supports zoom and warp marker editing where enabled. Click to place a marker and double-click a marker to remove it. Use the transport controls to audition playback. Warp markers align source positions with the beat grid; keep markers in chronological order and use a sensible tempo reference to avoid artifacts. The sampler's source, loop, pitch, and stretch controls determine playback behavior.");
        add ("Editors", "Oscillators and spectral editing",
             "Open a supported oscillator's full editor by double-clicking its waveform display. In waveform and harmonic editors, enable drawing and drag to edit the selected source. Spectral Osc offers harmonic shaping, masks, and spectral warps. Phase Distortion bends oscillator phase and offers mutator curves. Wavetable editors manage frames and playback positions. Changes are stored with the patch. Use the editor's own control labels and module reference below for parameter meanings.");
        add ("Editors", "Granular and resynthesis modules",
             "Granular modules create overlapping grains from a sample or live input. Source mode, position, size, density, pitch, window, and mix determine the result. Drop an audio file on the full-screen editor or choose Load audio. The stereo waveform is color coded; use the mouse wheel to zoom around the pointer. Click to add a warp anchor, drag its marker to move the source point while its timeline position stays fixed, and double-click it to remove it. Anchors retime the sample scan and are saved with the patch. Connect audio for live input. Resynthesis modules analyze a source and reconstruct it from partials, noise, or spectral frames; allow analysis to finish before auditioning and use the editor's controls to trade detail for CPU use.");
        add ("Editors", "Filters, effects, and feedback",
             "Filters and effects reshape audio. Full editors may expose response curves, envelopes, impulse responses, or stereo controls. Draw on supported displays to edit curves; right-click gestures may erase or reset. Feedback connections can create resonances and unstable level growth. Choose the feedback mode in Options > Settings > Engine and keep loop gain under control. Use the emergency stop if a patch becomes unexpectedly loud.");
        add ("Editors", "Code editor: Spectra Script",
             "Spectra Script is a compact DSP language. Declare in/out ports, parameters, variables, and buffers before sections. @init runs during initialization, @block runs once per processing block, and @sample runs for each sample. @draw describes the module face and can show the waveform or spectrum. Ctrl+Space opens completion; hover help describes names. Read diagnostics, run the test bench, and press Apply (F5). The full language reference is in Docs/Module_Development_Manual.md in the source distribution.");
        add ("Editors", "Code editor: C++ Code",
             "C++ Code modules compile C++20 in the configured toolchain. Declare the module with SG_NAME, SG_INPUT, SG_OUTPUT, and SG_PARAM/SG_CHOICE/SG_TOGGLE, then implement process(Voice&, Context&, Inputs&, Outputs&, Params&, n). Store persistent DSP state in Voice. SG_UI exposes declared controls in PANEL. SG_DISPLAY enables a custom Draw display. Never allocate, access files, or call UI code in the audio callback. Use Build/Apply and inspect compiler diagnostics; a failed compile leaves the last working module active. See Docs/Module_Development_Manual.md for complete examples.");
        add ("Reference", "Keyboard shortcuts",
             "GRID\nTab or Space: quick-add search\nF: frame all modules    + / -: zoom\nWheel: pan    Ctrl+wheel or pinch: zoom\nMiddle mouse or Alt-drag: pan\nDelete: remove selection    Ctrl+D: duplicate\nCtrl+C / Ctrl+V: copy / paste    Ctrl+A: select all\nCtrl+Z / Ctrl+Y: undo / redo\nRight-click: context menu\n\nAPP AND PLUGIN\nF1: open this Help window    Esc: close an open editor or browser\nCtrl+S: save patch    Ctrl+O: open patch\nCtrl+P: preset browser    Ctrl+Tab: switch GRID / PANEL\nCtrl+B: build current patch (standalone app)\nCtrl+. or F12: emergency stop / resume\n\nKNOBS\nDrag to change; Shift-drag for fine adjustment; double-click or Ctrl-click to reset. Ctrl+mouse-wheel changes text size in supported browsers and inspectors.");
        add ("Reference", "Troubleshooting",
             "No sound: check the patch mode, audio/MIDI routing, module levels, voice count, and output connection. For Audio FX in standalone, enable audio inputs.\n\nCrackles or CPU peaks: lower voice count or oversampling, reduce expensive spectral/granular settings, and inspect the CPU meter and Debugger.\n\nA module is silent: select it and read its Inspector description; verify required inputs, trigger/gate, source mode, and level.\n\nScript/C++ does not update: read the Problems list, fix compile errors, then Apply/Build. A previous successful C++ build remains active when a new build fails.\n\nVST3/standalone export fails: read the BUILD log from the first error upward. Confirm the compiler and JUCE paths in BUILD settings. Missing build tools or permissions must be corrected before retrying.\n\nPatch looks different in a host: plugin state is saved in the host project; save both the patch file and host project when appropriate.");

        add ("DSP Lab", "Oscillator Discovery", "Open DSP Lab, choose Oscillator in the experiment selector and press Start. Pause to audition or load a checkpoint. Accepted modules appear under My Code / DSP Lab. Search Help for their names to inspect the evolved equations.");
        const auto discoveryDir=codelib::folder().getChildFile("DSP Lab");
        for(const auto& file:discoveryDir.findChildFiles(juce::File::findFiles,false,"*.sgscript"))
        {
            const auto notes=codelib::oscillatorNotes(file);
            if(notes.isNotEmpty()) add("Discovered oscillators",file.getFileNameWithoutExtension(),notes);
        }
        // The registry is the live source of truth for built-in module descriptions.
        for (const auto& type : sg::Registry::get().all())
            if (type && ! type->spec.hidden)
                add ("Module reference / " + juce::String (sg::categoryName (type->spec.cat)), type->spec.name.c_str(),
                     type->spec.help.empty() ? juce::String ("No extended description is available for this module.") : juce::String (type->spec.help));
    }

};
}
