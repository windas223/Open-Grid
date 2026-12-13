// =============================================================================
//  Spectra Grid - smart code editor
// =============================================================================
#include <regex>
#include "CodeEditorPanel.h"
#include "ScriptToCpp.h"
#include <functional>
#include "UserLibraryList.h"
#include "BuildSystem.h"
#include "NativeCode.h"
#include "../Core/SGCore.h"
#include <numeric>

namespace sgui
{
using namespace sg;

//==============================================================================
// Tokeniser
int ScriptTokeniser::readNextToken (juce::CodeDocument::Iterator& src)
{
    src.skipWhitespace();
    const auto c = src.peekNextChar();
    if (c == 0) return tError;
    if (c == '/')
    {
        src.skip();
        if (src.peekNextChar() == '/') { src.skipToEndOfLine(); return tComment; }
        if (src.peekNextChar() == '*')
        {
            src.skip();
            juce::juce_wchar last = 0;
            while (! src.isEOF()) { const auto ch = src.nextChar(); if (last == '*' && ch == '/') break; last = ch; }
            return tComment;
        }
        return tOperator;
    }
    if (c == '#') { src.skipToEndOfLine(); return tComment; }
    if (c == '"')
    {
        src.skip();
        while (! src.isEOF()) { const auto ch = src.nextChar(); if (ch == '"' || ch == '\n') break; }
        return tString;
    }
    if (juce::CharacterFunctions::isDigit (c) || (c == '.'))
    {
        while (juce::CharacterFunctions::isDigit (src.peekNextChar()) || src.peekNextChar() == '.' || src.peekNextChar() == 'e') src.skip();
        return tNumber;
    }
    if (juce::CharacterFunctions::isLetter (c) || c == '_' || c == '@')
    {
        juce::String w;
        while (juce::CharacterFunctions::isLetterOrDigit (src.peekNextChar()) || src.peekNextChar() == '_' || src.peekNextChar() == '@')
            w += juce::String::charToString (src.nextChar());
        if (w.startsWithChar ('@')) return tDirective;
        for (auto& k : script::keywords()) if (w == juce::String (k)) return tKeyword;
        for (auto& f : script::builtinFuncs()) if (w == f.name) return tFunc;
        for (auto& f : script::drawFuncs()) if (w == f.name) return f.args == 0 ? tBuiltin : tFunc;
        for (auto& v : script::builtinVars()) if (w == v.name) return tBuiltin;
        if (declared.count (w)) return tDeclared;
        return tIdent;
    }
    src.skip();
    return tOperator;
}

juce::CodeEditorComponent::ColourScheme ScriptTokeniser::getDefaultColourScheme()
{
    juce::CodeEditorComponent::ColourScheme cs;
    cs.set ("Error", juce::Colour (0xffff5e57));
    cs.set ("Comment", juce::Colour (0xff6b7686));
    cs.set ("Keyword", juce::Colour (0xffc792ea));
    cs.set ("Directive", juce::Colour (0xffff9f43));
    cs.set ("Function", juce::Colour (0xff82aaff));
    cs.set ("Builtin", juce::Colour (0xff5ee8d2));
    cs.set ("Number", juce::Colour (0xfff78c6c));
    cs.set ("String", juce::Colour (0xffc3e88d));
    cs.set ("Operator", juce::Colour (0xff89ddff));
    cs.set ("Identifier", juce::Colour (0xffe9edf3));
    cs.set ("Declared", juce::Colour (0xffffcb6b));
    return cs;
}

//==============================================================================
bool SmartCodeEditor::keyPressed (const juce::KeyPress& k)
{
    if (k.getModifiers().isCommandDown() && onZoomText)
    {
        const auto ch = k.getTextCharacter(); const int kc = k.getKeyCode();
        if (ch == '+' || ch == '=' || kc == '=' || kc == juce::KeyPress::numberPadAdd) { onZoomText (1.0f); return true; }
        if (ch == '-' || kc == '-' || kc == juce::KeyPress::numberPadSubtract) { onZoomText (-1.0f); return true; }
        if (kc == '0') { onZoomText (100.0f); return true; }      // reset
    }
    if (onKeyFirst && onKeyFirst (k)) return true;
    const bool r = juce::CodeEditorComponent::keyPressed (k);
    if (onCaretMoved) onCaretMoved();
    return r;
}

void SmartCodeEditor::addPopupMenuItems (juce::PopupMenu& m, const juce::MouseEvent* e)
{
    juce::CodeEditorComponent::addPopupMenuItems (m, e);          // Cut, Copy, Paste, Delete, Select all, Undo, Redo
    menuLine = e != nullptr ? getPositionAt (e->x, e->y).getLineNumber() + 1 : getCaretPos().getLineNumber() + 1;
    bool here = false; for (auto& mk : marks) here |= mk.line == menuLine;
    if (here || ! marks.empty()) m.addSeparator();
    if (here) m.addItem (9001, "Copy the error on this line");
    if (! marks.empty()) m.addItem (9002, "Copy all errors");
}

void SmartCodeEditor::performPopupMenuAction (int id)
{
    if (id == 9001)
    {
        juce::StringArray t;
        for (auto& mk : marks) if (mk.line == menuLine) t.add ("line " + juce::String (mk.line) + ":" + juce::String (mk.col) + "  " + (mk.error ? "error" : "warning") + "  " + mk.message);
        juce::SystemClipboard::copyTextToClipboard (t.joinIntoString ("\n"));
        return;
    }
    if (id == 9002) { if (allErrorsText) juce::SystemClipboard::copyTextToClipboard (allErrorsText()); return; }
    juce::CodeEditorComponent::performPopupMenuAction (id);
}

void SmartCodeEditor::mouseDown (const juce::MouseEvent& e)
{
    juce::CodeEditorComponent::mouseDown (e);
    if (onCaretMoved) onCaretMoved();
}

void SmartCodeEditor::paintOverChildren (juce::Graphics& g)
{
    juce::CodeEditorComponent::paintOverChildren (g);
    auto& d = getDocument();
    for (auto& m : marks)
    {
        if (m.line < 1 || m.line > d.getNumLines()) continue;
        const juce::CodeDocument::Position a (d, m.line - 1, 0);
        const auto lineText = d.getLine (m.line - 1);
        const int len = juce::jmax (1, lineText.trimEnd().length());
        const juce::CodeDocument::Position b (d, m.line - 1, len);
        const auto ra = getCharacterBounds (a), rb = getCharacterBounds (b);
        if (ra.getBottom() < 0 || ra.getY() > getHeight()) continue;
        const auto colr = m.error ? col::error : col::warn;
        g.setColour (colr.withAlpha (0.10f));
        g.fillRect (juce::Rectangle<int> (0, ra.getY(), getWidth(), ra.getHeight()));
        juce::Path wave;
        const float y = (float) ra.getBottom() - 1.5f;
        float x = (float) ra.getX();
        wave.startNewSubPath (x, y);
        for (bool up = true; x < (float) rb.getRight(); up = ! up) { x += 3.0f; wave.lineTo (x, up ? y - 2.0f : y); }
        g.setColour (colr);
        g.strokePath (wave, juce::PathStrokeType (1.2f));
        g.fillEllipse (3.0f, (float) ra.getCentreY() - 3.5f, 7.0f, 7.0f);
    }
    // error lens: "error: message" after the end of each marked line (first mark of the line, errors win)
    if (inlineMessages)
    {
        std::map<int, const Mark*> byLine;
        for (auto& m : marks)
        {
            if (m.message.isEmpty()) continue;
            auto it = byLine.find (m.line);
            if (it == byLine.end() || (m.error && ! it->second->error)) byLine[m.line] = &m;
        }
        g.setFont (getFont().withHeight (getFont().getHeight() * 0.86f).withStyle (juce::Font::italic));
        for (auto& [line, m] : byLine)
        {
            if (line < 1 || line > d.getNumLines()) continue;
            const auto lineText = d.getLine (line - 1);
            const auto rb = getCharacterBounds (juce::CodeDocument::Position (d, line - 1, juce::jmax (0, lineText.trimEnd().length())));
            if (rb.getBottom() < 0 || rb.getY() > getHeight()) continue;
            int more = -1; for (auto& x : marks) if (x.line == line) ++more;
            const int x0 = juce::jmax (rb.getRight() + (int) (getCharWidth() * 3.0f), textLeft() + 40);
            auto box = juce::Rectangle<int> (x0, rb.getY(), getWidth() - x0 - 16, rb.getHeight());
            if (box.getWidth() < 60) continue;
            const auto colr = m->error ? col::error : col::warn;
            juce::String txt = (m->error ? juce::String::fromUTF8 ("\xe2\x97\x8f ") : juce::String::fromUTF8 ("\xe2\x96\xb2 ")) + "line " + juce::String (line) + ": " + m->message;
            if (more > 0) txt += "   (+" + juce::String (more) + " more)";
            g.setColour (colr.withAlpha (0.10f));
            const int tw = juce::jmin (box.getWidth(), juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), txt) + 12);
            g.fillRoundedRectangle (box.withWidth (tw).toFloat().reduced (0.0f, 1.0f), 3.0f);
            g.setColour (colr.withAlpha (0.92f));
            g.drawText (txt, box.withTrimmedLeft (6), juce::Justification::centredLeft, true);
        }
    }
    if (flashLine >= 1 && flashLine <= d.getNumLines())
    {
        const auto ra = getCharacterBounds (juce::CodeDocument::Position (d, flashLine - 1, 0));
        g.setColour (col::accent.withAlpha (0.12f));
        g.fillRect (juce::Rectangle<int> (0, ra.getY(), getWidth(), ra.getHeight()));
    }
}

juce::String SmartCodeEditor::getTooltip()
{
    // v70: no help popups while a mouse button is held (drag-selecting made them flash on and off)
    if (juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown()) return {};
    const auto mp = getMouseXYRelative();
    if (mp.x < textLeft())
    {
        // over the gutter: all messages of that line
        const auto pos = getPositionAt (textLeft() + 2, mp.y);
        juce::String t;
        for (auto& m : marks) if (m.line == pos.getLineNumber() + 1 && m.message.isNotEmpty())
            t << (t.isEmpty() ? "" : "\n") << (m.error ? "error" : "warning") << " (line " << m.line << "): " << m.message;
        return t;
    }
    const auto pos = getPositionAt (mp.x, mp.y);
    const auto ra = getCharacterBounds (pos);
    juce::String t;
    // the word under the mouse (only when the mouse is really over text)
    if (hoverText && std::abs (ra.getCentreY() - mp.y) <= ra.getHeight() && pos.getIndexInLine() < pos.getLineText().trimEnd().length())
        t = hoverText (pos.getPosition());
    for (auto& m : marks)
        if (m.line == pos.getLineNumber() + 1 && m.message.isNotEmpty())
            t << (t.isEmpty() ? "" : "\n") << (m.error ? "error" : "warning") << " (line " << m.line << "): " << m.message;
    return t;
}

//==============================================================================
void CodeEditorPanel::Completion::paintListBoxItem (int r, juce::Graphics& g, int w, int h, bool sel)
{
    if (r < 0 || r >= items.size()) return;
    if (sel) g.fillAll (col::accent.withAlpha (0.3f));
    int x = 8;
    if (r < kinds.size() && kinds[r] >= 0)
    {
        static const juce::uint32 kc[] = { 0xff7bed9f, 0xffffb86c, 0xff7bdcff, 0xffbd93f9, 0xfff1fa8c, 0xffff79c6, 0xffff9f43, 0xff8be9fd, 0xff6272a4, 0xffe0e0e0, 0xffa0a0a0 };
        const auto k = (sg::assist::Kind) kinds[r];
        const juce::String badge = juce::String (sg::assist::kindName (k)).substring (0, 1).toUpperCase();
        g.setColour (juce::Colour (kc[juce::jlimit (0, 10, kinds[r])]).withAlpha (0.85f));
        g.fillRoundedRectangle (6.0f, (float) h * 0.5f - 7.0f, 14.0f, 14.0f, 3.0f);
        g.setColour (col::bg); g.setFont (uiFont (10.0f, true));
        g.drawText (badge, 6, h / 2 - 7, 14, 14, juce::Justification::centred);
        x = 26;
    }
    g.setColour (col::text); g.setFont (monoFont (13.0f));
    g.drawText (items[r], x, 0, w / 2 - x + 8, h, juce::Justification::centredLeft, true);
    g.setColour (col::textDim); g.setFont (uiFont (11.5f));
    g.drawText (help[r], w / 2 - 20, 0, w / 2 + 14, h, juce::Justification::centredRight, true);
}

void CodeEditorPanel::TestView::paint (juce::Graphics& g)
{
    const ScopedTextScale sts (textScale);
    auto r = getLocalBounds().toFloat();
    g.setColour (col::bg); g.fillRoundedRectangle (r, 4.0f);
    if (bench != nullptr) { paintBench (g); return; }
    if (wave.empty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawFittedText ("HOW TO TEST THIS MODULE\n\n"
                          "1. Pick a test signal on the left (sine, saw, noise, impulse, a note...).\n"
                          "2. Run test - renders it offline and shows the waveform, level and DC here.\n"
                          "3. Bench - the full analyzer (like Plugin Doctor): response, THD, aliasing, SNR, IMD, tuning, CPU and code checks, "
                          "each with a fix. Click the tabs above the graph for each analysis, click a code item to jump to its line, right-click to copy the report.",
                          getLocalBounds().reduced (14), juce::Justification::centredLeft, 10);
        return;
    }
    auto wr = r.removeFromTop (r.getHeight() * 0.42f).reduced (6.0f);
    auto sr = r.removeFromTop (r.getHeight() * 0.62f).reduced (6.0f);
    float pk = 1.0e-3f; for (float v : wave) pk = std::max (pk, std::abs (v));
    juce::Path p;
    const int n = (int) wave.size();
    for (int x = 0; x < (int) wr.getWidth(); ++x)
    {
        const int i0 = x * n / (int) wr.getWidth(), i1 = std::min (n, (x + 1) * n / (int) wr.getWidth() + 1);
        float lo = 0, hi = 0; for (int i = i0; i < i1; ++i) { lo = std::min (lo, wave[(size_t) i]); hi = std::max (hi, wave[(size_t) i]); }
        g.setColour (col::accent.withAlpha (0.85f));
        g.drawVerticalLine ((int) wr.getX() + x, wr.getCentreY() - hi / pk * wr.getHeight() * 0.48f, wr.getCentreY() - lo / pk * wr.getHeight() * 0.48f + 1.0f);
    }
    g.setColour (col::textDim); g.setFont (uiFont (10.0f)); g.drawText ("output (L), 8192 samples", wr.toNearestInt(), juce::Justification::topLeft);
    // spectrum (log frequency, dB)
    g.setColour (col::outline); g.drawRect (sr);
    juce::Path sp;
    const int nb = (int) spec.size();
    for (int x = 0; x < (int) sr.getWidth(); ++x)
    {
        const float f = 20.0f * std::pow (1000.0f, (float) x / sr.getWidth());
        const int bin = juce::jlimit (1, nb - 1, (int) (f / 24000.0f * (float) nb));
        const float db = juce::jlimit (-100.0f, 0.0f, spec[(size_t) bin]);
        const float y = sr.getY() + (-db / 100.0f) * sr.getHeight();
        if (x == 0) sp.startNewSubPath (sr.getX(), y); else sp.lineTo (sr.getX() + (float) x, y);
    }
    g.setColour (col::accent2); g.strokePath (sp, juce::PathStrokeType (1.2f));
    g.setColour (col::textDim); g.drawText ("spectrum 20 Hz - 20 kHz", sr.toNearestInt().reduced (3), juce::Justification::topLeft);
    g.setColour (col::text); g.setFont (monoFont (11.5f));
    g.drawFittedText (stats, r.reduced (6.0f).toNearestInt(), juce::Justification::topLeft, 6);
}

//==============================================================================
static const char* kExamples[][2] = {
    { "Oscillator + folder (default)", nullptr },
    { "Resonant filter (TPT SVF)",
R"(@name "Code SVF"
in  audio In
in  mod   CutMod
out audio Out
param Cutoff 20 20000 1200 "Hz"
param Res 0 1 0.4
choice Mode "Low-pass" "Band-pass" "High-pass"
ui xy Cutoff Res
var ic1, ic2;

@sample
fc = clamp(Cutoff * exp2(CutMod * 4), 20, srate * 0.45);
g = tan(pi * fc / srate);
k = 2 - 1.98 * Res;
a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
v3 = In - ic2; v1 = a1 * ic1 + a2 * v3; v2 = ic2 + a2 * ic1 + a3 * v3;
ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
Out = Mode == 0 ? v2 : Mode == 1 ? v1 : In - k * v1 - v2;
)" },
    { "Ping-pong feedback delay",
R"(@name "Code Delay"
@global
in  audio In
out audio Out
param Time 10 1000 350 "ms"
param Feedback 0 0.95 0.5
param Mix 0 1 0.35
param Tone 0 1 0.6
buf line[96000]
var w, lp;

@sample
d = clamp(Time * srate / 1000 * (ch == 1 ? 1.5 : 1), 1, len(line) - 2);
y = read(line, w - d);
lp += (y - lp) * (0.05 + Tone * 0.9);
line[w] = In + lp * Feedback;
w = (w + 1) % len(line);
Out = mix(In, y, Mix);
)" },
    { "Bit crusher / downsampler",
R"(@name "Code Crush"
in  audio In
out audio Out
param Bits 1 16 6
param Rate 100 48000 6000 "Hz"
toggle Dither 0
var held, acc;

@sample
acc += Rate / srate;
if (acc >= 1) {
    acc -= floor(acc);
    q = pow(2, Bits - 1);
    held = round((In + Dither * noise() / q) * q) / q;
}
Out = held;
)" },
    { "Karplus-Strong pluck",
R"(@name "Code Pluck"
in  pitch Pitch
in  gate  Gate
out audio Out
param Damp 0 1 0.5
param Bright 0 1 0.7
buf string[4096]
var w, lastGate, lp, burst;

@sample
period = clamp(srate / mtof(Pitch), 2, len(string) - 2);
if (Gate > 0 && lastGate <= 0) burst = period;      // excite on note-on
lastGate = Gate;
x = burst > 0 ? noise() * Bright : 0;
burst -= 1;
y = read(string, w - period);
lp += (y - lp) * (1 - Damp * 0.9);
string[w] = x + lp * 0.996;
w = (w + 1) % len(string);
Out = y;
)" },
    { "Ring mod with LED + meter",
R"(@name "Code Ring"
in  audio In
out audio Out
param Freq 1 2000 220 "Hz"
param Mix 0 1 1
ui knob Freq
ui led on
ui meter lvl
var ph, lvl, on;

@sample
ph = wrap(ph + Freq / srate);
y = In * sin(twopi * ph);
Out = mix(In, y, Mix);
lvl = max(abs(Out), lvl * 0.9995);
on = ph < 0.5;
)" },
    { "Trance gate in code",
R"(@name "Code Gate"
@global
in  audio In
out audio Out
param Depth 0 1 1
param Smooth 0.5 30 3 "ms"
var env;

@sample
step = floor(beat * 4) % 16;            // 1/16 steps from the host position
pattern = step == 1 || step == 4 || step == 7 || step == 9 || step == 12 || step == 14 ? 0 : 1;
env += (pattern - env) * (1 - exp(-1 / (Smooth * srate / 1000)));
Out = In * (1 - Depth + Depth * env);
)" },
    { "MPE expressive voice",
R"(@name "Code MPE"
in  pitch Pitch
in  gate  Gate
out audio Out
param Bright 0 1 0.5
ui meter env
var ph, env, lp;

@sample
ph = wrap(ph + mtof(Pitch) / srate);         // Pitch includes per-note bend
x = saw(ph);
env += ((Gate > 0) * (0.3 + pressure) - env) * 0.003;
lp += (x - lp) * clamp(0.02 + slide * 0.6 + Bright * 0.3, 0, 1);
Out = lp * env * 0.4;
)" },
    { "Animated GUI: scope, spectrum, meter, clickable pad (@draw)",
R"(@name "GUI Drive"
// @draw paints the module's own display 30-60 times a second (on the grid and
// in the Module editor widget of the panel). Variables of the sound (env, Drive)
// can be read there; variables first used in @draw keep their value between frames.
in  audio In
out audio Out
param Drive 1 20 4
param Tone 0 1 0.5
var env

@sample
y = tanh(In * Drive);
lp += (y - lp) * (0.05 + Tone * 0.9);
Out = lp;
env = max(abs(Out), env * 0.9995);

@draw 130
clear(0.04, 0.05, 0.07)
// waveform of the output
color(0.3, 0.85, 1, 1); thick(1.5)
moveto(0, H * 0.35)
for (i = 0; i <= 128; i += 1) lineto(i / 128 * W * 0.62, H * 0.35 - wave(i / 128) * H * 0.3)
stroke()
// spectrum bars, colour cycling with time
for (b = 0; b < 32; b += 1) {
  v = spectrum(b / 31);
  hsv(fract(b / 40 + time * 0.05), 0.7, 0.9, 0.9);
  fillrect(b * W * 0.62 / 32, H - v * H * 0.45, W * 0.62 / 32 - 1, v * H * 0.45);
}
// level meter with a peak hold
hold = max(env, hold - dt * 0.5)
color(0.15, 0.17, 0.2, 1); fillrect(W * 0.66, 6, 10, H - 12)
color(0.3, 1, 0.5, 1); fillrect(W * 0.66, 6 + (H - 12) * (1 - min(env, 1)), 10, (H - 12) * min(env, 1))
color(1, 0.9, 0.3, 1); fillrect(W * 0.66, 6 + (H - 12) * (1 - min(hold, 1)), 10, 2)
// pad: click / drag sets Drive (x) and Tone (y); a pulsing ring shows where it is
px = W * 0.74; pw = W * 0.24;
color(0.12, 0.13, 0.17, 1); roundrect(px, 6, pw, H - 12)
if (mousedown && mousex > px) { setparam(0, 1 + 19 * clamp((mousex - px) / pw, 0, 1)); setparam(1, clamp(1 - (mousey - 6) / (H - 12), 0, 1)); }
cx = px + (Drive - 1) / 19 * pw; cy = 6 + (1 - Tone) * (H - 12);
color(1, 0.6, 0.2, 0.35 + 0.3 * sin(time * 6)); fillcircle(cx, cy, 7 + env * 10)
color(1, 0.7, 0.3, 1); fillcircle(cx, cy, 4)
color(0.8, 0.8, 0.9, 1); textsize(10); number(px + 4, H - 10, Drive)
)" },
};

//==============================================================================
CodeEditorPanel::CodeEditorPanel (SpectraGridProcessor& p) : proc (p)
{
    editor = std::make_unique<SmartCodeEditor> (doc, &scriptTok);
    editor->allErrorsText = [this] { return problemsText (false); };
    editor->onZoomText = [this] (float st) { zoomText (st); }; editor->hoverText = [this] (int pos) { return hoverAt (pos); };
    editor->setFont (monoFont (textSize()));
    editor->setTabSize (4, true);
    editor->setLineNumbersShown (true);
    editor->setColourScheme (scriptTok.getDefaultColourScheme());
    editor->setColour (juce::CodeEditorComponent::backgroundColourId, col::bg);
    editor->setColour (juce::CodeEditorComponent::lineNumberBackgroundId, col::panel);
    editor->setColour (juce::CodeEditorComponent::lineNumberTextId, col::textDim);
    editor->setColour (juce::CodeEditorComponent::highlightColourId, col::accent.withAlpha (0.25f));
    editor->setColour (juce::CaretComponent::caretColourId, col::accent);
    editor->onKeyFirst = [this] (const juce::KeyPress& k)
    {
        const auto m = k.getModifiers();
        if (k.getKeyCode() == juce::KeyPress::F5Key || (m.isCommandDown() && k.getKeyCode() == juce::KeyPress::returnKey)) { compileNow (true); return true; }
        if (m.isCommandDown() && m.isShiftDown() && (k.getKeyCode() == 'S' || k.getKeyCode() == 's') && ! cppMode) { saveToLibrary(); return true; }
        if (m.isCommandDown() && (k.getKeyCode() == 'S' || k.getKeyCode() == 's')) { if (cppMode) saveCpp(); else compileNow (true); return true; }
        if (m.isCtrlDown() && k.getKeyCode() == juce::KeyPress::spaceKey) { updateCompletion (true); return true; }
        if (completion.isVisible())
        {
            if (k.isKeyCode (juce::KeyPress::escapeKey)) { completion.setVisible (false); return true; }
            if (k.isKeyCode (juce::KeyPress::upKey)) { completion.list.selectRow (juce::jmax (0, completion.list.getSelectedRow() - 1)); return true; }
            if (k.isKeyCode (juce::KeyPress::downKey)) { completion.list.selectRow (juce::jmin (completion.items.size() - 1, completion.list.getSelectedRow() + 1)); return true; }
            if (k.isKeyCode (juce::KeyPress::returnKey) || k.isKeyCode (juce::KeyPress::tabKey)) { acceptCompletion(); return true; }
        }
        return false;
    };
    editor->onCaretMoved = [this] { updateHelpLine(); };
    addAndMakeVisible (*editor);
    doc.addListener (this);

    for (auto* b : { &applyBtn, &examplesBtn, &saveCodeBtn, &revertBtn, &closeBtn, &forkBtn, &saveBtn, &buildBtn, &testBtn, &moduleUiBtn }) addAndMakeVisible (b);
    saveCodeBtn.onClick = [this] { saveToLibrary(); };
    saveCodeBtn.setTooltip ("Save this code to My Code (Documents/Spectra Grid/Code) - Ctrl+Shift+S. Saved code shows up in the module browser.");
    examplesBtn.setTooltip ("My Code, examples, open / save code files");
    addAndMakeVisible (liveTg);
    liveTg.setToggleState (true, juce::dontSendNotification);
    liveTg.setTooltip ("Apply automatically while you type (whenever the code compiles)");
    applyBtn.setColour (juce::TextButton::buttonColourId, col::accent.withAlpha (0.45f));
    applyBtn.onClick = [this] { compileNow (true); };
    examplesBtn.onClick = [this] { showExamples(); };
    revertBtn.onClick = [this] { doc.replaceAllContent (appliedSource); };
    closeBtn.onClick = [this] { completion.setVisible (false); if (onClose) onClose(); };
    moduleUiBtn.onClick = [this] { if (onOpenModuleUi) onOpenModuleUi (nodeId); };
    for (auto* b : { &modeScriptBtn, &modeCppBtn }) { addAndMakeVisible (b); b->setClickingTogglesState (false); }
    modeScriptBtn.setConnectedEdges (juce::Button::ConnectedOnRight); modeCppBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    modeScriptBtn.onClick = [this]
    {   // C++ -> Script: a built-in module opens its Script draft (same as the old Open Script draft button)
        if (! cppMode || cppNode) return;     // a C++ Code module has no Script form
        if (openScript (nodeId)) editor->grabKeyboardFocus();
    };
    modeCppBtn.onClick = [this] { if (! cppMode && ! cppNode) convertToCpp(); };
    forkBtn.onClick = [this] { if (openScript (nodeId)) editor->grabKeyboardFocus(); };
    saveBtn.onClick = [this] { saveCpp(); };
    buildBtn.onClick = [this] { if (onBuild) onBuild(); };
    testBtn.onClick = [this] { testView.bench = nullptr; runTest(); };
    benchBtn.onClick = [this] { runBench (false); };
    testView.onJumpToLine = [this] (int line)
    {
        if (editor == nullptr) return;
        editor->flashLine = line;
        editor->scrollToLine (juce::jmax (0, line - 4));
        editor->moveCaretTo (juce::CodeDocument::Position (doc, line - 1, 0), false);
        editor->grabKeyboardFocus(); editor->repaint();
    };
    benchBtn.setTooltip ("DSP bench + analyzer (like Plugin Doctor): response, latency, THD / THD+N vs frequency and level, transfer curve, SNR, IMD (SMPTE, CCIF), "
                         "aliasing sweep, tuning across the keyboard, DC, noise, denormals, knob zipper noise, clicks, CPU, plus code checks (real-time safety and DSP quality) - each with a fix. "
                         "Re-runs by itself after every apply while the report is shown. Right-click the report to copy it.");
    benchBtn.setColour (juce::TextButton::buttonColourId, col::accent2.withAlpha (0.35f));
    addAndMakeVisible (benchBtn);
    addAndMakeVisible (qaToggle);
    addAndMakeVisible (repairBtn);
    repairBtn.onClick = [this] { startRepair(); };
    repairBtn.setTooltip ("Test a conservative source repair in isolation; reject and keep original on regression. No audio output.");
    qaToggle.setTooltip ("Run measured block deadline and finite-output checks at multiple rates and buffer sizes. No audio output.");
    testSrc.addItemList ({ "Note C3 (saw into audio inputs)", "Sine 220 Hz", "Saw 110 Hz", "White noise", "Impulse", "Sweep 20 Hz - 20 kHz", "Silence" }, 1);
    testSrc.setSelectedId (1, juce::dontSendNotification);
    addAndMakeVisible (testSrc);
    addAndMakeVisible (testView);
    problems.setRowHeight (20);
    problems.setColour (juce::ListBox::backgroundColourId, col::panel);
    problems.setMultipleSelectionEnabled (true);
    problems.onKey = [this] (const juce::KeyPress& k)
    {
        if (! k.getModifiers().isCommandDown()) return false;
        if (k.getKeyCode() == 'C' || k.getKeyCode() == 'c')
        {
            juce::SystemClipboard::copyTextToClipboard (problemsText (problems.getNumSelectedRows() > 0));
            if (onStatus) onStatus ("Problems copied to the clipboard");
            return true;
        }
        if (k.getKeyCode() == 'A' || k.getKeyCode() == 'a') { juce::SparseSet<int> all; all.addRange ({ 0, (int) diags.size() }); problems.setSelectedRows (all); return true; }
        return false;
    };
    problems.setTooltip ("Click: go to the line. Double-click: select the code. Shift / Ctrl + click: select several, Ctrl+C copies them. Right-click: copy / select all.");
    addAndMakeVisible (problems);
    drawerOpen = toolchain::settings().getBoolValue ("uiCodeDetails", false);
    outputView.setMultiLine (true); outputView.setReadOnly (true);
    outputView.setColour (juce::TextEditor::backgroundColourId, col::panel);
    outputView.setColour (juce::TextEditor::textColourId, col::text);
    addChildComponent (outputView);
    for (auto* b : { &problemsTab, &outputTab, &benchTab, &drawerBtn }) addAndMakeVisible (b);
    auto choose = [this] (int page) { drawerOpen = ! drawerOpen || drawerPage != page; drawerPage = page; updateDrawer(); };
    problemsTab.onClick = [choose] { choose (0); };
    outputTab.onClick = [choose] { choose (1); };
    benchTab.onClick = [choose] { choose (2); };
    drawerBtn.onClick = [this] { drawerOpen = ! drawerOpen; updateDrawer(); };
    addChildComponent (copyErrBtn);
    copyErrBtn.setTooltip ("Copy every error and warning to the clipboard (paste it into a message, a forum post or an AI chat)");
    copyErrBtn.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (problemsText (false)); if (onStatus) onStatus ("Problems copied to the clipboard"); };
    helpLine.setFont (monoFont (12.5f));
    helpLine.setColour (juce::Label::textColourId, col::textDim);
    addAndMakeVisible (helpLine);
    addChildComponent (completion);
    completion.onPick = [this] { acceptCompletion(); };
    startTimerHz (20);
}

CodeEditorPanel::~CodeEditorPanel() { stopTimer(); doc.removeListener (this); }

// dark C++ scheme (JUCE's default scheme is made for light backgrounds)
static juce::CodeEditorComponent::ColourScheme darkCppScheme()
{
    juce::CodeEditorComponent::ColourScheme cs;
    cs.set ("Error", juce::Colour (0xffff5e57));       cs.set ("Comment", juce::Colour (0xff6b7686));
    cs.set ("Keyword", juce::Colour (0xffc792ea));     cs.set ("Operator", juce::Colour (0xff89ddff));
    cs.set ("Identifier", juce::Colour (0xffe9edf3));  cs.set ("Integer", juce::Colour (0xfff78c6c));
    cs.set ("Float", juce::Colour (0xfff78c6c));       cs.set ("String", juce::Colour (0xffc3e88d));
    cs.set ("Bracket", juce::Colour (0xffffcb6b));     cs.set ("Punctuation", juce::Colour (0xff89ddff));
    cs.set ("Preprocessor Text", juce::Colour (0xffff9f43));
    return cs;
}

void SmartCodeEditor::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d)
{
    if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && onZoomText)
    {
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        onZoomText (dy > 0 ? 1.0f : dy < 0 ? -1.0f : 0.0f);
        return;
    }
    juce::CodeEditorComponent::mouseWheelMove (e, d);
}

void CodeEditorPanel::zoomText (float steps)
{
    if (steps == 0.0f) return;
    auto& t = textSize();
    t = steps > 50.0f ? 14.0f : juce::jlimit (8.0f, 40.0f, t + steps);
    editor->setFont (monoFont (cppMode || cppNode ? t - 0.5f : t));
    helpLine.setText ("Text size " + juce::String (juce::roundToInt (t)) + " pt  (Ctrl + wheel / Ctrl + '+' '-', Ctrl + 0 resets)", juce::dontSendNotification);
    editor->repaint();
}

//------------------------------------------------------------------------------
bool CodeEditorPanel::openScript (int id)
{
    std::string src; juce::String name;
    bool isCpp = false;
    std::shared_ptr<sg::Node> origin;
    std::shared_ptr<sg::cpp::Module> mod;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (id);
        auto* sn = n ? dynamic_cast<ScriptNode*> (n->node.get()) : nullptr;
        auto* cn = n ? dynamic_cast<sg::CppCodeNode*> (n->node.get()) : nullptr;
        if (n == nullptr || n->node == nullptr) return false;
        if (cn != nullptr)
        {
            isCpp = true; src = cn->getSource(); mod = cn->getModule();
            if (cn->untrusted())
            {   // v72 security: native code from a patch / preset runs only after the user approved it
                juce::Component::SafePointer<CodeEditorPanel> safe (this);
                const int nid = id;
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Native C++ code from a file",
                    "This module's C++ code came with a patch or preset. Native code runs with your user rights, like any program.\n\n"
                    "Review the code first. Build and run it on this computer only if you trust where the patch came from.",
                    "Trust and build", "Not now", nullptr,
                    juce::ModalCallbackFunction::create ([safe, nid] (int r)
                    {
                        if (safe == nullptr || r == 0) return;
                        const juce::ScopedLock sl2 (safe->proc.patchLock);
                        if (auto* n2 = safe->proc.patch.find (nid))
                            if (auto* c2 = dynamic_cast<sg::CppCodeNode*> (n2->node.get())) c2->trustAndBuild();
                    }));
            }
        }
        else if (sn != nullptr) src = sn->getSource();
        else { origin = n->node; src = ScriptNode::templateFor (*origin); }
        name = n->node->spec.name;
    }
    nodeId = id; cppMode = false; cppNode = isCpp; pending = nullptr; cppStatus = {};
    historyRestoreVersion = proc.getHistoryRestoreVersion();
    scriptDraft = origin != nullptr;
    draftOrigin = origin;
    title = (isCpp ? "C++  -  " : scriptDraft ? "Script draft  -  " : "Code  -  ") + name;
    applyBtn.setButtonText (scriptDraft ? "Use Script" : "Apply (F5)");
    applyBtn.setTooltip (scriptDraft ? "Replace the native module with this script (F5)" : "Apply code to this module (F5)");
    juce::CodeTokeniser* tok = isCpp ? (juce::CodeTokeniser*) &cppTok : (juce::CodeTokeniser*) &scriptTok;
    // swap the tokeniser by recreating the editor component
    removeChildComponent (editor.get());
    auto keyFirst = editor->onKeyFirst; auto caret = editor->onCaretMoved;
    editor = std::make_unique<SmartCodeEditor> (doc, tok);
    editor->allErrorsText = [this] { return problemsText (false); };
    editor->onKeyFirst = keyFirst; editor->onCaretMoved = caret; editor->onZoomText = [this] (float st) { zoomText (st); }; editor->hoverText = [this] (int pos) { return hoverAt (pos); };
    editor->setFont (monoFont (isCpp ? textSize() - 0.5f : textSize())); editor->setTabSize (4, true);
    editor->setColourScheme (isCpp ? darkCppScheme() : tok->getDefaultColourScheme());
    editor->setColour (juce::CodeEditorComponent::backgroundColourId, col::bg);
    editor->setColour (juce::CodeEditorComponent::lineNumberBackgroundId, col::panel);
    editor->setColour (juce::CodeEditorComponent::lineNumberTextId, col::textDim);
    editor->setColour (juce::CodeEditorComponent::highlightColourId, col::accent.withAlpha (0.25f));
    editor->setColour (juce::CaretComponent::caretColourId, col::accent);
    addAndMakeVisible (*editor, 0);
    appliedSource = juce::String (src);
    doc.replaceAllContent (appliedSource);
    doc.clearUndoHistory();
    dirty = false;
    if (isCpp)
    {
        // show the state of the running module (its build may have failed or still be running)
        diags.clear();
        if (mod && ! mod->decl.ok()) { std::vector<sg::cpp::Diag> d = mod->decl.diags; setDiags (d); }
        else if (mod && mod->state.load() == 3) setDiags (mod->errors());
        else if (mod && mod->state.load() == 1) pending = mod;            // still compiling: watch it
        else setDiags ({});
    }
    else compileNow (false);
    testView.wave.clear(); testView.bench = nullptr; testView.repaint();
    for (auto* c : { (juce::Component*) &applyBtn, (juce::Component*) &examplesBtn, (juce::Component*) &saveCodeBtn, (juce::Component*) &revertBtn, (juce::Component*) &liveTg })
        c->setVisible (true);
    for (auto* c : { (juce::Component*) &testBtn, (juce::Component*) &testSrc, (juce::Component*) &testView }) c->setVisible (true);
    benchBtn.setVisible (true);
    benchBtn.setButtonText (origin && origin->spec.id == "polyadaa" ? "DSP Bench" : "Bench");
    liveTg.setVisible (! scriptDraft);
    moduleUiBtn.setVisible (scriptDraft);
    for (auto* c : { (juce::Component*) &forkBtn, (juce::Component*) &saveBtn, (juce::Component*) &buildBtn }) c->setVisible (false);
    updateHelpLine();
    resized(); repaint();
    editor->grabKeyboardFocus();
    return true;
}

void CodeEditorPanel::setDiags (const std::vector<sg::cpp::Diag>& d)
{
    compilerDiags = d;
    refreshCppDiags();
}

void CodeEditorPanel::refreshCppDiags()
{
    const auto merged = sg::assist::diagnoseCpp (doc.getAllContent().toStdString(), compilerDiags);
    diags.clear();
    for (auto& x : merged) { script::Diagnostic g; g.line = x.line; g.col = juce::jmax (1, x.col); g.error = x.error; g.message = x.message; diags.push_back (g); }
    lastOk = true; for (auto& g : diags) if (g.error) lastOk = false;
    showDiags();
}

void CodeEditorPanel::updateDrawer()
{
    toolchain::settings().setValue ("uiCodeDetails", drawerOpen);
    toolchain::settings().saveIfNeeded();
    resized(); repaint();
}

void CodeEditorPanel::showDiags()
{
    editor->marks.clear();
    for (auto& g : diags) editor->marks.push_back ({ g.line, g.col, g.error, juce::String (g.message) });
    problems.updateContent(); problems.repaint();
    editor->repaint();
    updateHelpLine();
    resized();
    repaint();
}

void CodeEditorPanel::compileCppModule (bool applyIfOk)
{
    const auto src = doc.getAllContent().toStdString();
    auto decl = sg::cpp::parse (src);
    if (! decl.ok()) { setDiags (decl.diags); return; }
    if (! applyIfOk) { setDiags (decl.diags); return; }
    if (src == appliedSource.toStdString() && pending == nullptr)
    {
        // same code: if the running module crashed, Apply restarts it with fresh state
        if (crashText().isNotEmpty() && applyIfOk)
        {
            bool ok = false;
            {
                const juce::ScopedLock sl (proc.patchLock);
                ok = sg::CppCodeNode::restart (proc.patch, nodeId, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
            }
            if (ok) { proc.requestCompile(); ++proc.patchVersion; cppStatus = "restarted"; }
        }
        setDiags (decl.diags); dirty = false; repaint(); return;
    }
    if (pending != nullptr && pending->source == src) return;            // already compiling this
    pending = std::make_shared<sg::cpp::Module> (src, decl);
    if (auto* a = sg::cpp::findStatic (pending->hash)) pending->setAbi (a);
    else if (auto& h = sg::cpp::buildHook()) h (pending);
    else { sg::cpp::Diag d; d.line = 1; d.message = "no C++ compiler available"; pending->setFailed ({ d }, d.message); }
    cppStatus = "compiling...";
    pollCppBuild();
    repaint();
}

juce::String CodeEditorPanel::crashText() const
{
    if (! cppNode || nodeId < 0) return {};
    const juce::ScopedTryLock sl (proc.patchLock);
    if (! sl.isLocked()) return lastCrash;
    if (auto* n = proc.patch.find (nodeId))
        if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get()))
            if (auto m = cn->getModule(); m && m->crashed())
                return lastCrash = juce::String (m->faultText());
    return lastCrash = {};
}

void CodeEditorPanel::paintOverChildren (juce::Graphics& g)
{
    const auto t = crashText();
    if (t.isEmpty() || editor == nullptr) return;
    auto r = editor->getBounds().removeFromBottom (58).reduced (16, 6).withTrimmedLeft (editor->textLeft());
    g.setColour (juce::Colour (0xff3a1414).withAlpha (0.96f)); g.fillRoundedRectangle (r.toFloat(), 6.0f);
    g.setColour (col::error); g.drawRoundedRectangle (r.toFloat(), 6.0f, 1.5f);
    r.reduce (12, 5);
    g.setFont (uiFont (13.0f, true));
    g.drawText ("This module " + t, r.removeFromTop (20), juce::Justification::centredLeft, true);
    g.setColour (col::text); g.setFont (uiFont (12.0f));
    g.drawText ("It was switched off, the host and the rest of the patch keep running. Fix the code, or press Apply (F5) to restart it as it is.",
                r, juce::Justification::centredLeft, true);
}

void CodeEditorPanel::pollCppBuild()
{
    if (pending == nullptr) return;
    const int st = pending->state.load();
    if (st == 3)
    {
        setDiags (pending->errors());
        cppStatus = {};
        pending = nullptr;
        return;
    }
    if (st != 2) return;
    auto m = pending; pending = nullptr;
    if (m->source == appliedSource.toStdString() && ! dirty) { setDiags (m->decl.diags); return; }   // the running one (opened while building)
    proc.pushUndo ("Apply C++ code");
    bool ok = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        ok = sg::CppCodeNode::replaceInPatch (proc.patch, nodeId, m, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
        if (auto* n = proc.patch.find (nodeId)) title = "C++  -  " + juce::String (n->node->spec.name);
    }
    if (ok) { proc.requestCompile(); ++proc.patchVersion; appliedSource = juce::String (m->source); benchSoon(); }
    dirty = doc.getAllContent() != appliedSource;
    cppStatus = m->buildSeconds > 0 ? "built in " + juce::String (m->buildSeconds, 1) + " s" : "from cache";
    setDiags (m->decl.diags);
}

// find the C++ class of a module by its registration and open it
bool CodeEditorPanel::openCpp (int id)
{
    std::string typeId; juce::String name;
    {
        const juce::ScopedLock sl (proc.patchLock);
        auto* n = proc.patch.find (id);
        if (! n) return false;
        typeId = n->type; name = n->node->spec.name;
    }
    nodeId = id; cppMode = true; cppNode = false;
    scriptDraft = false;
    draftOrigin.reset();
    moduleUiBtn.setVisible (true);
    const auto root = toolchain::findSourceRoot (toolchain::settings().getValue ("sourceDir", proc.sourceFolderForExport));
    juce::File regFile, defFile; int regLine = 0, defLine = 0; juce::String cls;
    if (root != juce::File())
    {
        // v37: every built-in module is native C++ - find its registration whatever helper registers it:
        // mk ("id", ...), mkF ("id", ...), x.id = "id", or a helper call such as bin (OpAdd {}, "id", "Name", ...)
        const juce::String q = "\"" + juce::String (typeId) + "\"";
        const juce::String direct[] = { "mk (" + q, "mkF (" + q, ".id = " + q };
        std::vector<std::pair<juce::File, juce::StringArray>> files;
        for (auto sub : { "Source/Core", "Source/Plugin" })
            for (auto& f : root.getChildFile (sub).findChildFiles (juce::File::findFiles, false, "*.cpp"))
            { juce::StringArray lines; lines.addLines (f.loadFileAsString()); files.push_back ({ f, lines }); }
        auto locate = [&] (std::function<bool (const juce::String&)> match)
        {
            for (auto& [f, lines] : files)
                for (int i = 0; i < lines.size(); ++i)
                    if (match (lines[i]))
                    {
                        regFile = f; regLine = i + 1;
                        for (int j = i; j < juce::jmin (lines.size(), i + 40); ++j)
                            if (lines[j].contains ("reg<")) { cls = lines[j].fromFirstOccurrenceOf ("reg<", false, false).upToFirstOccurrenceOf (">", false, false).trim(); break; }
                        return true;
                    }
            return false;
        };
        bool got = false;
        for (auto& d : direct) if (! got) got = locate ([&d] (const juce::String& l) { return l.contains (d); });
        if (! got)
            got = locate ([&q] (const juce::String& l)
            {
                // helper call: <name> (<first arg>, "id", "<display name>" ...
                const int at = l.indexOf (q);
                if (at < 0 || ! l.substring (at + q.length()).trimStart().startsWithChar (',')) return false;
                const auto before = l.substring (0, at);
                if (before.contains ("\"") || ! before.containsChar ('(')) return false;
                return l.substring (at + q.length()).trimStart().substring (1).trimStart().startsWithChar ('"');
            });
        if (got && cls.isEmpty() && regFile != juce::File())
        {
            // helper functor as the class to show: bin (OpAdd {}, "add", ...) -> OpAdd
            juce::StringArray lines; lines.addLines (regFile.loadFileAsString());
            const auto l = lines[regLine - 1];
            auto arg = l.fromFirstOccurrenceOf ("(", false, false).upToFirstOccurrenceOf (",", false, false).trim();
            arg = arg.upToFirstOccurrenceOf ("{", false, false).trim();
            if (arg.isNotEmpty() && arg.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_")) cls = arg;
        }
        if (cls.isNotEmpty())
            for (auto sub : { "Source/Core", "Source/Plugin" })
            {
                for (auto& f : root.getChildFile (sub).findChildFiles (juce::File::findFiles, false, "*.h;*.cpp"))
                {
                    juce::StringArray lines; lines.addLines (f.loadFileAsString());
                    for (int i = 0; i < lines.size(); ++i)
                    {
                        const auto t = lines[i].trimStart();
                        if ((t.startsWith ("struct " + cls) || t.startsWith ("class " + cls))
                            && ! t.endsWithChar (';') && ! juce::CharacterFunctions::isLetterOrDigit (t[(t.startsWith ("struct") ? 7 : 6) + cls.length()]))
                        { defFile = f; defLine = i + 1; break; }
                    }
                    if (defFile != juce::File()) break;
                }
                if (defFile != juce::File()) break;
            }
    }
    if (defFile == juce::File()) { defFile = regFile; defLine = regLine; }
    cppFile = defFile;
    cppTypeId = typeId; cppClass = cls; cppDefLine = defLine;
    testView.wave.clear(); testView.bench = nullptr;
    removeChildComponent (editor.get());
    auto keyFirst = editor->onKeyFirst; auto caret = editor->onCaretMoved;
    editor = std::make_unique<SmartCodeEditor> (doc, &cppTok);
    editor->allErrorsText = [this] { return problemsText (false); };
    editor->onKeyFirst = keyFirst; editor->onCaretMoved = caret; editor->onZoomText = [this] (float st) { zoomText (st); }; editor->hoverText = [this] (int pos) { return hoverAt (pos); };
    editor->setFont (monoFont (textSize() - 0.5f)); editor->setTabSize (4, true);
    editor->setColourScheme (darkCppScheme());
    editor->setColour (juce::CodeEditorComponent::backgroundColourId, col::bg);
    editor->setColour (juce::CodeEditorComponent::lineNumberBackgroundId, col::panel);
    editor->setColour (juce::CodeEditorComponent::lineNumberTextId, col::textDim);
    editor->setColour (juce::CodeEditorComponent::defaultTextColourId, col::text);
    editor->setColour (juce::CaretComponent::caretColourId, col::accent);
    addAndMakeVisible (*editor, 0);
    diags.clear(); problems.updateContent();
    if (cppFile.existsAsFile())
    {
        doc.replaceAllContent (cppFile.loadFileAsString());
        doc.clearUndoHistory();
        editor->flashLine = defLine;
        editor->scrollToLine (juce::jmax (0, defLine - 4));
        editor->moveCaretTo (juce::CodeDocument::Position (doc, defLine - 1, 0), false);
        title = "C++  -  " + name + "  (" + cls + ")";
        cppInfo = cppFile.getFullPathName() + ":" + juce::String (defLine) + (regFile != juce::File() ? "   |   registered in " + regFile.getFileName() + ":" + juce::String (regLine) : juce::String())
                + "\nSaving changes the Open Grid sources: they take effect in plugins you compile in the BUILD tab (or when Open Grid itself is rebuilt). "
                  "Open a Script draft to edit a script version of this module.";
    }
    else
    {
        doc.replaceAllContent ("// The C++ sources were not found.\n// Set the Open Grid source folder in the BUILD tab (PATHS > Sources), then open this again.\n"
                               "// You can still open a Script draft for this module.\n");
        title = "C++  -  " + name;
        cppInfo = "Sources not found";
    }
    appliedSource = doc.getAllContent();
    dirty = false;
    for (auto* c : { (juce::Component*) &applyBtn, (juce::Component*) &examplesBtn, (juce::Component*) &saveCodeBtn, (juce::Component*) &liveTg })
        c->setVisible (false);
    drawerOpen = true; drawerPage = 2;     // v50: the native C++ editor opens on the bench / analyzer
    for (auto* c : { (juce::Component*) &forkBtn, (juce::Component*) &saveBtn, (juce::Component*) &buildBtn, (juce::Component*) &revertBtn }) c->setVisible (true);
    saveBtn.setEnabled (cppFile.existsAsFile());
    resized(); repaint();
    editor->grabKeyboardFocus();
    return true;
}

void CodeEditorPanel::saveCpp()
{
    if (! cppMode || ! cppFile.existsAsFile()) return;
    const auto backup = cppFile.withFileExtension (cppFile.getFileExtension() + ".orig");
    if (! backup.existsAsFile()) cppFile.copyFileTo (backup);
    const bool ok = cppFile.replaceWithText (doc.getAllContent());
    appliedSource = doc.getAllContent();
    dirty = false;
    helpLine.setText (ok ? "Saved " + cppFile.getFileName() + " (original kept as " + backup.getFileName() + "). Compile a plugin in the BUILD tab to use it."
                         : "Could not write " + cppFile.getFullPathName(), juce::dontSendNotification);
    repaint();
}

int CodeEditorPanel::forkToCode (int id, const std::string& editedSource)
{
    const juce::ScopedLock sl (proc.patchLock);
    auto* pn = proc.patch.find (id);
    if (pn == nullptr || pn->node == nullptr) return -1;
    proc.pushUndo ("fork to code");
    const auto src = ScriptNode::templateFor (*pn->node);
    const float x = pn->x, y = pn->y; const bool global = pn->global;
    const int parentLevel = pn->parent;
    auto* nn = proc.patch.add ("script", x, y);
    if (nn == nullptr) return -1;
    nn->parent = parentLevel;           // stays inside the same Macro
    const int newId = nn->id;
    auto pr = ScriptNode::replaceInPatch (proc.patch, newId, src, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
    if (pr == nullptr || ! pr->ok()) { proc.patch.remove (newId); return -1; }
    pn = proc.patch.find (id); nn = proc.patch.find (newId);
    // same order of ports and parameters: copy by index
    for (int i = 0; i < juce::jmin (pn->node->numParams(), nn->node->numParams()); ++i) nn->node->setParam (i, pn->node->p (i));
    nn->node->snapSmoothing();
    nn->global = global;
    for (auto& c : proc.patch.cables) { if (c.srcNode == id) c.srcNode = newId; if (c.dstNode == id) c.dstNode = newId; }
    nn->label = pn->label;
    // v40: everything connected moves with it - macro / MIDI learn links, locks, shown mod inputs and the PANEL /
    // product UI controls bound to the module (same parameter order, so indices stay valid)
    for (auto& m : proc.patch.macroMaps) if (m.node == id) m.node = newId;
    for (auto& m : proc.patch.ccMaps) if (m.node == id) m.node = newId;
    nn->lockedParams = pn->lockedParams; nn->shownIns = pn->shownIns; nn->expanded = pn->expanded; nn->userW = pn->userW; nn->userH = pn->userH;
    if (! proc.patch.panelData.empty())
        if (auto panelXml = juce::parseXML (juce::String (proc.patch.panelData)))
        {
            const juce::String from (id), to (newId);
            std::function<void (juce::XmlElement&)> fix = [&] (juce::XmlElement& e)
            {
                for (auto* k : { "b0n", "b1n" }) if (e.hasAttribute (k) && e.getStringAttribute (k) == from) e.setAttribute (k, newId);
                if (e.hasAttribute ("observedModules"))
                {
                    auto ids = juce::StringArray::fromTokens (e.getStringAttribute ("observedModules"), ",", {});
                    for (auto& s : ids) if (s == from) s = to;
                    e.setAttribute ("observedModules", ids.joinIntoString (","));
                }
                for (auto* c : e.getChildIterator()) fix (*c);
            };
            fix (*panelXml);
            proc.patch.panelData = panelXml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()).toStdString();
        }
    proc.patch.remove (id);
    if (editedSource != src)
        ScriptNode::replaceInPatch (proc.patch, newId, editedSource, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
    proc.requestCompile(); ++proc.patchVersion;
    return newId;
}

//------------------------------------------------------------------------------
void CodeEditorPanel::edited()
{
    if (cppMode) { dirty = doc.getAllContent() != appliedSource; updateCompletion (false); updateHelpLine(); repaint(); return; }
    dirty = true;
    idleTicks = 0;                 // compile ~350 ms after typing stops
    if (cppNode) lintTicks = 0;    // C++: live lint ~150 ms after each keystroke (the compiler runs after 0.8 s)
    updateCompletion (false);
    repaint();
}

void CodeEditorPanel::compileNow (bool applyIfOk)
{
    if (cppMode) return;
    if (cppNode) { compileCppModule (applyIfOk); return; }
    const auto src = doc.getAllContent().toStdString();
    auto pr = script::compile (src);
    diags = pr->diags;
    for (auto& d : diags) d.message = sg::assist::explainScript (d.message);
    lastOk = pr->ok();
    // runtime check: run the code offline with test signals and report, by line, what the real-time engine would
    // silently repair (division by zero, sqrt / log of negatives, values running away to Inf / NaN, endless loops)
    runtimeIssues = 0;
    if (lastOk)
        for (auto& is : script::checkRuntime (*pr, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0, 4800).issues)
        {
            script::Diagnostic d; d.line = juce::jmax (1, is.line); d.col = 1; d.error = false; d.message = "at runtime: " + is.message;
            diags.push_back (d); ++runtimeIssues;
        }
    scriptTok.declared.clear();
    for (auto& d : pr->ins) scriptTok.declared.insert (juce::String (d.name));
    for (auto& d : pr->outs) scriptTok.declared.insert (juce::String (d.name));
    for (auto& d : pr->params) scriptTok.declared.insert (juce::String (d.name));
    for (auto& v : pr->vars) scriptTok.declared.insert (juce::String (v));
    for (auto& b : pr->bufs) scriptTok.declared.insert (juce::String (b.name));
    showDiags();
    if (applyIfOk && lastOk && scriptDraft)
    {
        int id = -1;
        {
            const juce::ScopedLock sl (proc.patchLock);
            const auto origin = draftOrigin.lock();
            const auto* current = proc.patch.find (nodeId);
            if (origin != nullptr && current != nullptr && current->node == origin)
                id = forkToCode (nodeId, src);
        }
        if (id > 0)
        {
            openScript (id);
            if (onScriptForked) onScriptForked (id);
            return;
        }
        if (onStatus) onStatus ("Could not replace the original module with this script.");
    }
    if (applyIfOk && lastOk && ! scriptDraft && src != appliedSource.toStdString())
    {
        proc.pushUndo ("Apply script");
        {
            const juce::ScopedLock sl (proc.patchLock);
            ScriptNode::replaceInPatch (proc.patch, nodeId, src, (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0));
            if (auto* n = proc.patch.find (nodeId)) title = "Code  -  " + juce::String (n->node->spec.name);
        }
        proc.requestCompile(); ++proc.patchVersion;
        appliedSource = juce::String (src);
        dirty = false;
        benchSoon();
    }
    repaint();
}

void CodeEditorPanel::timerCallback()
{
    if (repairPending && repairPending->state.load() >= 2) finishRepair();
    if (historyRestoreVersion != proc.getHistoryRestoreVersion())
    {
        historyRestoreVersion = proc.getHistoryRestoreVersion();
        idleTicks = -1;
        pending.reset();
    }
    if (isVisible() && (pending != nullptr || idleTicks >= 0)) repaint (statusArea);
    if (cppNode && pending != nullptr) { pollCppBuild(); if ((++nativePoll % 4) == 0) repaint (0, 0, getWidth(), 50); }
    if (cppNode && isVisible() && (nativePoll++ % 5) == 0)
    {
        const auto before = lastCrash;
        if (crashText() != before) repaint();
    }
    if (isVisible() && ! cppMode && (++nativePoll % 8) == 0)
    {
        repaint (0, 0, getWidth(), 40);
        if (drawerOpen && drawerPage == 1)
        {
            juce::String out = pending != nullptr ? "Building native C++..." : dirty ? "Edited - awaiting apply" : lastOk ? "Code diagnostics: no errors" : "Compilation diagnostics: errors";
            if (cppStatus.isNotEmpty()) out << "\n" << cppStatus;
            out << "\n" << problemsText (false);
            if (outputView.getText() != out) outputView.setText (out, false);
        }
    }   // native build status
    if (lintTicks >= 0 && ++lintTicks >= 3) { lintTicks = -1; if (cppNode) refreshCppDiags(); }
    if (idleTicks >= 0 && ++idleTicks >= (cppNode ? 16 : 7))     // C++: compile ~0.8 s after typing stops
    {
        idleTicks = -1;
        compileNow (! scriptDraft && liveTg.getToggleState());
    }
    // node deleted under us
    if (nodeId >= 0 && isVisible())
    {
        const juce::ScopedTryLock sl (proc.patchLock);
        if (sl.isLocked() && proc.patch.find (nodeId) == nullptr) { nodeId = -1; if (onClose) onClose(); }
    }
}

//------------------------------------------------------------------------------
juce::String CodeEditorPanel::wordBeforeCaret (int& startPos) const
{
    const auto caret = editor->getCaretPos();
    const auto line = caret.getLineText();
    int i = caret.getIndexInLine();
    const int end = i;
    while (i > 0 && (juce::CharacterFunctions::isLetterOrDigit (line[i - 1]) || line[i - 1] == '_' || line[i - 1] == '@')) --i;
    startPos = caret.getPosition() - (end - i);
    return line.substring (i, end);
}

void CodeEditorPanel::updateCompletion (bool force)
{
    completion.items.clear(); completion.help.clear(); completion.inserts.clear(); completion.kinds.clear();
    if (cppNode || cppMode)
    {
        // C++ completion for in. out. p. ctx. v. std:: and other symbols in scope
        const auto src = doc.getAllContent().toStdString();
        const int caretOff = editor->getCaretPos().getPosition();
        // juce positions count characters, the std::string counts UTF-8 bytes: measure the text before the caret
        const auto before = doc.getTextBetween (juce::CodeDocument::Position (doc, 0), juce::CodeDocument::Position (doc, caretOff)).toStdString();
        auto c = sg::assist::completeCpp (src, (int) before.size(), force, cppMode);
        if (c.items.empty()) { completion.setVisible (false); return; }
        for (auto& it : c.items)
        {
            if (completion.items.size() >= 60) break;
            completion.items.add (juce::String (it.label)); completion.help.add (juce::String (it.detail));
            completion.inserts.add (juce::String (it.insert)); completion.kinds.add ((int) it.kind);
        }
        compStart = caretOff - juce::String (c.prefix).length();
    }
    else
    {
    int start = 0;
    const auto w = wordBeforeCaret (start);
    if (w.length() < (force ? 0 : 2)) { completion.setVisible (false); return; }
    auto add = [&] (const juce::String& s, const juce::String& h)
    {
        if (sg::assist::matchScore (w.toStdString(), s.toStdString()) < 10000 && s != w && ! completion.items.contains (s))
        { completion.items.add (s); completion.help.add (h); completion.inserts.add (s); completion.kinds.add (-1); }
    };
    for (auto& d : scriptTok.declared) add (d, "declared");
    for (auto& f : script::builtinFuncs()) add (juce::String (f.name) + "(", f.help);
    for (auto& f : script::drawFuncs()) add (f.args == 0 ? juce::String (f.name) : juce::String (f.name) + "(", juce::String ("@draw: ") + f.help);
    for (auto& v : script::builtinVars()) add (v.name, v.help);
    for (auto& k : script::keywords()) add (juce::String (k), "keyword");
    if (completion.items.isEmpty()) { completion.setVisible (false); return; }
    std::vector<int> order ((size_t) completion.items.size());
    std::iota (order.begin(), order.end(), 0);
    const auto prefix = w.toStdString();
    std::stable_sort (order.begin(), order.end(), [&] (int a, int b)
    {
        return sg::assist::matchScore (prefix, completion.items[a].toStdString())
             < sg::assist::matchScore (prefix, completion.items[b].toStdString());
    });
    juce::StringArray rankedItems, rankedHelp, rankedInserts;
    juce::Array<int> rankedKinds;
    for (size_t idx = 0; idx < order.size() && idx < 60; ++idx)
    {
        const int row = order[idx];
        rankedItems.add (completion.items[row]); rankedHelp.add (completion.help[row]);
        rankedInserts.add (completion.inserts[row]); rankedKinds.add (completion.kinds[row]);
    }
    completion.items = std::move (rankedItems); completion.help = std::move (rankedHelp);
    completion.inserts = std::move (rankedInserts); completion.kinds = std::move (rankedKinds);
    compStart = start;
    }
    completion.list.updateContent();
    completion.list.selectRow (0);
    const auto cb = editor->getCharacterBounds (editor->getCaretPos());
    const int h = juce::jmin (10, completion.items.size()) * 20 + 26;
    const int cw = (cppNode || cppMode) ? 520 : 340;
    auto pos = editor->getBounds().getTopLeft() + cb.getBottomLeft();
    completion.setBounds (juce::jlimit (8, juce::jmax (8, getWidth() - cw - 8), pos.x),
                          juce::jlimit (34, juce::jmax (34, getHeight() - h - 8), pos.y + 2), cw, h);
    completion.setVisible (true);
    completion.toFront (false);
}

void CodeEditorPanel::acceptCompletion()
{
    const int r = completion.list.getSelectedRow();
    if (r < 0 || r >= completion.items.size()) { completion.setVisible (false); return; }
    const auto caret = editor->getCaretPos();
    juce::CodeDocument::Position a (doc, compStart);
    doc.replaceSection (a.getPosition(), caret.getPosition(), r < completion.inserts.size() && completion.inserts[r].isNotEmpty() ? completion.inserts[r] : completion.items[r]);
    completion.setVisible (false);
    editor->grabKeyboardFocus();
    updateHelpLine();
}

juce::String CodeEditorPanel::hoverAt (int pos)
{
    if (cppNode || cppMode)
    {
        const auto before = doc.getTextBetween (juce::CodeDocument::Position (doc, 0), juce::CodeDocument::Position (doc, pos)).toStdString();
        return juce::String (sg::assist::hoverCpp (doc.getAllContent().toStdString(), (int) before.size()));
    }
    // Spectra Script: built-ins and declared names
    const juce::CodeDocument::Position p (doc, pos);
    const auto line = p.getLineText();
    int a = p.getIndexInLine(), b = a;
    auto idc = [] (juce::juce_wchar c) { return juce::CharacterFunctions::isLetterOrDigit (c) || c == '_'; };
    while (a > 0 && idc (line[a - 1])) --a;
    while (b < line.length() && idc (line[b])) ++b;
    const auto w = line.substring (a, b);
    if (w.isEmpty()) return {};
    for (auto& f : script::builtinFuncs()) if (w == f.name) return juce::String (f.help);
    for (auto& f : script::drawFuncs()) if (w == f.name) return juce::String ("@draw: ") + f.help;
    for (auto& v : script::builtinVars()) if (w == v.name) return w + " - built-in: " + juce::String (v.help);
    auto pr = script::compile (doc.getAllContent().toStdString());
    for (auto& d : pr->ins) if (w == juce::String (d.name)) return w + " - input port (line " + juce::String (d.line) + ")";
    for (auto& d : pr->outs) if (w == juce::String (d.name)) return w + " - output port (line " + juce::String (d.line) + ")";
    for (auto& d : pr->params)
        if (w == juce::String (d.name))
            return w + " - knob " + juce::String (d.minV) + " .. " + juce::String (d.maxV) + " (default " + juce::String (d.defV) + ")" + (d.unit.empty() ? "" : " " + juce::String (d.unit));
    for (auto& v : pr->vars) if (w == juce::String (v)) return w + " - variable (keeps its value between samples)";
    for (auto& bf : pr->bufs) if (w == juce::String (bf.name)) return w + " - buffer of " + juce::String (bf.size) + " samples";
    return {};
}

void CodeEditorPanel::updateHelpLine()
{
    if (cppMode || cppNode)
    {
        const auto caret = editor->getCaretPos();
        const auto before = doc.getTextBetween (juce::CodeDocument::Position (doc, 0), caret).toStdString();
        juce::String text = juce::String (sg::assist::helpCpp (doc.getAllContent().toStdString(), (int) before.size()));
        if (cppMode && text.isEmpty()) text = cppInfo.upToFirstOccurrenceOf ("\n", false, false);
        for (auto& d : diags)
            if (d.line == caret.getLineNumber() + 1) { text = juce::String (d.error ? "error (line " : "warning (line ") + juce::String (d.line) + "): " + juce::String (d.message); break; }
        if (text.isEmpty()) text = "Ctrl+Space completion  |  type in. out. p. ctx. v. std:: for members  |  hover a name for help  |  " + juce::String (sg::cpp::apiHelp()).upToFirstOccurrenceOf ("|", false, false).trim();
        helpLine.setText (text, juce::dontSendNotification);
        return;
    }
    // signature help: innermost unclosed '(' on this line, else the word at the caret
    const auto caret = editor->getCaretPos();
    const auto line = caret.getLineText().substring (0, caret.getIndexInLine());
    int depth = 0; juce::String fn;
    for (int i = line.length() - 1; i >= 0; --i)
    {
        if (line[i] == ')') ++depth;
        else if (line[i] == '(')
        {
            if (depth == 0)
            {
                int j = i; while (j > 0 && (juce::CharacterFunctions::isLetterOrDigit (line[j - 1]) || line[j - 1] == '_')) --j;
                fn = line.substring (j, i);
                break;
            }
            --depth;
        }
    }
    int s = 0;
    juce::String word = fn.isNotEmpty() ? fn : wordBeforeCaret (s);
    juce::String text;
    for (auto& f : script::builtinFuncs()) if (word == f.name) text = juce::String (f.help);
    for (auto& f : script::drawFuncs()) if (word == f.name) text = juce::String ("@draw: ") + f.help;
    for (auto& v : script::builtinVars()) if (word == v.name) text = word + " - " + juce::String (v.help);
    if (text.isEmpty())
    {
        for (auto& d : diags)
            if (d.line == caret.getLineNumber() + 1) { text = juce::String (d.error ? "error (line " : "warning (line ") + juce::String (d.line) + "): " + juce::String (d.message); break; }
    }
    if (text.isEmpty()) text = "Ctrl+Space autocomplete  |  F5 apply  |  sections @init @block @sample  |  built-ins: pitch freq gate vel pressure slide bend beat srate";
    helpLine.setText (text, juce::dontSendNotification);
}

//------------------------------------------------------------------------------
int CodeEditorPanel::getNumRows() { return (int) diags.size(); }

void CodeEditorPanel::paintListBoxItem (int r, juce::Graphics& g, int w, int h, bool sel)
{
    if (r < 0 || r >= (int) diags.size()) return;
    const auto& d = diags[(size_t) r];
    if (sel) g.fillAll (col::accent.withAlpha (0.18f));
    g.setColour (d.error ? col::error : col::warn);
    g.fillEllipse (8.0f, (float) h * 0.5f - 4.0f, 8.0f, 8.0f);
    g.setFont (monoFont (12.0f));
    g.setColour (col::textDim); g.drawText ("line " + juce::String (d.line) + ":" + juce::String (d.col), 24, 0, 90, h, juce::Justification::centredLeft);
    g.setColour (col::text); g.drawText (juce::String (d.message), 116, 0, w - 120, h, juce::Justification::centredLeft, true);
}

juce::String CodeEditorPanel::problemsText (bool selectedOnly) const
{
    juce::StringArray lines;
    for (int r = 0; r < (int) diags.size(); ++r)
    {
        if (selectedOnly && ! problems.isRowSelected (r)) continue;
        const auto& d = diags[(size_t) r];
        lines.add ("line " + juce::String (d.line) + ":" + juce::String (d.col) + "  " + (d.error ? "error" : "warning") + "  " + juce::String (d.message));
    }
    return lines.joinIntoString ("\n");
}

void CodeEditorPanel::selectProblemCode (int r)
{
    if (r < 0 || r >= (int) diags.size()) return;
    const auto& d = diags[(size_t) r];
    const int line = juce::jlimit (0, juce::jmax (0, doc.getNumLines() - 1), d.line - 1);
    const auto text = doc.getLine (line);
    // from the reported column (or the first non-blank) to the end of the line's code
    int a = juce::jmax (0, d.col - 1);
    if (a == 0) while (a < text.length() && juce::CharacterFunctions::isWhitespace (text[a])) ++a;
    const int b = juce::jmax (a + 1, text.trimEnd().length());
    editor->selectRegion (juce::CodeDocument::Position (doc, line, a), juce::CodeDocument::Position (doc, line, b));
    editor->scrollToKeepCaretOnScreen();
    editor->grabKeyboardFocus();
    updateHelpLine();
}

void CodeEditorPanel::listBoxItemDoubleClicked (int r, const juce::MouseEvent&) { selectProblemCode (r); }

void CodeEditorPanel::listBoxItemClicked (int r, const juce::MouseEvent& e)
{
    if (r < 0 || r >= (int) diags.size()) return;
    if (e.mods.isPopupMenu())
    {
        if (! problems.isRowSelected (r)) problems.selectRow (r);
        juce::PopupMenu m;
        m.addItem (1, "Copy" + juce::String (problems.getNumSelectedRows() > 1 ? " (" + juce::String (problems.getNumSelectedRows()) + " problems)" : "") + "\tCtrl+C");
        m.addItem (2, "Copy all problems");
        m.addItem (3, "Select all\tCtrl+A");
        m.addSeparator();
        m.addItem (4, "Select the code in the editor\t(double-click)");
        juce::Component::SafePointer<CodeEditorPanel> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, r] (int c)
        {
            if (! safe) return;
            if (c == 1) juce::SystemClipboard::copyTextToClipboard (safe->problemsText (true));
            if (c == 2) juce::SystemClipboard::copyTextToClipboard (safe->problemsText (false));
            if (c == 3) { juce::SparseSet<int> all; all.addRange ({ 0, (int) safe->diags.size() }); safe->problems.setSelectedRows (all); }
            if (c == 4) safe->selectProblemCode (r);
            if ((c == 1 || c == 2) && safe->onStatus) safe->onStatus ("Problems copied to the clipboard");
        });
        return;
    }
    if (e.mods.isShiftDown() || e.mods.isCommandDown()) return;          // extending the selection: stay in the list
    const auto& d = diags[(size_t) r];
    editor->moveCaretTo (juce::CodeDocument::Position (doc, juce::jmax (0, d.line - 1), juce::jmax (0, d.col - 1)), false);
    editor->scrollToKeepCaretOnScreen();
    editor->grabKeyboardFocus();
    updateHelpLine();
}

void CodeEditorPanel::showExamples()
{
    juce::PopupMenu m, ex;
    const bool cpp = cppNode;
    m.addItem (1, "Save to My Code...\tCtrl+Shift+S");
    m.addItem (2, "Export to a file...");
    m.addItem (3, "Open a code file...");
    m.addItem (4, "Show the My Code folder");
    m.addItem (5, "My Code Browser...");
    m.addSeparator();
    const auto files = codelib::list();
    if (cpp)
    {
        const auto& exs = sg::cpp::examples();
        for (int i = 0; i < (int) exs.size(); ++i) ex.addItem (100 + i, exs[(size_t) i].name);
    }
    else
    {
        const int n = (int) (sizeof (kExamples) / sizeof (kExamples[0]));
        for (int i = 0; i < n; ++i) ex.addItem (100 + i, kExamples[i][0]);
    }
    m.addSubMenu ("Examples", ex);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (examplesBtn), [this, cpp, files, safe = juce::Component::SafePointer<CodeEditorPanel> (this)] (int r)
    {
        if (! safe || r <= 0) return;
        if (r == 1) { saveToLibrary(); return; }
        if (r == 4) { auto d = codelib::folder(); d.createDirectory(); d.revealToUser(); return; }
        if (r == 5)
        {
            UserLibraryList::show ("My Code", *this, codelib::list(), [safe, cpp](const auto& file)
            {
                if (safe == nullptr) return;
                if (codelib::isCppFile (file) == cpp) safe->loadCodeFile (file);
                else file.revealToUser();
            }, {}, [](const auto& file) { return file.getFileName() + "  /  " + codelib::categoryOf (file); });
            return;
        }
        if (r == 2)
        {
            auto start = codelib::folder().getChildFile (juce::File::createLegalFileName (codelib::declaredName (doc.getAllContent(), cpp).isEmpty() ? juce::String ("My Code")
                                                         : codelib::declaredName (doc.getAllContent(), cpp)) + (cpp ? ".cpp" : ".sgscript"));
            codelib::folder().createDirectory();
            chooser = std::make_unique<juce::FileChooser> ("Export code", start, cpp ? "*.cpp" : "*.sgscript;*.txt");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this, safe] (const juce::FileChooser& fc)
            {
                if (! safe) return;
                const auto f = fc.getResult();
                if (f == juce::File()) return;
                const bool ok = f.replaceWithText (doc.getAllContent(), false, false, nullptr);
                if (onStatus) onStatus (ok ? "Exported code to " + f.getFullPathName() : "Could not write " + f.getFullPathName());
            });
            return;
        }
        if (r == 3)
        {
            codelib::folder().createDirectory();
            chooser = std::make_unique<juce::FileChooser> ("Open code", codelib::folder(), cpp ? "*.cpp;*.cc;*.cxx;*.txt" : "*.sgscript;*.sgs;*.txt");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, safe] (const juce::FileChooser& fc)
            {
                if (safe && fc.getResult().existsAsFile()) loadCodeFile (fc.getResult());
            });
            return;
        }
        if (r >= 1000)
        {
            const int index = (r - 1000) / 2;
            if (index >= files.size()) return;
            loadCodeFile (files[index]);
            return;
        }
        if (r >= 100 && r < 1000)
        {
            if (cpp) doc.replaceAllContent (juce::String (sg::cpp::examples()[(size_t) r - 100].source));
            else
            {
                const char* src = kExamples[r - 100][1];
                doc.replaceAllContent (src ? juce::String (src) : juce::String (script::defaultSource()));
            }
            compileNow (! scriptDraft && liveTg.getToggleState());
        }
    });
}

void CodeEditorPanel::loadCodeFile (const juce::File& f)
{
    const auto text = f.loadFileAsString();
    if (text.isEmpty()) return;
    doc.replaceAllContent (text);
    compileNow (! scriptDraft && liveTg.getToggleState());
    if (onStatus) onStatus ("Loaded " + f.getFileName() + (scriptDraft ? " - press Use Script to replace the module" : liveTg.getToggleState() ? "" : " - press Apply (F5)"));
}

void CodeEditorPanel::saveToLibrary()
{
    if (cppMode) return;
    const bool cpp = cppNode;
    const auto src = doc.getAllContent();
    auto nm = codelib::declaredName (src, cpp);
    if (nm.isEmpty()) nm = title.fromFirstOccurrenceOf ("-  ", false, false).trim();
    // v16.13: choose the browser category - a built-in one (the code shows up among those modules), one of yours, or a new one
    juce::StringArray cats { "My Code" };
    for (int c = 0; c < (int) sg::Category::NumCategories; ++c) if ((sg::Category) c != sg::Category::Plugin) cats.add (sg::categoryName ((sg::Category) c));
    for (auto& u : codelib::userCategories()) cats.addIfNotAlreadyThere (u);
    auto pre = codelib::declaredCategory (src, cpp);
    if (pre.isEmpty() && lastSavedCategory.isNotEmpty()) pre = lastSavedCategory;
    if (pre.isNotEmpty()) cats.addIfNotAlreadyThere (pre);
    auto* aw = new juce::AlertWindow ("Save to My Code",
                                      juce::String ("Saved as a ") + (cpp ? ".cpp" : ".sgscript") + " text file in Documents/Spectra Grid/Code/<category>.\n"
                                      "It appears in that category in the module browser and in the add menu (double-click the grid).",
                                      juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("name", nm, "Name:");
    aw->addComboBox ("cat", cats, "Category:");
    if (auto* cb = aw->getComboBoxComponent ("cat")) cb->setSelectedItemIndex (juce::jmax (0, cats.indexOf (pre.isNotEmpty() ? pre : juce::String ("My Code"))), juce::dontSendNotification);
    aw->addTextEditor ("newcat", "", "or a new category:");
    aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<CodeEditorPanel> safe (this);
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw, cpp] (int res)
    {
        if (safe == nullptr || res != 1) return;
        const auto name = aw->getTextEditorContents ("name").trim();
        auto cat = aw->getTextEditorContents ("newcat").trim();
        if (cat.isEmpty()) if (auto* cb = aw->getComboBoxComponent ("cat")) cat = cb->getText();
        safe->saveCodeAs (name, cat);
    }), true);
}

juce::File CodeEditorPanel::saveCodeAs (const juce::String& name, const juce::String& category)
{
    const auto f = codelib::save (name, doc.getAllContent(), cppNode, category);
    lastSavedCategory = category;
    ++proc.patchVersion;            // the browsers refresh
    if (onStatus) onStatus (f.existsAsFile() ? "Saved '" + f.getFileName() + "' to " + codelib::categoryOf (f) + " (module browser and add menu)" : juce::String ("Could not save the code"));
    repaint();
    return f;
}

//------------------------------------------------------------------------------
// Test bench: offline render of the current code with a test signal
void CodeEditorPanel::runTest()
{
    // v50: the same module the bench uses - Script, C++ Code module or (native C++ editor) the built-in module
    juce::String problem;
    auto make = makeFactory (problem);
    std::unique_ptr<Node> node = make ? make() : nullptr;
    if (node == nullptr) { testView.bench = nullptr; testView.stats = problem.isNotEmpty() ? problem : juce::String ("Nothing to test."); testView.wave.clear(); testView.repaint(); return; }
    auto* sn = node.get();
    const float sr = 48000.0f;
    sn->prepare (sr);
    sn->snapSmoothing();
    const int N = 8192, B = 64;
    const int nIn = (int) sn->spec.ins.size(), nOut = juce::jmax (1, (int) sn->spec.outs.size());
    std::vector<float> inBuf ((size_t) juce::jmax (1, nIn) * 2 * B), outBuf ((size_t) nOut * 2 * B);
    std::vector<const float*> inPtr ((size_t) juce::jmax (1, nIn) * 2);
    std::vector<float*> outPtr ((size_t) nOut * 2);
    for (size_t i = 0; i < inPtr.size(); ++i) inPtr[i] = inBuf.data() + i * B;
    for (size_t i = 0; i < outPtr.size(); ++i) outPtr[i] = outBuf.data() + i * B;
    VoiceInfo vi; vi.active = vi.gate = true; vi.note = 48; vi.pitchStart = vi.pitchEnd = 48.0f; vi.velocity = 0.8f; vi.age = 1;
    GlobalInfo gi; gi.sampleRate = sr; gi.bpm = 120.0; gi.playing = true;
    sn->noteOn (0, vi);
    const int srcType = testSrc.getSelectedId() - 1;
    std::vector<float> wave ((size_t) N);
    double phase = 0;
    juce::Random rnd (1234);
    int nans = 0;
    const auto t0 = juce::Time::getHighResolutionTicks();
    for (int pos = 0; pos < N; pos += B)
    {
        gi.ppq = (double) pos / sr * 2.0;
        vi.gate = pos < N * 7 / 10;
        for (int i = 0; i < B; ++i)
        {
            const int t = pos + i;
            float x = 0.0f;
            switch (srcType)
            {
                case 0: x = 0.5f * (float) (2.0 * (phase - std::floor (phase)) - 1.0); phase += 130.81 / sr; break;
                case 1: x = 0.5f * (float) std::sin (phase * juce::MathConstants<double>::twoPi); phase += 220.0 / sr; break;
                case 2: x = 0.5f * (float) (2.0 * (phase - std::floor (phase)) - 1.0); phase += 110.0 / sr; break;
                case 3: x = rnd.nextFloat() * 0.6f - 0.3f; break;
                case 4: x = t == 0 ? 1.0f : 0.0f; break;
                case 5: { const double f = 20.0 * std::pow (1000.0, (double) t / N); phase += f / sr; x = 0.5f * (float) std::sin (phase * juce::MathConstants<double>::twoPi); break; }
                default: break;
            }
            for (int p = 0; p < nIn; ++p)
            {
                const auto& ps = sn->spec.ins[(size_t) p];
                float v = 0.0f;
                if (ps.def == DefSrc::NotePitch) v = 48.0f;
                else if (ps.def == DefSrc::NoteGate) v = vi.gate ? 1.0f : 0.0f;
                else if (ps.type == SigType::Audio) v = x;
                else if (ps.autoMod) v = 0.0f;
                else if (ps.param >= 0) v = sn->p (ps.param);      // unconnected knob-linked input = the knob (as in the engine)
                else v = ps.defValue;
                inBuf[((size_t) p * 2) * B + (size_t) i] = v; inBuf[((size_t) p * 2 + 1) * B + (size_t) i] = v;
            }
        }
        Ctx c; c.n = B; c.sr = sr; c.voice = 0; c.vi = &vi; c.gi = &gi; c.perVoice = true;
        sn->beginBlock (gi);
        sn->process (c, inPtr.data(), outPtr.data());
        for (int i = 0; i < B; ++i) { const float v = outBuf[(size_t) i]; if (! std::isfinite (v)) ++nans; wave[(size_t) (pos + i)] = v; }
    }
    const double secs = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
    // spectrum of the middle part
    std::vector<std::complex<float>> f (4096);
    for (int i = 0; i < 4096; ++i) f[(size_t) i] = { wave[(size_t) (2048 + i)] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / 4095.0f)), 0.0f };
    FFT::get (4096).perform (f.data(), false);
    testView.spec.assign (2048, -120.0f);
    for (int k = 1; k < 2048; ++k) testView.spec[(size_t) k] = juce::Decibels::gainToDecibels (std::abs (f[(size_t) k]) / 1024.0f, -120.0f);
    float pk = 0; double rms = 0, dc = 0;
    for (float v : wave) { pk = std::max (pk, std::abs (v)); rms += (double) v * v; dc += v; }
    rms = std::sqrt (rms / N); dc /= N;
    const double nsPerSample = secs * 1.0e9 / N;
    testView.wave = std::move (wave);
    testView.stats = "peak " + juce::String (juce::Decibels::gainToDecibels (pk, -120.0f), 1) + " dB   rms " + juce::String (juce::Decibels::gainToDecibels ((float) rms, -120.0f), 1)
                   + " dB   dc " + juce::String (dc, 4) + "\n"
                   + "cost " + juce::String (nsPerSample, 0) + " ns / sample (stereo) = " + juce::String (nsPerSample * sr / 1.0e7, 2) + " % CPU per voice\n"
                   + (nans > 0 ? "WARNING: " + juce::String (nans) + " NaN / Inf samples" : juce::String ("no NaN / Inf"))
                   + (pk > 1.0f ? "   |  clipping above 0 dBFS" : "")
                   + (dynamic_cast<ScriptNode*> (sn) != nullptr && dynamic_cast<ScriptNode*> (sn)->runtimeTrouble() ? "\nScript protection active - check loop cost and per-voice buffer memory" : "")
                   + (cppMode ? "\n(the built-in module as compiled now - saved source changes apply after a rebuild)" : "");
    testView.repaint();
}

//------------------------------------------------------------------------------
// v45: DSP bench - automatic quality tests of the code (Script or C++), see SGBench.h
void CodeEditorPanel::benchSoon()
{
    if (testView.bench == nullptr) return;                // only while the report is on screen
    const int serial = ++benchSerial;
    juce::Component::SafePointer<CodeEditorPanel> safe (this);
    juce::Timer::callAfterDelay (450, [safe, serial] { if (safe != nullptr && safe->benchSerial == serial && safe->testView.bench != nullptr) safe->runBench (true); });
}

sg::bench::Factory CodeEditorPanel::makeFactory (juce::String& problem, const juce::String* candidate, std::shared_ptr<sg::cpp::Module> candidateModule)
{
    // the live module's knob values, by name
    std::vector<std::pair<std::string, float>> knobs;
    std::shared_ptr<sg::cpp::Module> liveMod;
    bool nativePolyadaa = false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* live = proc.patch.find (nodeId))
        {
            for (int i = 0; i < live->node->numParams(); ++i) knobs.push_back ({ live->node->spec.params[(size_t) i].name, live->node->p (i) });
            nativePolyadaa = scriptDraft && live->node->spec.id == "polyadaa";
            if (auto* cn = dynamic_cast<sg::CppCodeNode*> (live->node.get())) liveMod = cn->getModule();
        }
    }
    auto copyKnobs = [knobs] (Node& n)
    {
        for (auto& [name, v] : knobs)
            for (int k = 0; k < n.numParams(); ++k) if (n.spec.params[(size_t) k].name == name) n.setParam (k, v);
    };
    sg::bench::Factory make;
    if (cppMode)
    {
        // native C++ editor: the built-in module (as compiled into this Open Grid) with the live knob values
        const std::string typeId = cppTypeId;
        if (typeId.empty() || Registry::get().find (typeId) == nullptr) problem = "This module cannot be instantiated on its own.";
        else make = [typeId, copyKnobs]
        {
            auto node = Registry::get().create (typeId);
            if (node != nullptr) copyKnobs (*node);
            return node;
        };
    }
    else if (nativePolyadaa)
        make = [copyKnobs]
        {
            auto node = Registry::get().create ("polyadaa");
            if (node != nullptr) copyKnobs (*node);
            return node;
        };
    else if (cppNode)
    {
        if (candidateModule) liveMod = candidateModule;
        const sg::cpp::Abi* abi = liveMod ? liveMod->getAbi() : nullptr;
        if (abi == nullptr || liveMod->crashed()) problem = liveMod && liveMod->crashed() ? "The module crashed - fix it and build again, then run the bench."
                                                                                      : "Build the code first (it is not running yet), then run the bench.";
        else
        {
            const std::string src = liveMod->source;
            const sg::cpp::Decl decl = liveMod->decl;
            make = [src, decl, abi, copyKnobs, liveMod] () -> std::unique_ptr<Node>
            {
                // a private copy of the compiled code (own instances - the running module is never touched)
                auto m = std::make_shared<sg::cpp::Module> (src, decl);
                m->setAbi (abi); m->want (1);
                auto n = Registry::get().create ("cpp_code");
                auto* cn = dynamic_cast<sg::CppCodeNode*> (n.get());
                if (cn == nullptr) return nullptr;
                cn->applySource (src, m);
                copyKnobs (*n);
                return n;
            };
        }
    }
    else
    {
        const std::string src = candidate ? candidate->toStdString() : doc.getAllContent().toStdString();
        auto probe = Registry::get().create ("script");
        auto* sn = dynamic_cast<ScriptNode*> (probe.get());
        if (sn == nullptr || ! sn->applySource (src)->ok()) problem = "The code has errors - fix them first.";
        else make = [src, copyKnobs] () -> std::unique_ptr<Node>
        {
            auto n = Registry::get().create ("script");
            if (auto* s2 = dynamic_cast<ScriptNode*> (n.get())) s2->applySource (src);
            copyKnobs (*n);
            return n;
        };
    }
    return make;
}

void CodeEditorPanel::startRepair()
{
    if (repairPending) return;
    if (cppMode || scriptDraft || pending || (cppNode && doc.getAllContent() != appliedSource))
    { if (onStatus) onStatus ("Repair requires a compiled editable Code module; built-in sources require a separate rebuild."); return; }
    repairOriginal = doc.getAllContent(); repairNode = nodeId;
    repairCandidate = juce::String (sg::bench::repairSource (repairOriginal.toStdString(), cppNode));
    if (repairCandidate == repairOriginal)
    { if (onStatus) onStatus ("No supported safe repair found. Source unchanged."); return; }
    if (! cppNode) { finishRepair(); return; }
    auto decl = sg::cpp::parse (repairCandidate.toStdString());
    if (! decl.ok()) { if (onStatus) onStatus ("Repair rejected: parse failed. Original retained."); return; }
    repairPending = std::make_shared<sg::cpp::Module> (repairCandidate.toStdString(), decl);
    if (auto* a = sg::cpp::findStatic (repairPending->hash)) repairPending->setAbi (a);
    else if (auto& h = sg::cpp::buildHook()) h (repairPending);
    else { repairPending.reset(); if (onStatus) onStatus ("Repair rejected: compiler unavailable."); }
}

void CodeEditorPanel::finishRepair()
{
    auto compiled = repairPending; repairPending.reset();
    if (nodeId != repairNode || doc.getAllContent() != repairOriginal || cppMode || scriptDraft || pending) return;
    if (compiled && (compiled->state.load() != 2 || ! compiled->getAbi()))
    { if (onStatus) onStatus ("Repair rollback: compilation failed; original retained."); return; }
    juce::String problem;
    auto original = makeFactory (problem);
    auto candidate = makeFactory (problem, &repairCandidate, compiled);
    if (! original || ! candidate) { if (onStatus) onStatus ("Repair rollback: cannot instantiate candidate."); return; }
    sg::bench::Options options; options.qa = true;
    auto before = sg::bench::run (original, options);
    auto after = sg::bench::run (candidate, options);
    const bool accepted = sg::bench::repairEquivalent (original, candidate) && after.fails <= before.fails && after.warns <= before.warns;
    after.add ("Auto Repair", "Transaction", accepted ? "Validated candidate staged in editor; Apply to activate" : "Rollback: original source retained", accepted ? sg::bench::Pass : sg::bench::Fail);
    testView.bench = std::make_shared<sg::bench::Report> (std::move (after));
    testView.benchScroll = 0; testView.repaint();
    if (accepted)
    {
        liveTg.setToggleState (false, juce::dontSendNotification);
        doc.replaceAllContent (repairCandidate);
        idleTicks = -1; lintTicks = -1;
    }
    if (onStatus) onStatus (accepted ? "Repair validated and staged; Apply to activate." : "Repair rollback: regression detected; original retained.");
}

void CodeEditorPanel::runBench (bool quick)
{
    juce::String problem;
    auto make = makeFactory (problem);
    if (! make)
    {
        testView.bench = std::make_shared<sg::bench::Report>();
        testView.bench->headline = problem.toStdString();
        testView.repaint();
        return;
    }
    juce::MouseCursor::showWaitCursor();
    sg::bench::Options o; o.sampleRate = 48000.0f; o.quick = quick;
    o.qa = qaToggle.getToggleState();
    o.source = sourceForChecks(); o.cppSource = cppMode || cppNode;
    auto rep = std::make_shared<sg::bench::Report> (sg::bench::run (make, o));
    juce::MouseCursor::hideWaitCursor();
    testView.bench = rep;
    testView.benchScroll = 0;
    testView.repaint();
}

// v50: the lines the code checks look at - the whole Script / C++ Code module, or in the native C++ editor the module's
// class body plus its out-of-class member functions (a source file holds many modules)
std::vector<std::pair<int, std::string>> CodeEditorPanel::sourceForChecks() const
{
    std::vector<std::pair<int, std::string>> out;
    juce::StringArray lines; lines.addLines (doc.getAllContent());
    auto takeBlock = [&] (int from)
    {
        int depth = 0; bool opened = false;
        for (int i = from; i < lines.size(); ++i)
        {
            out.push_back ({ i + 1, lines[i].toStdString() });
            const auto& ln = lines[i];
            for (int k = 0; k < ln.length(); ++k) { const auto ch = ln[k]; if (ch == '{') { ++depth; opened = true; } else if (ch == '}') --depth; }
            if (opened && depth <= 0) break;
            if (! opened && i > from + 3) break;
        }
    };
    if (! cppMode)
    {
        for (int i = 0; i < lines.size(); ++i) out.push_back ({ i + 1, lines[i].toStdString() });
        return out;
    }
    if (cppDefLine > 0) takeBlock (cppDefLine - 1);
    if (cppClass.isNotEmpty())
        for (int i = 0; i < lines.size(); ++i)
            if (lines[i].contains (cppClass + "::") && ! lines[i].trimEnd().endsWithChar (';') && (i + 1 < cppDefLine || i + 1 > (out.empty() ? 0 : out.back().first)))
                takeBlock (i);
    return out;
}

void CodeEditorPanel::TestView::mouseDown (const juce::MouseEvent& e)
{
    if (bench == nullptr) return;
    if (! e.mods.isPopupMenu())
    {
        const auto pt = e.position;
        for (auto& [area, page] : graphTabs) if (area.contains (pt)) { graph = page; repaint(); return; }
        for (auto& [area, line] : rowLines) if (area.contains (pt) && line > 0 && onJumpToLine) { onJumpToLine (line); return; }
    }
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu m;
        m.addItem (1, "Copy the bench report");
        m.addItem (2, "Close the report (back to Run test)");
        juce::Component::SafePointer<TestView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options(), [safe] (int r)
        {
            if (safe == nullptr || safe->bench == nullptr) return;
            if (r == 1) juce::SystemClipboard::copyTextToClipboard (juce::String (safe->bench->text()));
            if (r == 2) { safe->bench = nullptr; safe->repaint(); }
        });
    }
}

void CodeEditorPanel::TestView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (e.mods.isCtrlDown() || e.mods.isCommandDown())
    {   // v70: Ctrl + wheel sizes the bench text, like everywhere else
        if (sgui::wheelOf (w) != 0.0f) { textScale = sgui::zoomStep (textScale, sgui::wheelOf (w)); if (auto* pp = getParentComponent()) pp->resized(); repaint(); }
        return;
    }
    if (bench == nullptr) return;
    benchScroll = juce::jmax (0, benchScroll - (int) (w.deltaY * 120.0f));
    repaint();
}

void CodeEditorPanel::TestView::paintBench (juce::Graphics& g)
{
    const ScopedTextScale sts (textScale);
    // v70: every fixed height / width of the report scales with the text (big text used to overlap and cut off)
    const float S = juce::jmax (1.0f, uiFont (10.0f).getHeight() / juce::Font (juce::FontOptions (10.0f)).getHeight());
    using namespace sg::bench;
    auto r = getLocalBounds().toFloat().reduced (6.0f);
    const auto& B = *bench;
    const juce::Colour cPass (0xff51cf66), cWarn (0xffffc145), cFail (0xffff6b6b), cInfo (0xff74818f);
    // headline + score pills
    {
        auto h = r.removeFromTop (20.0f * S);
        g.setFont (uiFont (11.5f, true)); g.setColour (col::text);
        g.drawText (B.results.empty() ? juce::String (B.headline)
                                     : juce::String (B.generator ? "BENCH  -  generator" : "BENCH  -  effect") + (B.codeScore >= 0 ? "   |   code " + juce::String (B.codeScore) + " / 100" : juce::String()),
                   h, juce::Justification::centredLeft, true);
        auto pill = [&] (int n, juce::Colour c)
        {
            if (B.results.empty()) return;
            auto p = h.removeFromRight (34.0f).reduced (2.0f, 2.0f);
            g.setColour (c.withAlpha (n > 0 ? 0.9f : 0.25f)); g.fillRoundedRectangle (p, 7.0f);
            g.setColour (juce::Colours::black); g.setFont (uiFont (10.5f, true)); g.drawText (juce::String (n), p, juce::Justification::centred);
        };
        juce::ignoreUnused (pill);     // v70: the pass / warn / fail count pills are gone (the rows say it)
    }
    if (B.results.empty())
    {
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawFittedText (juce::String (B.headline), r.toNearestInt(), juce::Justification::centred, 4);
        return;
    }
    // v50 analyzer pages (tabs over the graph): main view, THD vs frequency, transfer / THD+N vs level, aliasing, IMD / tuning
    graphTabs.clear(); rowLines.clear();
    std::vector<std::pair<int, juce::String>> pages { { 0, B.generator ? "Spectrum" : "Response" } };
    if (! B.thdFreqHz.empty()) pages.push_back ({ 1, "THD / freq" });
    if (! B.levelInDb.empty()) pages.push_back ({ 2, "Transfer" });
    if (! B.aliasHz.empty()) pages.push_back ({ 3, "Aliasing" });
    if (! B.imdSpectrumDb.empty()) pages.push_back ({ 4, "IMD" });
    if (! B.pitchCents.empty()) pages.push_back ({ 5, "Tuning" });
    if (std::none_of (pages.begin(), pages.end(), [this] (auto& pg) { return pg.first == graph; })) graph = 0;
    if (pages.size() > 1)
    {
        auto tabs = r.removeFromTop (22.0f * S);
        const float tw = juce::jmin (110.0f, tabs.getWidth() / (float) pages.size());
        for (auto& [id, name] : pages)
        {
            auto t = tabs.removeFromLeft (tw).reduced (1.0f, 1.0f);
            const bool on = id == graph;
            g.setColour (on ? col::accent.withAlpha (0.85f) : col::panel); g.fillRoundedRectangle (t, 4.0f);
            g.setColour (on ? juce::Colours::black : col::text); g.setFont (uiFont (11.0f, true));
            g.drawText (name, t, juce::Justification::centred, true);
            graphTabs.push_back ({ t, id });
        }
        r.removeFromTop (2.0f);
        // v59 guide: what the selected page measures and how to read it
        static const char* guide[] = {
            "Main view: frequency response (effects) or spectrum (generators); bars on the right = harmonics. Click a tab for the analyzer pages.",
            "THD / freq: distortion of a -6 dBFS sine from 50 Hz to 10 kHz. Lower is cleaner; a rise at the top means the non-linearity follows a filter.",
            "Transfer: output level against input level at 1 kHz (diagonal = linear), with THD+N against level (orange). Bends = compression / clipping.",
            "Aliasing: fold-back below the tone - per input frequency (effects) or per note (oscillators). Below -70 dB is clean, above -40 dB is audible.",
            "IMD: 19 + 20 kHz twin tone. Spikes at 1 / 2 / 18 / 21 kHz are intermodulation - the cleaner the floor, the better.",
            "Tuning: pitch error per note in cents. Within +-2 ct is inaudible." };
        g.setColour (col::textDim); g.setFont (uiFont (10.5f));
        g.drawFittedText (guide[juce::jlimit (0, 5, graph)], r.removeFromTop (28.0f * S).toNearestInt(), juce::Justification::centredLeft, 2);
    }
    if (graph != 0)
    {
        auto gr = r.removeFromTop (juce::jmin (130.0f * S, r.getHeight() * 0.36f));
        r.removeFromTop (4.0f);
        g.setColour (col::bg.darker (0.3f)); g.fillRoundedRectangle (gr, 3.0f);
        auto plot = gr.reduced (26.0f, 12.0f).withTrimmedLeft (4.0f);
        g.setFont (uiFont (9.0f));
        // generic curve: x log (Hz) or linear, y linear; grid with labels
        auto curve = [&] (const std::vector<float>& xs, const std::vector<float>& ys, bool logX, float x0, float x1, float y0, float y1,
                          juce::Colour c, const juce::String& label, const juce::String& yUnit, bool dots)
        {
            auto xOf = [&] (float x) { return plot.getX() + plot.getWidth() * (logX ? std::log (juce::jlimit (x0, x1, x) / x0) / std::log (x1 / x0) : (juce::jlimit (x0, x1, x) - x0) / (x1 - x0)); };
            auto yOf = [&] (float y) { return plot.getBottom() - plot.getHeight() * (juce::jlimit (y0, y1, y) - y0) / (y1 - y0); };
            g.setColour (col::outline.withAlpha (0.5f));
            for (int k = 0; k <= 4; ++k)
            {
                const float yv = y0 + (y1 - y0) * (float) k / 4.0f;
                g.drawHorizontalLine ((int) yOf (yv), plot.getX(), plot.getRight());
                g.setColour (col::textDim); g.drawText (juce::String (yv, std::abs (y1 - y0) < 5 ? 1 : 0), juce::Rectangle<float> (gr.getX() + 1.0f, yOf (yv) - 6.0f, 26.0f, 12.0f), juce::Justification::centredRight);
                g.setColour (col::outline.withAlpha (0.5f));
            }
            juce::Path pth;
            for (size_t i = 0; i < xs.size() && i < ys.size(); ++i)
            {
                const float x = xOf (xs[i]), y = yOf (ys[i]);
                if (i == 0) pth.startNewSubPath (x, y); else pth.lineTo (x, y);
            }
            g.setColour (c); g.strokePath (pth, juce::PathStrokeType (1.6f));
            if (dots) for (size_t i = 0; i < xs.size() && i < ys.size(); ++i) g.fillEllipse (xOf (xs[i]) - 2.0f, yOf (ys[i]) - 2.0f, 4.0f, 4.0f);
            g.setColour (col::textDim);
            g.drawText (label, gr.reduced (30.0f, 2.0f), juce::Justification::topLeft, true);
            g.drawText (yUnit, gr.reduced (4.0f, 2.0f), juce::Justification::topRight, true);
            g.drawText (logX ? juce::String (x0 >= 1000 ? juce::String (x0 / 1000.0f, 0) + "k" : juce::String (x0, 0)) + " Hz" : juce::String (x0, 0),
                        juce::Rectangle<float> (plot.getX(), plot.getBottom() + 1.0f, 60.0f, 11.0f), juce::Justification::centredLeft);
            g.drawText (logX ? (x1 >= 1000 ? juce::String (x1 / 1000.0f, 0) + "k" : juce::String (x1, 0)) + " Hz" : juce::String (x1, 0) + " dBFS",
                        juce::Rectangle<float> (plot.getRight() - 60.0f, plot.getBottom() + 1.0f, 60.0f, 11.0f), juce::Justification::centredRight);
        };
        if (graph == 1)
        {
            std::vector<float> lg; float mx = -4.0f;
            for (float v : B.thdFreqPct) { lg.push_back (std::log10 (std::max (1.0e-5f, v))); mx = std::max (mx, lg.back()); }
            curve (B.thdFreqHz, lg, true, 20.0f, 20000.0f, -5.0f, std::max (2.0f, std::ceil (mx)), cWarn, "THD vs frequency at -6 dBFS", "log10 %", true);
        }
        else if (graph == 2)
        {
            curve (B.levelInDb, B.levelOutDb, false, -60.0f, 6.0f, -72.0f, 12.0f, col::accent, "transfer: output vs input level (1 kHz)", "dB out", true);
            std::vector<float> lg; for (float v : B.thdnLevelPct) lg.push_back (-72.0f + 84.0f * juce::jlimit (0.0f, 1.0f, (std::log10 (std::max (1.0e-4f, v)) + 4.0f) / 6.0f));
            // THD+N (0.0001 % .. 100 %) drawn on the same frame, faint
            auto plot2 = plot;
            juce::Path pth;
            for (size_t i = 0; i < lg.size(); ++i)
            {
                const float x = plot2.getX() + plot2.getWidth() * (B.levelInDb[i] + 60.0f) / 66.0f, y = plot2.getBottom() - plot2.getHeight() * (lg[i] + 72.0f) / 84.0f;
                if (i == 0) pth.startNewSubPath (x, y); else pth.lineTo (x, y);
            }
            g.setColour (cWarn.withAlpha (0.7f)); g.strokePath (pth, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved));
            g.setColour (cWarn); g.drawText ("THD+N (0.0001 - 100 %)", gr.reduced (30.0f, 2.0f), juce::Justification::bottomRight, true);
        }
        else if (graph == 3)
            curve (B.aliasHz, B.aliasCurveDb, true, 20.0f, 20000.0f, -140.0f, 0.0f, cFail,
                   B.generator ? "aliasing vs note frequency (dB below the tone)" : "aliasing vs input frequency, 0 dBFS (dB below the tone)", "dB", true);
        else if (graph == 5)
            curve (B.pitchNoteHz, B.pitchCents, true, 20.0f, 10000.0f, -10.0f, 10.0f, col::accent, "tuning error across the keyboard", "cents", true);
        else if (graph == 4)
        {
            juce::Path sp;
            const int nb = (int) B.imdSpectrumDb.size();
            for (int x = 0; x < (int) plot.getWidth(); ++x)
            {
                const int bin = juce::jlimit (1, nb - 1, (int) ((float) x / plot.getWidth() * (float) nb));
                const float db = juce::jlimit (-160.0f, 0.0f, B.imdSpectrumDb[(size_t) bin]);
                const float y = plot.getY() + (-db / 160.0f) * plot.getHeight();
                if (x == 0) sp.startNewSubPath (plot.getX(), y); else sp.lineTo (plot.getX() + (float) x, y);
            }
            g.setColour (col::accent2); g.strokePath (sp, juce::PathStrokeType (1.1f));
            g.setColour (col::textDim);
            g.drawText ("CCIF twin tone 19 + 20 kHz: products at 1 / 2 / 18 / 21 kHz (linear 0 - 24 kHz, 0 .. -160 dB)", gr.reduced (30.0f, 2.0f), juce::Justification::topLeft, true);
        }
    }
    else
    // graph: response (effects) or spectrum (generators), with the harmonic bars on the right
    {
        auto gr = r.removeFromTop (juce::jmin (130.0f * S, r.getHeight() * 0.36f));
        r.removeFromTop (4.0f);
        auto hb = gr.removeFromRight (juce::jmin (96.0f * S, gr.getWidth() * 0.3f));
        gr.removeFromRight (4.0f);
        g.setColour (col::bg.darker (0.3f)); g.fillRoundedRectangle (gr, 3.0f); g.fillRoundedRectangle (hb, 3.0f);
        auto xOf = [&gr] (float hz) { return gr.getX() + gr.getWidth() * std::log (juce::jlimit (20.0f, 24000.0f, hz) / 20.0f) / std::log (1200.0f); };
        g.setColour (col::outline.withAlpha (0.6f));
        for (float f : { 100.0f, 1000.0f, 10000.0f }) g.drawVerticalLine ((int) xOf (f), gr.getY(), gr.getBottom());
        g.setFont (uiFont (9.0f)); g.setColour (col::textDim);
        if (! B.respHz.empty())
        {
            // magnitude -36..+12 dB, phase -180..180 faint
            auto yOf = [&gr] (float db) { return gr.getY() + gr.getHeight() * (12.0f - juce::jlimit (-36.0f, 12.0f, db)) / 48.0f; };
            g.setColour (col::outline); g.drawHorizontalLine ((int) yOf (0.0f), gr.getX(), gr.getRight());
            juce::Path mp, pp;
            for (size_t i = 0; i < B.respHz.size(); ++i)
            {
                const float x = xOf (B.respHz[i]);
                const float yp = gr.getCentreY() - B.phaseDeg[i] / 180.0f * gr.getHeight() * 0.45f;
                if (i == 0) { mp.startNewSubPath (x, yOf (B.respDb[i])); pp.startNewSubPath (x, yp); }
                else { mp.lineTo (x, yOf (B.respDb[i])); pp.lineTo (x, yp); }
            }
            g.setColour (col::accent2.withAlpha (0.35f)); g.strokePath (pp, juce::PathStrokeType (1.0f));
            g.setColour (col::accent); g.strokePath (mp, juce::PathStrokeType (1.6f));
            g.setColour (col::textDim); g.drawText ("response (dB)  + phase", gr.reduced (3.0f), juce::Justification::topLeft);
            g.drawText (juce::String (B.latency, 0) + " smp latency", gr.reduced (3.0f), juce::Justification::bottomRight);
        }
        else if (! B.spectrumDb.empty())
        {
            juce::Path sp;
            const int nb = (int) B.spectrumDb.size();
            for (int x = 0; x < (int) gr.getWidth(); ++x)
            {
                const float f = 20.0f * std::pow (1200.0f, (float) x / gr.getWidth());
                const int bin = juce::jlimit (1, nb - 1, (int) (f / 24000.0f * (float) nb));
                const float db = juce::jlimit (-140.0f, 0.0f, B.spectrumDb[(size_t) bin]);
                const float y = gr.getY() + (-db / 140.0f) * gr.getHeight();
                if (x == 0) sp.startNewSubPath (gr.getX(), y); else sp.lineTo (gr.getX() + (float) x, y);
            }
            g.setColour (col::accent); g.strokePath (sp, juce::PathStrokeType (1.1f));
            g.setColour (col::textDim); g.drawText ("spectrum, C3", gr.reduced (3.0f), juce::Justification::topLeft);
        }
        // harmonic bars H1..H12 (dB below H1, 0..-120)
        if (! B.harmDb.empty())
        {
            const float bw = hb.getWidth() / 12.0f;
            for (int h = 0; h < (int) B.harmDb.size() && h < 12; ++h)
            {
                const float v = juce::jlimit (0.0f, 1.0f, 1.0f + B.harmDb[(size_t) h] / 120.0f);
                auto bar = juce::Rectangle<float> (hb.getX() + bw * (float) h + 1.0f, hb.getBottom() - v * (hb.getHeight() - 14.0f), bw - 2.0f, v * (hb.getHeight() - 14.0f));
                g.setColour (h == 0 ? col::accent : (h % 2 == 1 ? cWarn : col::accent2).withAlpha (0.85f)); g.fillRect (bar);
            }
            g.setColour (col::textDim); g.drawText ("H1..H12  THD " + juce::String (B.thd, B.thd < 1 ? 3 : 1) + "%", hb.reduced (2.0f), juce::Justification::topLeft, true);
        }
    }
    // results (scroll with the wheel)
    g.saveState();
    g.reduceClipRegion (r.toNearestInt());
    float y = r.getY() - (float) benchScroll;
    std::string group;
    for (auto& res : B.results)
    {
        if (res.group != group)
        {
            group = res.group;
            g.setColour (col::accent2); g.setFont (uiFont (10.0f, true));
            g.drawText (juce::String (group).toUpperCase(), juce::Rectangle<float> (r.getX(), y + 2.0f, r.getWidth(), 14.0f * S), juce::Justification::centredLeft);
            y += 17.0f * S;
        }
        const juce::Colour c = res.verdict == Pass ? cPass : res.verdict == Warn ? cWarn : res.verdict == Fail ? cFail : cInfo;
        const char* tag = res.verdict == Pass ? "PASS" : res.verdict == Warn ? "WARN" : res.verdict == Fail ? "FAIL" : "INFO";
        auto row = juce::Rectangle<float> (r.getX(), y, r.getWidth(), 16.0f * S);
        if (res.line > 0)
        {
            rowLines.push_back ({ row, res.line });
            g.setColour (col::accent.withAlpha (0.07f)); g.fillRoundedRectangle (row, 3.0f);
        }
        auto badge = row.removeFromLeft (34.0f * S).reduced (0.0f, 2.0f);
        g.setColour (c.withAlpha (res.verdict == Info ? 0.35f : 0.9f)); g.fillRoundedRectangle (badge, 3.0f);
        g.setColour (res.verdict == Info ? col::text : juce::Colours::black); g.setFont (uiFont (8.5f, true)); g.drawText (tag, badge, juce::Justification::centred);
        row.removeFromLeft (5.0f);
        g.setColour (col::text); g.setFont (uiFont (10.5f, true));
        const float nameW = juce::jmin (row.getWidth() * 0.45f, 130.0f * S);
        g.drawText (juce::String (res.name), row.removeFromLeft (nameW), juce::Justification::centredLeft, true);
        g.setColour (col::text.withAlpha (0.85f)); g.setFont (monoFont (10.0f));
        g.drawFittedText (juce::String (res.value), row.toNearestInt(), juce::Justification::centredRight, 1, 0.7f);
        y += 17.0f * S;
        if (! res.hint.empty() && res.verdict != Pass)
        {
            juce::AttributedString as; as.append (juce::String (res.hint), uiFont (9.5f), col::textDim); as.setWordWrap (juce::AttributedString::byWord);
            juce::TextLayout tl; tl.createLayout (as, r.getWidth() - 39.0f * S);
            tl.draw (g, juce::Rectangle<float> (r.getX() + 39.0f * S, y, r.getWidth() - 39.0f * S, tl.getHeight()));
            y += tl.getHeight() + 4.0f;
        }
    }
    g.restoreState();
    const float total = y + (float) benchScroll - r.getY();
    if (total > r.getHeight() && benchScroll == 0)
    {
        auto foot = r.removeFromBottom (14.0f * S);
        g.setColour (col::bg); g.fillRect (foot);                       // v70: on its own strip (it overlapped the last row)
        g.setColour (col::textDim); g.setFont (uiFont (9.0f));
        g.drawText ("scroll for more  -  click a code item to jump to its line  -  right-click: copy", foot, juce::Justification::centredRight, true);
    }
}

//------------------------------------------------------------------------------
void CodeEditorPanel::paint (juce::Graphics& g)
{
    g.fillAll (col::bg.withAlpha (0.98f));
    g.setColour (col::text); g.setFont (uiFont (17.0f, true));
    g.drawText (title + (dirty ? "  *" : ""), titleArea, juce::Justification::centredLeft, true);
    if (! cppMode)
    {
        auto st = statusArea;
        const auto statusJust = juce::Justification::centredRight;   // v70: aligned toward the buttons
        int errs = 0; for (auto& d : diags) errs += d.error ? 1 : 0;
        g.setColour (errs ? col::error : juce::Colour (0xff7bed9f)); g.setFont (uiFont (13.0f, true));
        juce::String engineTxt;
        if (cppNode)
        {
            const bool building = pending != nullptr;
            const bool crashed = crashText().isNotEmpty();
            g.setColour (errs || crashed ? col::error : building ? col::warn : juce::Colour (0xff7bed9f));
            g.drawText (errs ? juce::String (errs) + (errs == 1 ? " error" : " errors") : building ? juce::String ("compiling C++...")
                             : crashed ? juce::String ("crashed - switched off") : dirty ? juce::String ("edited") : juce::String ("compiled, running"),
                        st.withHeight (18), statusJust);
            g.setFont (uiFont (11.0f, false)); g.setColour (col::textDim);
            g.drawText (NativeCompiler::get().compilerName() + (cppStatus.isNotEmpty() && ! building ? "  |  " + cppStatus : juce::String()),
                        st.withTrimmedTop (18), statusJust, true);
        }
        else if (! errs && ! dirty)
        {
            const juce::ScopedTryLock sl (proc.patchLock);
            if (sl.isLocked())
                if (auto* pn = proc.patch.find (nodeId))
                    if (auto* sn = dynamic_cast<ScriptNode*> (pn->node.get()))
                        if (auto pr = sn->getProgram())
                        {
                            const int ns = pr->nativeState.load();
                            engineTxt = ! sg::script::nativeEnabled().load() ? "  |  register VM"
                                      : ns == 2 ? "  |  native code"
                                      : ns == 1 ? "  |  building native code..."
                                      : ns == 3 ? "  |  register VM (no compiler)"
                                      : ns == 4 ? "  |  native code crashed (" + juce::String (sg::faultguard::describe (pr->nativeFault.load())) + ") - running in the safe VM"
                                      : "  |  register VM";
                            // v46: what the live optimizer did
                            const auto& o = pr->opt;
                            if (! pr->optimize) engineTxt += "  -  optimizer off";
                            else if (o.applied)
                                engineTxt += "  -  optimized " + juce::String (o.before) + " -> " + juce::String (o.after) + " ops"
                                           + (o.hoisted > 0 ? ", " + juce::String (o.hoisted) + " per block" : juce::String())
                                           + (o.nsAfter > 0 ? " (" + juce::String (o.nsBefore / juce::jmax (1.0, o.nsAfter), 2) + "x)" : juce::String());
                            else if (o.tried && o.note.rfind ("kept", 0) == 0) engineTxt += "  -  optimizer: kept the original (exact result)";
                        }
        }
        if (! cppNode && ! errs && runtimeIssues > 0) g.setColour (col::warn);
        if (! cppNode)
        g.drawText (errs ? juce::String (errs) + (errs == 1 ? " error" : " errors") : (dirty ? juce::String ("compiling...")
                    : runtimeIssues > 0 ? "applied, " + juce::String (runtimeIssues) + " runtime warning" + (runtimeIssues == 1 ? "" : "s") : juce::String ("compiled, applied")),
                    engineTxt.isNotEmpty() ? st.withHeight (18) : st, statusJust);
        if (engineTxt.isNotEmpty())
        {
            g.setFont (uiFont (11.0f, false));
            g.setColour (engineTxt.contains ("native code") ? juce::Colour (0xff7bdcff) : col::textDim);
            g.drawText (engineTxt.fromFirstOccurrenceOf ("|", false, false).trim(), st.withTrimmedTop (18), statusJust, true);   // clipped to the status area
        }
    }
    else
    {
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawFittedText (cppInfo, cppInfoArea, juce::Justification::topLeft, 2);
    }
    if (! cppMode && (pending != nullptr || idleTicks >= 0))
    {
        auto track = statusArea.toFloat().removeFromBottom (3.0f);
        g.setColour (col::outline); g.fillRect (track);
        const float span = track.getWidth() * 0.28f;
        const float phase = (float) (juce::Time::getMillisecondCounter() % 1000u) / 1000.0f;
        g.setColour (col::accent); g.fillRect (track.withX (track.getX() + (track.getWidth() - span) * phase).withWidth (span));
    }
    if (! testArea.isEmpty())
    {
        g.setColour (col::accent); g.setFont (uiFont (11.5f, true));
        g.drawText ("TEST BENCH", testArea.withHeight (18), juce::Justification::centredLeft);
    }
}

// v71: Script -> a new C++ Code module next to it (the Script stays, nothing is lost), opened in C++ mode
void CodeEditorPanel::convertToCpp()
{
    if (! NativeCompiler::get().compilerAvailable())
    {
        if (onStatus) onStatus ("C++ needs a compiler: Options > C++ compiler setup (free LLVM Clang). The Script keeps running meanwhile.");
        return;
    }
    const std::string src = scriptconv::convert (doc.getAllContent().toStdString());
    int newId = -1;
    {
        proc.pushUndo ("convert script to C++");
        const juce::ScopedLock sl (proc.patchLock);
        auto* old = proc.patch.find (nodeId);
        const float x = old ? old->x + 40.0f : 0.0f, y = old ? old->y + 220.0f : 0.0f;
        if (auto* n = proc.patch.add ("cpp_code", x, y))
        {
            if (old) n->parent = old->parent;
            if (auto* cn = dynamic_cast<sg::CppCodeNode*> (n->node.get())) cn->applySource (src);
            newId = n->id;
        }
        ++proc.patchVersion;
    }
    if (newId >= 0 && openScript (newId))
    {
        if (onStatus) onStatus ("Converted to a new C++ Code module (placed below the Script). Check the TODO lines, then it builds by itself.");
        editor->grabKeyboardFocus();
    }
}

void CodeEditorPanel::updateModeSwitch()
{
    const bool compiler = NativeCompiler::get().compilerAvailable();
    const bool isCpp = cppMode || cppNode;
    modeScriptBtn.setToggleState (! isCpp, juce::dontSendNotification);
    modeCppBtn.setToggleState (isCpp, juce::dontSendNotification);
    modeScriptBtn.setEnabled (! cppNode);                            // a C++ Code module has no Script form
    modeCppBtn.setEnabled (isCpp || compiler);
    modeScriptBtn.setTooltip (isCpp ? (cppNode ? "This is a C++ Code module (no Script version)" : "Open this built-in module as an editable Script draft")
                                      : "Script: instant, no compiler needed, crash-safe - edits apply while you play");
    modeCppBtn.setTooltip (isCpp ? "C++: full native module, compiled in the background"
                                   : compiler ? "Convert this Script to a new C++ Code module (a starting point - the Script stays)"
                                              : "C++ needs a compiler: Options > C++ compiler setup (free LLVM Clang)");
}

void CodeEditorPanel::resized()
{
    updateModeSwitch();
    auto r = getLocalBounds().reduced (14);
    // v16.13: the buttons stay reachable at any size - one row next to the title when there is room,
    // otherwise the title gets its own row and the buttons wrap below it (FlexBox)
    struct B { juce::Component* c; int w; };
    std::vector<B> btns;
    // v71: one button order for both modes: [Script | C++] [Module UI] [Apply / Build] [Revert] [Save] [mode extras] [Presets] [Close]
    forkBtn.setVisible (false);                                     // replaced by the Script side of the mode switch
    if (cppMode) btns = { { &buildBtn, 110 }, { &revertBtn, 80 }, { &saveBtn, 120 }, { &closeBtn, 70 } };
    else         btns = { { &applyBtn, 110 }, { &liveTg, 64 }, { &revertBtn, 80 }, { &saveCodeBtn, 100 }, { &examplesBtn, 80 }, { &closeBtn, 70 } };
    if (scriptDraft && ! cppMode) btns.erase (btns.begin() + 1);
    if (moduleUiBtn.isVisible()) btns.insert (btns.begin(), { &moduleUiBtn, 92 });
    btns.insert (btns.begin(), { &modeCppBtn, 52 });
    btns.insert (btns.begin(), { &modeScriptBtn, 60 });
    btns.insert (btns.end() - 1, { &modulePresetsButton, 124 });
    int bw = 8; for (auto& b : btns) bw += b.w;
    const int titleW = cppMode ? 440 : 640;
    if (r.getWidth() >= bw + titleW)
    {
        auto top = r.removeFromTop (34);
        // buttons first (from the right), then the title and the status share what is left - nothing overlaps
        for (int i = (int) btns.size() - 1; i >= 0; --i) { btns[(size_t) i].c->setBounds (top.removeFromRight (btns[(size_t) i].w).reduced (2)); if (i == (int) btns.size() - 1) top.removeFromRight (8); }
        top.removeFromRight (6);
        // v70: the compiler status ("compiled, applied", errors...) sits right next to the first button (Module UI)
        statusArea = cppMode ? juce::Rectangle<int>() : top.removeFromRight (juce::jmin (340, top.getWidth() / 2));
        titleArea = top.withTrimmedRight (8);
    }
    else
    {
        auto top = r.removeFromTop (34);
        titleArea = top.withWidth (juce::jmin (440, top.getWidth() * 6 / 10));
        statusArea = top.withTrimmedLeft (titleArea.getWidth() + 8);
        if (cppMode) statusArea = {};
        juce::FlexBox fb;
        fb.flexWrap = juce::FlexBox::Wrap::wrap;
        fb.justifyContent = juce::FlexBox::JustifyContent::flexEnd;
        fb.alignContent = juce::FlexBox::AlignContent::flexStart;
        for (auto& b : btns)
            fb.items.add (juce::FlexItem (*b.c).withWidth ((float) juce::jmin (b.w, juce::jmax (58, r.getWidth() / (int) btns.size() - 4))).withHeight (30.0f)
                                                .withMargin (juce::FlexItem::Margin (2.0f)));
        const int perRow = juce::jmax (1, r.getWidth() / 112);
        const int rows = ((int) btns.size() + perRow - 1) / perRow;
        const int bh = r.getWidth() >= bw ? 34 : 34 * juce::jmax (1, rows);
        fb.performLayout (r.removeFromTop (bh));
    }
    if (cppMode)
    {
        cppInfoArea = r.removeFromTop (40).withTrimmedTop (4);      // the info text gets its own row below the buttons
    }
    else
    {
        r.removeFromTop (8);
    }
    const bool available = true;      // v50: Problems / Output / Bench also in the native C++ editor
    int errors = 0; for (const auto& d : diags) errors += d.error ? 1 : 0;
    problemsTab.setButtonText ("Problems " + juce::String (errors) + " / " + juce::String ((int) diags.size() - errors));
    drawerBtn.setButtonText (drawerOpen ? "Hide" : "Details");
    for (auto* b : { &problemsTab, &outputTab, &benchTab, &drawerBtn }) b->setVisible (available);
    const float ds = juce::jmax (1.0f, testView.textScale);       // v70: the drawer's controls follow the bench text size
    helpLine.setBounds (r.removeFromBottom (juce::roundToInt (22.0f * ds)));
    helpLine.setFont (uiFont (11.0f * ds));
    const bool open = available && drawerOpen;
    problems.setVisible (open && drawerPage == 0);
    outputView.setVisible (open && drawerPage == 1);
    copyErrBtn.setVisible (open && drawerPage == 0 && ! diags.empty());
    const bool benchVisible = open && drawerPage == 2;
    repairBtn.setVisible (benchVisible); qaToggle.setVisible (benchVisible); benchBtn.setVisible (benchVisible); testView.setVisible (benchVisible);
    testBtn.setVisible (benchVisible); testSrc.setVisible (benchVisible);
    testArea = {};
    if (available)
    {
        // v59: a stable split - the drawer takes 45 % (bench: 55 %) but always leaves the code at least 150 px
        const int want = (int) (r.getHeight() * (drawerPage == 2 ? 0.55f : 0.45f));
        auto body = open ? r.removeFromBottom (juce::jlimit (0, juce::jmax (0, r.getHeight() - 180), juce::jlimit (140, 460, want))) : juce::Rectangle<int>();
        auto bar = r.removeFromBottom (juce::roundToInt (30.0f * ds));
        drawerBtn.setBounds (bar.removeFromRight (juce::jmin (juce::roundToInt (76 * ds), bar.getWidth())).reduced (2));
        const int w = bar.getWidth() / 3;
        problemsTab.setBounds (bar.removeFromLeft (w).reduced (2));
        outputTab.setBounds (bar.removeFromLeft (w).reduced (2));
        benchTab.setBounds (bar.reduced (2));
        if (open && drawerPage == 0)
        {
            if (copyErrBtn.isVisible()) copyErrBtn.setBounds (body.removeFromTop (24).removeFromRight (110));
            problems.setBounds (body);
        }
        if (open && drawerPage == 1) outputView.setBounds (body);
        if (benchVisible)
        {
            auto row = body.removeFromTop (juce::roundToInt (28.0f * ds));
            repairBtn.setBounds (row.removeFromRight (juce::roundToInt (100 * ds)));
            qaToggle.setBounds (row.removeFromRight (juce::roundToInt (110 * ds)));
            benchBtn.setBounds (row.removeFromRight (juce::roundToInt (80 * ds)));
            testBtn.setBounds (row.removeFromRight (juce::roundToInt (80 * ds))); testSrc.setBounds (row);
            testView.setBounds (body);
        }
    }
    editor->setBounds (r);
}

} // namespace sgui
