// =============================================================================
//  Spectra Grid - Spectra Script compiler + VM
// =============================================================================
#include "SGScript.h"
#include "SGUiTarget.h"
#include "SGCore.h"
#include <cmath>
#include <cctype>
#include <algorithm>
#include <map>
#include <set>
#include <functional>
#include <chrono>

namespace sg::script
{
inline double checkedRemainder (double a, double b) noexcept { return std::isfinite (a) && std::isfinite (b) && std::abs (b) >= 1e-30 ? std::fmod (a, b) : 0.0; }
inline float checkedBufferValue (double x) noexcept { return std::isfinite (x) ? static_cast<float> (std::clamp (x, -1.0e6, 1.0e6)) : 0.0f; }
inline double checkedDivide (double numerator, double divisor) noexcept
{
    if (!std::isfinite (numerator) || !std::isfinite (divisor) || std::abs (divisor) < 1e-30) return 0.0;
    const double result = numerator / divisor;
    return std::isfinite (result) ? result : 0.0;
}

//==============================================================================
const std::vector<BuiltinInfo>& builtinVars()
{
    static const std::vector<BuiltinInfo> v = {
        { "srate", 0, "sample rate (Hz)" }, { "pi", 0, "3.14159..." }, { "twopi", 0, "2 * pi" }, { "ch", 0, "channel being processed: 0 = left, 1 = right" },
        { "voice", 0, "voice index (0 for global code)" }, { "pitch", 0, "note pitch in semitones (MIDI note + bend + glide)" },
        { "freq", 0, "note frequency in Hz" }, { "gate", 0, "1 while the note is held" }, { "vel", 0, "note-on velocity 0..1" },
        { "pressure", 0, "aftertouch / MPE pressure 0..1" }, { "slide", 0, "MPE slide (CC74) 0..1" }, { "bend", 0, "MPE per-note bend (semitones)" },
        { "lift", 0, "release velocity 0..1" }, { "bpm", 0, "host tempo" }, { "beat", 0, "host position in beats (quarter notes)" },
        { "time", 0, "seconds since the note started" }, { "playing", 0, "1 while the host transport plays" }, { "nyquist", 0, "srate / 2" },
        { "e", 0, "2.71828..." }, { "blocksize", 0, "samples in the current block" },
        { "modwheel", 0, "mod wheel (CC 1) 0..1" }, { "pbend", 0, "pitch wheel -1..1 (already included in pitch / freq)" },
        // v38: host macros 0..1 (slots kBiMacro..)
        { "macro1", 0, "host macro 1 (0..1)" }, { "macro2", 0, "host macro 2 (0..1)" }, { "macro3", 0, "host macro 3 (0..1)" }, { "macro4", 0, "host macro 4 (0..1)" },
        { "macro5", 0, "host macro 5 (0..1)" }, { "macro6", 0, "host macro 6 (0..1)" }, { "macro7", 0, "host macro 7 (0..1)" }, { "macro8", 0, "host macro 8 (0..1)" },
        { "macro9", 0, "host macro 9 (0..1)" }, { "macro10", 0, "host macro 10 (0..1)" }, { "macro11", 0, "host macro 11 (0..1)" }, { "macro12", 0, "host macro 12 (0..1)" },
        { "macro13", 0, "host macro 13 (0..1)" }, { "macro14", 0, "host macro 14 (0..1)" }, { "macro15", 0, "host macro 15 (0..1)" }, { "macro16", 0, "host macro 16 (0..1)" } };
    static_assert (kBiCC <= kBiSlots);
    return v;
}

const std::vector<BuiltinInfo>& builtinFuncs()
{
    static const std::vector<BuiltinInfo> f = {
        { "sin", 1, "sin(x)" }, { "cos", 1, "cos(x)" }, { "tan", 1, "tan(x)" }, { "asin", 1, "asin(x)" }, { "acos", 1, "acos(x)" },
        { "atan", 1, "atan(x)" }, { "atan2", 2, "atan2(y, x)" }, { "sinh", 1, "sinh(x)" }, { "cosh", 1, "cosh(x)" }, { "tanh", 1, "tanh(x) - soft saturation" },
        { "exp", 1, "e^x" }, { "exp2", 1, "2^x" }, { "log", 1, "natural log" }, { "log2", 1, "log base 2" }, { "log10", 1, "log base 10" },
        { "sqrt", 1, "square root" }, { "abs", 1, "absolute value" }, { "floor", 1, "round down" }, { "ceil", 1, "round up" }, { "round", 1, "round to nearest" },
        { "fract", 1, "x - floor(x)" }, { "sign", 1, "-1, 0 or 1" }, { "min", 2, "min(a, b)" }, { "max", 2, "max(a, b)" }, { "clamp", 3, "clamp(x, lo, hi)" },
        { "mix", 3, "mix(a, b, t) = a + (b - a) * t" }, { "pow", 2, "pow(x, y)" }, { "fmod", 2, "fmod(x, y)" }, { "wrap", 1, "wrap(x) into 0..1 (phase)" },
        { "fold", 1, "triangle wavefolder into -1..1" }, { "softclip", 1, "cubic soft clipper" }, { "noise", 0, "white noise -1..1" },
        { "mtof", 1, "MIDI note -> Hz" }, { "ftom", 1, "Hz -> MIDI note" }, { "db2lin", 1, "decibels -> gain" }, { "lin2db", 1, "gain -> decibels" },
        { "step", 2, "step(edge, x) = x >= edge" }, { "smoothstep", 3, "smoothstep(a, b, x)" }, { "saw", 1, "saw(phase) -1..1 (naive)" },
        { "tri", 1, "tri(phase) -1..1" }, { "sqr", 1, "sqr(phase) -1..1 (naive)" }, { "pulse", 2, "pulse(phase, width)" }, { "hardclip", 1, "clamp to -1..1" },
        { "len", 1, "len(buffer) = number of elements" }, { "read", 2, "read(buffer, position) - linear interpolation, wraps" } };
    return f;
}

const std::vector<BuiltinInfo>& drawFuncs()
{
    static const std::vector<BuiltinInfo> f = {
        { "clear", 3, "clear(r, g, b) - fill the display (colours 0..1)" }, { "color", 4, "color(r, g, b, alpha) - colour of what follows" },
        { "hsv", 4, "hsv(hue, saturation, value, alpha) - colour from hue 0..1" },
        { "line", 4, "line(x1, y1, x2, y2)" }, { "rect", 4, "rect(x, y, w, h) - outline" }, { "fillrect", 4, "fillrect(x, y, w, h)" },
        { "roundrect", 4, "roundrect(x, y, w, h) - filled, rounded corners" }, { "circle", 3, "circle(x, y, radius) - outline" },
        { "fillcircle", 3, "fillcircle(x, y, radius)" }, { "thick", 1, "thick(width) - line thickness in pixels" },
        { "moveto", 2, "moveto(x, y) - start a path" }, { "lineto", 2, "lineto(x, y) - add a line to the path" }, { "closepath", 0, "closepath()" },
        { "stroke", 0, "stroke() - draw the path's outline" }, { "fill", 0, "fill() - fill the path" },
        { "number", 3, "number(x, y, value) - print a number" }, { "textsize", 1, "textsize(pixels) - size of number()" },
        { "wave", 1, "wave(pos) - the module's first output, pos 0..1 across the last 512 samples" },
        { "spectrum", 1, "spectrum(pos) - level 0..1 of the first output, pos 0..1 = 20 Hz .. 20 kHz (log)" },
        { "setparam", 2, "setparam(index, value) - set knob number index (0 = first param) - for clickable displays" },
        { "W", 0, "display width in pixels" }, { "H", 0, "display height in pixels" },
        { "mousex", 0, "mouse x in pixels (-1 when outside)" }, { "mousey", 0, "mouse y in pixels" },
        { "mousedown", 0, "1 while the mouse button is held on the display" }, { "clicked", 0, "1 in the frame the display was clicked" },
        { "dt", 0, "seconds since the previous frame" } };
    return f;
}

int drawFnIndex (const std::string& n)
{
    const auto& f = drawFuncs();
    for (size_t i = 0; i < f.size(); ++i) if (n == f[i].name) return (int) i;
    return -1;
}

static inline int fnArgs (int id) noexcept
{
    return id >= kDrawFnBase ? drawFuncs()[(size_t) (id - kDrawFnBase)].args : builtinFuncs()[(size_t) id].args;
}

const std::vector<std::string>& keywords()
{
    static const std::vector<std::string> k = { "in", "out", "param", "choice", "toggle", "var", "buf", "ui", "if", "else", "while", "for",
                                                 "audio", "mod", "pitch", "gate", "knob", "slider", "meter", "scope", "led", "label", "xy",
                                                 "vslider", "button", "dropdown", "number", "wheel", "pad", "value", "lcd", "spectrum", "display", "keyboard", "wavedraw",
                                                 "@init", "@block", "@sample", "@mono", "@global", "@name", "@draw", "@category", "@dc", "@optimize" };
    return k;
}

int editDistance (const std::string& a, const std::string& b)
{
    std::vector<int> d (b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) d[j] = (int) j;
    for (size_t i = 1; i <= a.size(); ++i)
    {
        int prev = d[0]; d[0] = (int) i;
        for (size_t j = 1; j <= b.size(); ++j)
        {
            const int t = d[j];
            d[j] = std::min ({ d[j] + 1, d[j - 1] + 1, prev + (std::tolower (a[i - 1]) == std::tolower (b[j - 1]) ? 0 : 1) });
            prev = t;
        }
    }
    return d[b.size()];
}

std::string defaultSource()
{
    return
R"(// Spectra Script - your own DSP, compiled while you type.
// Runs every sample, per voice and channel. Ctrl+Space = autocomplete, F5 = apply.
@name "My Osc"
in  pitch Pitch          // unconnected = note pitch
in  gate  Gate           // unconnected = note gate
in  audio In
out audio Out
out mod   Env
param Fold   0 8 1.5
param Tone   0 1 0.5
choice Wave "Sine" "Triangle" "Saw"
ui knob Fold
ui scope Out
ui meter env
var phase, env, lp;

@sample
phase = wrap(phase + mtof(Pitch) / srate);
osc = Wave == 0 ? sin(twopi * phase) : Wave == 1 ? tri(phase) : saw(phase);
env += ((Gate > 0) - env) * (Gate > 0 ? 0.004 : 0.0006);
y = fold((osc + In) * (1 + Fold)) * env;
lp += (y - lp) * (0.02 + Tone * 0.9);   // one-pole tone control
Out = lp * 0.6;
Env = env;
)";
}

//==============================================================================
// Lexer
namespace
{
enum class T { Num, Ident, Str, Op, NewLine, End };
struct Tok { T t; std::string s; double v = 0; int line = 1, col = 1; };

std::vector<Tok> lex (const std::string& src, std::vector<Diagnostic>& diags)
{
    std::vector<Tok> out;
    int line = 1, col = 1;
    size_t i = 0;
    auto adv = [&] (size_t n = 1) { for (size_t k = 0; k < n && i < src.size(); ++k) { if (src[i] == '\n') { ++line; col = 1; } else ++col; ++i; } };
    while (i < src.size())
    {
        const char c = src[i];
        if (c == '\n') { out.push_back ({ T::NewLine, "\n", 0, line, col }); adv(); continue; }
        if (std::isspace ((unsigned char) c)) { adv(); continue; }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') { while (i < src.size() && src[i] != '\n') adv(); continue; }
        if (c == '#') { while (i < src.size() && src[i] != '\n') adv(); continue; }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*')
        {
            adv (2);
            while (i + 1 < src.size() && ! (src[i] == '*' && src[i + 1] == '/')) adv();
            adv (2);
            continue;
        }
        const int l0 = line, c0 = col;
        if (std::isdigit ((unsigned char) c) || (c == '.' && i + 1 < src.size() && std::isdigit ((unsigned char) src[i + 1])))
        {
            size_t j = i;
            while (j < src.size() && (std::isdigit ((unsigned char) src[j]) || src[j] == '.')) ++j;
            if (j < src.size() && (src[j] == 'e' || src[j] == 'E') && j + 1 < src.size()
                && (std::isdigit ((unsigned char) src[j + 1]) || ((src[j + 1] == '-' || src[j + 1] == '+') && j + 2 < src.size() && std::isdigit ((unsigned char) src[j + 2]))))
            { j += 2; while (j < src.size() && std::isdigit ((unsigned char) src[j])) ++j; }
            const std::string num = src.substr (i, j - i);
            out.push_back ({ T::Num, num, std::atof (num.c_str()), l0, c0 });
            adv (j - i);
            continue;
        }
        if (std::isalpha ((unsigned char) c) || c == '_' || c == '@')
        {
            size_t j = i + 1;
            while (j < src.size() && (std::isalnum ((unsigned char) src[j]) || src[j] == '_')) ++j;
            out.push_back ({ T::Ident, src.substr (i, j - i), 0, l0, c0 });
            adv (j - i);
            continue;
        }
        if (c == '"')
        {
            size_t j = i + 1;
            while (j < src.size() && src[j] != '"' && src[j] != '\n') ++j;
            if (j >= src.size() || src[j] != '"') diags.push_back ({ l0, c0, true, "unterminated string" });
            out.push_back ({ T::Str, src.substr (i + 1, j - i - 1), 0, l0, c0 });
            adv (j - i + 1);
            continue;
        }
        static const char* ops2[] = { "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=", "%=" };
        bool matched = false;
        for (auto* o : ops2)
            if (src.compare (i, 2, o) == 0) { out.push_back ({ T::Op, o, 0, l0, c0 }); adv (2); matched = true; break; }
        if (matched) continue;
        if (std::string ("+-*/%^<>=!?:()[]{},;.").find (c) != std::string::npos) { out.push_back ({ T::Op, std::string (1, c), 0, l0, c0 }); adv(); continue; }
        diags.push_back ({ l0, c0, true, std::string ("unexpected character '") + c + "'" });
        adv();
    }
    out.push_back ({ T::End, "", 0, line, col });
    return out;
}

//==============================================================================
// AST
enum class E { Num, Name, Index, Call, Unary, Binary, Ternary, Assign };
struct Ex
{
    E kind; double k = 0; std::string name, op; int line = 0, col = 0;
    std::vector<std::unique_ptr<Ex>> kids;
};
using ExP = std::unique_ptr<Ex>;

enum class S { Expr, Block, If, While, For, Empty };
struct St
{
    S kind; int line = 0;
    ExP e, e2, e3;
    std::vector<std::unique_ptr<St>> kids;     // block / if (then, else) / loop body
};
using StP = std::unique_ptr<St>;

//==============================================================================
struct Parser
{
    std::vector<Tok> toks;
    size_t p = 0;
    int parenDepth = 0;
    std::vector<Diagnostic>& diags;
    Program& prog;
    std::vector<StP>* section = nullptr;
    std::vector<StP> init, block, sample, draw;
    bool sawSection = false;
    struct UiRaw { UiDecl d; int col; };

    Parser (std::vector<Tok> t, std::vector<Diagnostic>& d, Program& pr) : toks (std::move (t)), diags (d), prog (pr) { section = &sample; }

    const Tok& peekRaw() const { return toks[std::min (p, toks.size() - 1)]; }
    const Tok& peek()
    {
        if (parenDepth > 0) while (toks[p].t == T::NewLine) ++p;
        return toks[std::min (p, toks.size() - 1)];
    }
    void skipNL() { while (toks[p].t == T::NewLine) ++p; }
    Tok next() { const Tok& t = peek(); Tok r = t; if (p < toks.size() - 1) ++p; return r; }
    bool isOp (const char* o) { const auto& t = peek(); return t.t == T::Op && t.s == o; }
    bool accept (const char* o) { if (isOp (o)) { next(); return true; } return false; }
    void error (const Tok& t, const std::string& m) { diags.push_back ({ t.line, t.col, true, m }); }
    bool expect (const char* o, const char* ctx)
    {
        if (accept (o)) return true;
        const auto& t = peek();
        error (t, std::string ("expected '") + o + "' " + ctx + (t.t == T::End ? " but the code ended" : " but found '" + (t.t == T::NewLine ? std::string ("end of line") : t.s) + "'"));
        return false;
    }
    void syncLine() { while (peekRaw().t != T::NewLine && peekRaw().t != T::End) ++p; }

    //--------------------------------------------------------------------------
    void parseAll()
    {
        for (;;)
        {
            skipNL();
            const auto& t = peekRaw();
            if (t.t == T::End) break;
            const size_t before = p;
            const size_t nd = diags.size();
            if (t.t == T::Ident && t.s[0] == '@') parseDirective();
            else if (t.t == T::Ident && isDeclKeyword (t.s) && looksLikeDecl()) parseDecl();
            else if (auto s = parseStatement()) section->push_back (std::move (s));
            if (diags.size() > nd) syncLine();            // recover at the next line
            if (p == before) ++p;
            if (diags.size() > 60) break;
        }
    }
    static bool isDeclKeyword (const std::string& s) { return s == "in" || s == "out" || s == "param" || s == "choice" || s == "toggle" || s == "var" || s == "buf" || s == "ui"; }
    bool looksLikeDecl() const
    {
        // "in = 3" would be an assignment to a variable called "in"
        const auto& n = toks[std::min (p + 1, toks.size() - 1)];
        return ! (n.t == T::Op && (n.s == "=" || n.s == "+=" || n.s == "-=" || n.s == "*=" || n.s == "/=" || n.s == "[" || n.s == "("));
    }

    void parseDirective()
    {
        const Tok t = next();
        if (t.s == "@init") section = &init;
        else if (t.s == "@block") section = &block;
        else if (t.s == "@sample") section = &sample;
        else if (t.s == "@draw")
        {
            section = &draw;
            prog.drawHeight = 110;
            if (peekRaw().t == T::Num)
            {
                const auto hv = next();
                if (hv.v < 30 || hv.v > 600) error (hv, "@draw height must be 30 .. 600 pixels");
                else prog.drawHeight = (int) hv.v;
            }
        }
        else if (t.s == "@mono") prog.mono = true;
        else if (t.s == "@optimize")
        {
            const auto& n = peekRaw();
            if (n.t == T::Ident && (n.s == "off" || n.s == "on")) prog.optimize = next().s == "on";
            else error (t, "@optimize needs on or off (the live optimizer is on by default)");
        }
        else if (t.s == "@dc")
        {
            // v45: native DC blocking of the audio outputs - on unless "@dc off"
            const auto& n = peekRaw();
            if (n.t == T::Ident && (n.s == "off" || n.s == "on")) prog.dcBlock = next().s == "on";
            else error (t, "@dc needs on or off, e.g. @dc off (audio outputs are DC-blocked by default)");
        }
        else if (t.s == "@global") prog.global = true;
        else if (t.s == "@poly") prog.global = false;
        else if (t.s == "@category")
        {
            // v16.13: browser category of a saved script ("Filter", "FX" ... or your own) - no effect on the sound
            if (peekRaw().t == T::Str) next();
            else error (t, "@category needs a quoted name, e.g. @category \"Filter\" or @category \"My Drums\"");
        }
        else if (t.s == "@name")
        {
            if (peekRaw().t == T::Str) prog.name = next().s;
            else error (t, "@name needs a quoted name, e.g. @name \"My Filter\"");
        }
        else
        {
            std::string best; int bd = 99;
            for (auto* d : { "@init", "@block", "@sample", "@mono", "@global", "@poly", "@name", "@draw", "@category", "@dc", "@optimize" })
                if (int ed = editDistance (t.s, d); ed < bd) { bd = ed; best = d; }
            error (t, "unknown directive '" + t.s + "'" + (bd <= 3 ? " - did you mean '" + best + "'?" : ""));
        }
    }

    double parseNumberLiteral (const char* what)
    {
        bool neg = false;
        if (isOp ("-")) { next(); neg = true; }
        else if (isOp ("+")) next();
        const auto t = peekRaw();
        if (t.t != T::Num) { error (t, std::string ("expected a number for ") + what); return 0; }
        next();
        return neg ? -t.v : t.v;
    }

    bool nameFree (const Tok& t)
    {
        for (auto& v : builtinFuncs()) if (t.s == v.name) { error (t, "'" + t.s + "' is a built-in function name"); return false; }
        if (t.s == "if" || t.s == "else" || t.s == "while" || t.s == "for") { error (t, "'" + t.s + "' is a keyword"); return false; }
        return true;
    }

    void parseDecl()
    {
        const Tok kw = next();
        if (kw.s == "in" || kw.s == "out")
        {
            const Tok kind = peekRaw();
            PortDecl d; d.line = kw.line;
            if (kind.t != T::Ident) { error (kind, "expected a port type: audio, mod, pitch or gate"); return; }
            if (kind.s == "audio") d.kind = PortKind::Audio;
            else if (kind.s == "mod") d.kind = PortKind::Mod;
            else if (kind.s == "pitch") d.kind = PortKind::Pitch;
            else if (kind.s == "gate") d.kind = PortKind::Gate;
            else { error (kind, "unknown port type '" + kind.s + "' (use audio, mod, pitch or gate)"); return; }
            next();
            const Tok nm = peekRaw();
            if (nm.t != T::Ident) { error (nm, "expected a port name"); return; }
            next();
            if (! nameFree (nm)) return;
            d.name = nm.s;
            if (peekRaw().t == T::Num || (peekRaw().t == T::Op && peekRaw().s == "-")) d.def = parseNumberLiteral ("the default value");
            auto& list = kw.s == "in" ? prog.ins : prog.outs;
            if (list.size() >= 16) { error (kw, "at most 16 " + kw.s + "puts"); return; }
            list.push_back (d);
        }
        else if (kw.s == "param")
        {
            const Tok nm = peekRaw();
            if (nm.t != T::Ident) { error (nm, "expected a parameter name, e.g. param Cutoff 20 20000 1000 \"Hz\""); return; }
            next();
            if (! nameFree (nm)) return;
            ParamDecl d; d.name = nm.s; d.line = kw.line;
            d.minV = parseNumberLiteral ("the minimum"); d.maxV = parseNumberLiteral ("the maximum"); d.defV = parseNumberLiteral ("the default");
            if (peekRaw().t == T::Str) d.unit = next().s;
            if (d.maxV <= d.minV) error (nm, "parameter '" + d.name + "': max must be greater than min");
            d.defV = std::clamp (d.defV, std::min (d.minV, d.maxV), std::max (d.minV, d.maxV));
            prog.params.push_back (d);
        }
        else if (kw.s == "choice" || kw.s == "toggle")
        {
            const Tok nm = peekRaw();
            if (nm.t != T::Ident) { error (nm, "expected a name"); return; }
            next();
            if (! nameFree (nm)) return;
            ParamDecl d; d.name = nm.s; d.line = kw.line;
            if (kw.s == "toggle")
            {
                d.choices = { "Off", "On" };
                if (peekRaw().t == T::Num) d.defV = next().v > 0.5 ? 1 : 0;
            }
            else
            {
                while (peekRaw().t == T::Str) d.choices.push_back (next().s);
                if (d.choices.size() < 2) error (nm, "choice needs at least two quoted options, e.g. choice Mode \"Soft\" \"Hard\"");
            }
            d.minV = 0; d.maxV = std::max (1.0, (double) d.choices.size() - 1);
            prog.params.push_back (d);
        }
        else if (kw.s == "var")
        {
            for (;;)
            {
                const Tok nm = peekRaw();
                if (nm.t != T::Ident) { error (nm, "expected a variable name"); return; }
                next();
                if (! nameFree (nm)) return;
                double initialValue = 0;
                if (accept ("=")) initialValue = parseNumberLiteral ("the initial value (a number)");
                if (prog.varIndex (nm.s) >= 0) error (nm, "variable '" + nm.s + "' declared twice");
                prog.vars.push_back (nm.s); prog.varInit.push_back (initialValue);
                prog.varDraw.resize (prog.vars.size(), uint8_t{0});
                prog.varDraw.back() = section == &draw ? 1 : 0;
                if (! accept (",")) break;
            }
        }
        else if (kw.s == "buf")
        {
            const Tok nm = peekRaw();
            if (nm.t != T::Ident) { error (nm, "expected a buffer name, e.g. buf line[48000]"); return; }
            next();
            if (! nameFree (nm)) return;
            if (! expect ("[", "after the buffer name")) return;
            const double sz = parseNumberLiteral ("the buffer size");
            expect ("]", "after the buffer size");
            if (!std::isfinite (sz) || sz < 1 || sz > (1 << 21)) { error (nm, "buffer size must be 1 .. 2097152"); return; }
            prog.bufs.push_back ({ nm.s, (int) sz });
        }
        else if (kw.s == "ui")
        {
            const Tok kind = peekRaw();
            UiDecl d; d.line = kw.line;
            if (kind.t != T::Ident) { error (kind, "expected a widget: knob, slider, vslider, toggle, button, dropdown, number, wheel, pad, xy, meter, led, value, lcd, scope, spectrum, display, keyboard, label or wavedraw"); return; }
            next();
            d.kind = kind.s;
            // v16.17: every Panel widget; wavedraw NAME declares a drawn table (buf NAME[256]) the panel / editor draws into
            static const std::set<std::string> ok { "knob", "slider", "vslider", "toggle", "button", "dropdown", "number", "wheel", "pad", "xy",
                                                    "meter", "led", "value", "lcd", "scope", "spectrum", "display", "keyboard", "label", "wavedraw" };
            if (! ok.count (d.kind)) { error (kind, "unknown widget '" + d.kind + "' (knob, slider, vslider, toggle, button, dropdown, number, wheel, pad, xy, meter, led, value, lcd, scope, spectrum, display, keyboard, label or wavedraw)"); return; }
            if (d.kind == "label") { if (peekRaw().t == T::Str) d.text = next().s; else error (kind, "label needs quoted text"); }
            else if (d.kind == "display" || d.kind == "keyboard") { if (peekRaw().t == T::Str) d.text = next().s; }
            else if (d.kind == "wavedraw")
            {
                if (peekRaw().t != T::Ident) { error (peekRaw(), "expected a table name after 'ui wavedraw'"); return; }
                const Tok nm = next();
                if (! nameFree (nm)) return;
                d.a = nm.s;
                prog.bufs.push_back ({ nm.s, 256 });
                if (peekRaw().t == T::Str) d.text = next().s;
            }
            else
            {
                if (peekRaw().t != T::Ident) { error (peekRaw(), "expected a name after 'ui " + d.kind + "'"); return; }
                d.a = next().s;
                // v38: Module.Param - a control for another module's parameter
                auto dotted = [&] (std::string& nm)
                {
                    while (peekRaw().t == T::Op && peekRaw().s == ".")
                    {
                        next();
                        if (peekRaw().t != T::Ident && peekRaw().t != T::Num) { error (peekRaw(), "expected a parameter name after '.' (Module.Param)"); return false; }
                        nm += "." + next().s;
                    }
                    return true;
                };
                if (! dotted (d.a)) return;
                if (d.kind == "xy") { if (peekRaw().t != T::Ident) { error (peekRaw(), "xy needs two parameter names"); return; } d.b = next().s; if (! dotted (d.b)) return; }
                if (peekRaw().t == T::Str) d.text = next().s;
            }
            prog.ui.push_back (d);
        }
        if (peekRaw().t == T::Op && peekRaw().s == ";") next();
        if (peekRaw().t != T::NewLine && peekRaw().t != T::End) error (peekRaw(), "unexpected '" + peekRaw().s + "' after the declaration");
    }

    //--------------------------------------------------------------------------
    StP parseStatement()
    {
        skipNL();
        const auto t = peek();
        auto st = std::make_unique<St>(); st->line = t.line;
        if (t.t == T::Op && t.s == "{")
        {
            next();
            st->kind = S::Block;
            for (;;)
            {
                skipNL();
                if (isOp ("}")) { next(); break; }
                if (peek().t == T::End) { error (t, "missing '}' for the '{' opened here"); break; }
                const size_t before = p;
                if (auto k = parseStatement()) st->kids.push_back (std::move (k));
                if (p == before) ++p;
            }
            return st;
        }
        if (t.t == T::Op && t.s == ";") { next(); st->kind = S::Empty; return st; }
        if (t.t == T::Ident && (t.s == "if" || t.s == "while"))
        {
            next();
            st->kind = t.s == "if" ? S::If : S::While;
            if (! expect ("(", ("after '" + t.s + "'").c_str())) return nullptr;
            ++parenDepth; st->e = parseExpr(); --parenDepth;
            if (! expect (")", "to close the condition")) return nullptr;
            st->kids.push_back (parseStatement());
            if (st->kind == S::If)
            {
                const size_t save = p;
                skipNL();
                if (peek().t == T::Ident && peek().s == "else") { next(); st->kids.push_back (parseStatement()); }
                else p = save;
            }
            return st->kids[0] ? std::move (st) : nullptr;
        }
        if (t.t == T::Ident && t.s == "for")
        {
            next();
            st->kind = S::For;
            if (! expect ("(", "after 'for'")) return nullptr;
            ++parenDepth;
            if (! isOp (";")) st->e = parseAssign();
            expect (";", "in the for header");
            if (! isOp (";")) st->e2 = parseExpr();
            expect (";", "in the for header");
            if (! isOp (")")) st->e3 = parseAssign();
            --parenDepth;
            if (! expect (")", "to close the for header")) return nullptr;
            st->kids.push_back (parseStatement());
            return st->kids[0] ? std::move (st) : nullptr;
        }
        st->kind = S::Expr;
        st->e = parseAssign();
        if (! st->e) return nullptr;
        const auto& n = peekRaw();
        if (n.t == T::Op && n.s == ";") next();
        else if (! (n.t == T::NewLine || n.t == T::End || (n.t == T::Op && n.s == "}")))
        {
            error (n, "unexpected '" + n.s + "' - missing operator or ';'?");
            return nullptr;
        }
        return st;
    }

    ExP mk (E k, const Tok& t) { auto e = std::make_unique<Ex>(); e->kind = k; e->line = t.line; e->col = t.col; return e; }

    ExP parseAssign()
    {
        const auto start = peek();
        auto lhs = parseExpr();
        if (! lhs) return nullptr;
        for (auto* o : { "=", "+=", "-=", "*=", "/=", "%=" })
            if (isOp (o))
            {
                const Tok opTok = next();
                skipNL();
                if (lhs->kind != E::Name && lhs->kind != E::Index) { error (opTok, "the left side of '" + std::string (o) + "' must be a variable, output or buffer element"); return nullptr; }
                auto a = mk (E::Assign, start);
                a->op = o;
                auto rhs = parseAssign();
                if (! rhs) return nullptr;
                a->kids.push_back (std::move (lhs)); a->kids.push_back (std::move (rhs));
                return a;
            }
        return lhs;
    }

    ExP parseExpr() { return parseTernary(); }
    ExP parseTernary()
    {
        auto c = parseBinary (0);
        if (! c) return nullptr;
        if (isOp ("?"))
        {
            const Tok q = next(); skipNL();
            auto a = parseTernary(); skipNL();
            if (! expect (":", "in the ?: expression")) return nullptr;
            skipNL();
            auto b = parseTernary();
            if (! a || ! b) return nullptr;
            auto e = mk (E::Ternary, q);
            e->kids.push_back (std::move (c)); e->kids.push_back (std::move (a)); e->kids.push_back (std::move (b));
            return e;
        }
        return c;
    }
    static int prec (const std::string& o)
    {
        if (o == "||") return 1;
        if (o == "&&") return 2;
        if (o == "==" || o == "!=") return 3;
        if (o == "<" || o == ">" || o == "<=" || o == ">=") return 4;
        if (o == "+" || o == "-") return 5;
        if (o == "*" || o == "/" || o == "%") return 6;
        return -1;
    }
    ExP parseBinary (int minPrec)
    {
        auto lhs = parseUnary();
        if (! lhs) return nullptr;
        for (;;)
        {
            const auto& t = peek();
            if (t.t != T::Op) break;
            const int pr = prec (t.s);
            if (pr < 0 || pr < minPrec) break;
            const Tok o = next(); skipNL();
            auto rhs = parseBinary (pr + 1);
            if (! rhs) return nullptr;
            auto e = mk (E::Binary, o); e->op = o.s;
            e->kids.push_back (std::move (lhs)); e->kids.push_back (std::move (rhs));
            lhs = std::move (e);
        }
        return lhs;
    }
    ExP parseUnary()
    {
        if (isOp ("-") || isOp ("!") || isOp ("+"))
        {
            const Tok o = next();
            auto v = parseUnary();
            if (! v) return nullptr;
            if (o.s == "+") return v;
            auto e = mk (E::Unary, o); e->op = o.s; e->kids.push_back (std::move (v));
            return e;
        }
        return parsePower();
    }
    ExP parsePower()
    {
        auto b = parsePostfix();
        if (! b) return nullptr;
        if (isOp ("^"))
        {
            const Tok o = next(); skipNL();
            auto ex = parseUnary();           // right associative, binds tighter than unary minus on the left
            if (! ex) return nullptr;
            auto e = mk (E::Binary, o); e->op = "^";
            e->kids.push_back (std::move (b)); e->kids.push_back (std::move (ex));
            return e;
        }
        return b;
    }
    ExP parsePostfix()
    {
        const auto t = peek();
        if (t.t == T::Num) { next(); auto e = mk (E::Num, t); e->k = t.v; return e; }
        if (t.t == T::Op && t.s == "(")
        {
            next(); ++parenDepth;
            auto e = parseAssign();
            --parenDepth;
            if (! expect (")", "to close '('")) return nullptr;
            return e;
        }
        if (t.t == T::Ident && t.s[0] != '@')
        {
            next();
            if (isOp ("("))
            {
                next(); ++parenDepth;
                auto e = mk (E::Call, t); e->name = t.s;
                if (! isOp (")"))
                    for (;;)
                    {
                        auto a = parseAssign();
                        if (! a) { --parenDepth; return nullptr; }
                        e->kids.push_back (std::move (a));
                        if (! accept (",")) break;
                    }
                --parenDepth;
                if (! expect (")", ("to close the call to " + t.s + "(").c_str())) return nullptr;
                return e;
            }
            if (isOp ("["))
            {
                next(); ++parenDepth;
                auto idx = parseAssign();
                --parenDepth;
                if (! expect ("]", "to close the buffer index")) return nullptr;
                if (! idx) return nullptr;
                auto e = mk (E::Index, t); e->name = t.s; e->kids.push_back (std::move (idx));
                return e;
            }
            auto e = mk (E::Name, t); e->name = t.s;
            return e;
        }
        if (t.t == T::End) error (t, "the expression is incomplete");
        else error (t, "unexpected '" + (t.t == T::NewLine ? std::string ("end of line") : t.s) + "'");
        return nullptr;
    }
};

//==============================================================================
// Code generation
struct Gen
{
    Program& prog;
    std::vector<Diagnostic>& diags;
    std::vector<Instr>* code = nullptr;
    std::vector<int>* lines = nullptr;
    int curLine = 0;
    bool inDraw = false;
    std::map<std::string, int> funcIds;

    Gen (Program& p, std::vector<Diagnostic>& d) : prog (p), diags (d)
    {
        for (size_t i = 0; i < builtinFuncs().size(); ++i) funcIds[builtinFuncs()[i].name] = (int) i;
    }
    void emit (Op o, int a = 0, double k = 0) { code->push_back ({ o, a, k }); if (lines) lines->push_back (curLine); }
    int here() const { return (int) code->size(); }
    void err (const Ex& e, const std::string& m) { diags.push_back ({ e.line, e.col, true, m }); }

    template <class V> static int find (const V& v, const std::string& n) { for (size_t i = 0; i < v.size(); ++i) if (v[i].name == n) return (int) i; return -1; }
    int bufIndex (const std::string& n) const { for (size_t i = 0; i < prog.bufs.size(); ++i) if (prog.bufs[i].name == n) return (int) i; return -1; }
    static int builtinIndex (const std::string& n) { const auto& v = builtinVars(); for (size_t i = 0; i < v.size(); ++i) if (n == v[i].name) return (int) i; return -1; }

    std::string suggest (const std::string& n) const
    {
        std::vector<std::string> cands;
        for (auto& v : prog.ins) cands.push_back (v.name);
        for (auto& v : prog.outs) cands.push_back (v.name);
        for (auto& v : prog.params) cands.push_back (v.name);
        for (auto& v : prog.vars) cands.push_back (v);
        for (auto& v : prog.bufs) cands.push_back (v.name);
        for (auto& v : builtinVars()) cands.push_back (v.name);
        for (auto& v : builtinFuncs()) cands.push_back (v.name);
        std::string best; int bd = 99;
        for (auto& c : cands) if (c != n) if (int d = editDistance (n, c); d < bd) { bd = d; best = c; }
        return bd <= std::max (1, (int) n.size() / 3) ? " - did you mean '" + best + "'?" : "";
    }

    void loadName (const Ex& e)
    {
        const auto& n = e.name;
        if (int i = prog.varIndex (n); i >= 0) { emit (LVAR, i); return; }
        if (int i = find (prog.ins, n); i >= 0) { emit (LIN, i); return; }
        if (int i = find (prog.outs, n); i >= 0) { emit (LOUT, i); return; }
        if (int i = find (prog.params, n); i >= 0) { emit (LPAR, i); return; }
        if (int i = builtinIndex (n); i >= 0) { emit (LBI, i); return; }
        if (inDraw) if (int di = drawFnIndex (n); di >= 0 && drawFuncs()[(size_t) di].args == 0) { emit (CALL, kDrawFnBase + di); return; }
        if (bufIndex (n) >= 0) { err (e, "'" + n + "' is a buffer - use " + n + "[index] or read(" + n + ", position)"); emit (OP_CONST); return; }
        if (funcIds.count (n)) { err (e, "'" + n + "' is a function - call it like " + n + "(...)"); emit (OP_CONST); return; }
        err (e, "unknown name '" + n + "'" + suggest (n));
        emit (OP_CONST);
    }

    void storeName (const Ex& e)        // value on stack stays
    {
        const auto& n = e.name;
        if (int i = prog.varIndex (n); i >= 0) { emit (SVAR, i); return; }
        if (int i = find (prog.outs, n); i >= 0) { emit (SOUT, i); return; }
        if (find (prog.ins, n) >= 0) { err (e, "cannot assign to the input '" + n + "' (copy it into a variable first)"); return; }
        if (find (prog.params, n) >= 0) { err (e, "cannot assign to the parameter '" + n + "' - parameters are read-only"); return; }
        if (builtinIndex (n) >= 0) { err (e, "cannot assign to the built-in '" + n + "'"); return; }
        err (e, "cannot assign to '" + n + "'");
    }

    static Op binOp (const std::string& o)
    {
        static const std::map<std::string, Op> m { { "+", ADD }, { "-", SUB }, { "*", MUL }, { "/", DIV }, { "%", MOD }, { "^", POW },
                                                   { "<", LT }, { ">", GT }, { "<=", LE }, { ">=", GE }, { "==", EQ }, { "!=", NE },
                                                   { "&&", AND }, { "||", OR } };
        auto it = m.find (o);
        return it != m.end() ? it->second : OR;
    }

    void expr (const Ex& e)
    {
        if (e.line > 0) curLine = e.line;
        switch (e.kind)
        {
            case E::Num: emit (OP_CONST, 0, e.k); break;
            case E::Name: loadName (e); break;
            case E::Index:
            {
                const int b = bufIndex (e.name);
                if (b < 0) { err (e, "'" + e.name + "' is not a buffer" + suggest (e.name)); emit (OP_CONST); break; }
                expr (*e.kids[0]); emit (LBUF, b);
                break;
            }
            case E::Unary: expr (*e.kids[0]); emit (e.op == "-" ? NEG : NOT); break;
            case E::Binary: expr (*e.kids[0]); expr (*e.kids[1]); emit (binOp (e.op)); break;
            case E::Ternary:
            {
                expr (*e.kids[0]);
                const int jz = here(); emit (JZ);
                expr (*e.kids[1]);
                const int jmp = here(); emit (JMP);
                (*code)[(size_t) jz].a = here();
                expr (*e.kids[2]);
                (*code)[(size_t) jmp].a = here();
                break;
            }
            case E::Call:
            {
                if (e.name == "cc" && ! funcIds.count ("cc"))       // v38: cc(n) = MIDI controller n (0..127) as 0..1, any channel
                {
                    if (e.kids.size() != 1 || e.kids[0]->kind != E::Num || e.kids[0]->k < 0 || e.kids[0]->k > 127 || e.kids[0]->k != std::floor (e.kids[0]->k))
                    { err (e, "cc() takes one whole number 0..127 - e.g. cc(74)"); emit (OP_CONST); break; }
                    emit (LBI, kBiCC + (int) e.kids[0]->k);
                    break;
                }
                auto it = funcIds.find (e.name);
                if (it == funcIds.end() && drawFnIndex (e.name) >= 0)
                {
                    const int di = drawFnIndex (e.name);
                    const auto& info = drawFuncs()[(size_t) di];
                    if (! inDraw) { err (e, e.name + "() draws on the module's display - use it in the @draw section"); emit (OP_CONST); break; }
                    if ((int) e.kids.size() != info.args)
                    {
                        err (e, e.name + "() takes " + std::to_string (info.args) + " argument" + (info.args == 1 ? "" : "s") + " - " + info.help);
                        emit (OP_CONST); break;
                    }
                    for (auto& k : e.kids) expr (*k);
                    emit (CALL, kDrawFnBase + di);
                    break;
                }
                if (it == funcIds.end())
                {
                    err (e, "unknown function '" + e.name + "'" + suggest (e.name));
                    emit (OP_CONST); break;
                }
                const auto& info = builtinFuncs()[(size_t) it->second];
                if ((int) e.kids.size() != info.args)
                {
                    err (e, e.name + "() takes " + std::to_string (info.args) + " argument" + (info.args == 1 ? "" : "s") + " - " + info.help);
                    emit (OP_CONST); break;
                }
                if (e.name == "len" || e.name == "read")
                {
                    const auto& a0 = *e.kids[0];
                    const int b = a0.kind == E::Name ? bufIndex (a0.name) : -1;
                    if (b < 0) { err (a0, e.name + "() needs a buffer name as its first argument"); emit (OP_CONST); break; }
                    if (e.name == "len") emit (LENBUF, b);
                    else { expr (*e.kids[1]); emit (RBUF, b); }
                    break;
                }
                for (auto& k : e.kids) expr (*k);
                emit (CALL, it->second);
                break;
            }
            case E::Assign:
            {
                const auto& lhs = *e.kids[0];
                const auto& rhs = *e.kids[1];
                const std::string base = e.op == "=" ? "" : e.op.substr (0, 1);
                if (lhs.kind == E::Name)
                {
                    if (! base.empty()) { loadName (lhs); expr (rhs); emit (binOp (base)); }
                    else expr (rhs);
                    storeName (lhs);
                }
                else
                {
                    const int b = bufIndex (lhs.name);
                    if (b < 0) { err (lhs, "'" + lhs.name + "' is not a buffer" + suggest (lhs.name)); emit (OP_CONST); break; }
                    expr (*lhs.kids[0]);
                    if (! base.empty()) { emit (DUP); emit (LBUF, b); expr (rhs); emit (binOp (base)); }
                    else expr (rhs);
                    emit (SBUF, b);
                }
                break;
            }
        }
    }

    void stmt (const St& s)
    {
        if (s.line > 0) curLine = s.line;
        switch (s.kind)
        {
            case S::Empty: break;
            case S::Expr: expr (*s.e); emit (POP); break;
            case S::Block: for (auto& k : s.kids) if (k) stmt (*k); break;
            case S::If:
            {
                expr (*s.e);
                const int jz = here(); emit (JZ);
                if (s.kids[0]) stmt (*s.kids[0]);
                if (s.kids.size() > 1 && s.kids[1])
                {
                    const int jmp = here(); emit (JMP);
                    (*code)[(size_t) jz].a = here();
                    stmt (*s.kids[1]);
                    (*code)[(size_t) jmp].a = here();
                }
                else (*code)[(size_t) jz].a = here();
                break;
            }
            case S::While:
            {
                const int top = here();
                expr (*s.e);
                const int jz = here(); emit (JZ);
                if (s.kids[0]) stmt (*s.kids[0]);
                emit (JMP, top);
                (*code)[(size_t) jz].a = here();
                break;
            }
            case S::For:
            {
                if (s.e) { expr (*s.e); emit (POP); }
                const int top = here();
                int jz = -1;
                if (s.e2) { expr (*s.e2); jz = here(); emit (JZ); }
                if (s.kids[0]) stmt (*s.kids[0]);
                if (s.e3) { expr (*s.e3); emit (POP); }
                emit (JMP, top);
                if (jz >= 0) (*code)[(size_t) jz].a = here();
                break;
            }
        }
    }
};

void collectAssigned (const Ex& e, std::vector<std::pair<std::string, const Ex*>>& out)
{
    if (e.kind == E::Assign && e.kids[0]->kind == E::Name) out.push_back ({ e.kids[0]->name, e.kids[0].get() });
    for (auto& k : e.kids) if (k) collectAssigned (*k, out);
}
void collectAssigned (const St& s, std::vector<std::pair<std::string, const Ex*>>& out)
{
    for (auto* e : { s.e.get(), s.e2.get(), s.e3.get() }) if (e) collectAssigned (*e, out);
    for (auto& k : s.kids) if (k) collectAssigned (*k, out);
}
} // namespace

//==============================================================================
std::shared_ptr<Program> compile (const std::string& source)
{
    auto prog = std::make_shared<Program>();
    auto toks = lex (source, prog->diags);
    Parser ps (std::move (toks), prog->diags, *prog);
    ps.parseAll();

    // duplicate names
    {
        std::map<std::string, int> seen;
        auto chk = [&] (const std::string& n, int line, const char* what)
        {
            if (seen.count (n)) prog->diags.push_back ({ line, 1, true, std::string ("the name '") + n + "' is used twice (" + what + ")" });
            seen[n] = line;
        };
        for (auto& d : prog->ins) chk (d.name, d.line, "input");
        for (auto& d : prog->outs) chk (d.name, d.line, "output");
        for (auto& d : prog->params) chk (d.name, d.line, "parameter");
        for (auto& v : prog->vars) chk (v, 0, "variable");
        for (auto& b : prog->bufs) chk (b.name, 0, "buffer");
    }
    if (prog->outs.empty()) prog->diags.push_back ({ 1, 1, false, "no outputs declared - add e.g. 'out audio Out'" });
    if (prog->params.size() > 64) prog->diags.push_back ({ prog->params[64].line, 1, true, "at most 64 parameters" });

    // auto-declare variables that are assigned but never declared
    std::vector<std::pair<std::string, const Ex*>> assigned;
    for (auto* sec : { &ps.init, &ps.block, &ps.sample }) for (auto& s : *sec) if (s) collectAssigned (*s, assigned);
    const size_t firstDrawAssigned = assigned.size();
    for (auto& s : ps.draw) if (s) collectAssigned (*s, assigned);
    prog->varDraw.resize (prog->vars.size(), uint8_t{0});
    Gen gen (*prog, prog->diags);
    for (auto& [n, ex] : assigned)
    {
        if (prog->varIndex (n) >= 0) continue;
        bool known = false;
        for (auto& d : prog->ins) known |= d.name == n;
        for (auto& d : prog->outs) known |= d.name == n;
        for (auto& d : prog->params) known |= d.name == n;
        known |= Gen::builtinIndex (n) >= 0;
        if (! known)
        {
            prog->vars.push_back (n); prog->varInit.push_back (0);
            // assigned only in @draw -> a display variable (kept between frames)
            bool onlyDraw = true;
            for (size_t k = 0; k < firstDrawAssigned; ++k) if (assigned[k].first == n) { onlyDraw = false; break; }
            prog->varDraw.push_back (onlyDraw ? 1 : 0);
        }
    }
    prog->varDraw.resize (prog->vars.size(), uint8_t{0});

    gen.code = &prog->initCode;   gen.lines = &prog->initLines;   for (auto& s : ps.init)   if (s) gen.stmt (*s);  gen.emit (HALT);
    gen.code = &prog->blockCode;  gen.lines = &prog->blockLines;  for (auto& s : ps.block)  if (s) gen.stmt (*s);  gen.emit (HALT);
    gen.code = &prog->sampleCode; gen.lines = &prog->sampleLines; for (auto& s : ps.sample) if (s) gen.stmt (*s);  gen.emit (HALT);
    gen.inDraw = true;
    gen.code = &prog->drawCode;   gen.lines = &prog->drawLines;   for (auto& s : ps.draw)   if (s) gen.stmt (*s);  gen.emit (HALT);
    gen.inDraw = false;

    // ui names must exist
    for (auto& u : prog->ui)
    {
        auto exists = [&] (const std::string& n, bool paramOnly)
        {
            for (auto& d : prog->params) if (d.name == n) return true;
            if (paramOnly) return false;
            for (auto& d : prog->ins) if (d.name == n) return true;
            for (auto& d : prog->outs) if (d.name == n) return true;
            return prog->varIndex (n) >= 0;
        };
        const bool paramOnly = u.kind == "knob" || u.kind == "slider" || u.kind == "vslider" || u.kind == "toggle" || u.kind == "xy" || u.kind == "button"
                            || u.kind == "dropdown" || u.kind == "number" || u.kind == "wheel" || u.kind == "pad";
        if (u.kind == "display" || u.kind == "keyboard" || u.kind == "wavedraw") continue;
        // v38: macroN / Module.Param point outside the module - resolved by the Panel when the controls are placed
        if (u.kind != "label" && ! exists (u.a, paramOnly) && isOutsideUiTarget (u.a, kNumMacros))
        {
            if (u.kind == "xy" && ! exists (u.b, true) && ! isOutsideUiTarget (u.b, kNumMacros))
                prog->diags.push_back ({ u.line, 1, true, "ui xy: '" + u.b + "' is not a parameter" + gen.suggest (u.b) });
            continue;
        }
        if (u.kind != "label" && ! exists (u.a, paramOnly) && ! paramOnly && Gen::builtinIndex (u.a) >= 0)
            prog->diags.push_back ({ u.line, 1, true, "ui " + u.kind + ": '" + u.a + "' is a built-in value and cannot be shown directly - copy it into a variable (var shown; ... shown = " + u.a + ";) and show that" });
        else if (u.kind != "label" && ! exists (u.a, paramOnly))
            prog->diags.push_back ({ u.line, 1, true, "ui " + u.kind + ": '" + u.a + "' is not a " + (paramOnly ? "parameter" : "variable, input, output or parameter") + gen.suggest (u.a) });
        if (u.kind == "xy" && ! exists (u.b, true) && ! isOutsideUiTarget (u.b, kNumMacros))
            prog->diags.push_back ({ u.line, 1, true, "ui xy: '" + u.b + "' is not a parameter" + gen.suggest (u.b) });
    }
    std::stable_sort (prog->diags.begin(), prog->diags.end(), [] (const Diagnostic& a, const Diagnostic& b) { return a.line < b.line; });
    if (prog->ok()) prog->fastSample = translateFast (*prog, prog->sampleCode);
    if (prog->ok() && prog->fastSample.ok && prog->optimize)                  // v46: live optimizer (verified, or not used)
        prog->fastSample = optimizeFast (*prog, prog->fastSample, prog->opt);
    return prog;
}

//==============================================================================
void State::reset (const Program& p)
{
    tableVersion = 0xffffffffu;
    vars.assign (p.varInit.begin(), p.varInit.end());
    if (bufs.size() != p.bufs.size()) bufs.resize (p.bufs.size());
    for (size_t i = 0; i < p.bufs.size(); ++i) bufs[i].assign ((size_t) p.bufs[i].size, 0.0f);
    for (auto& o : out) o = 0;
    bufPtr.resize (bufs.size()); bufLen.resize (bufs.size());
    for (size_t i = 0; i < bufs.size(); ++i) { bufPtr[i] = bufs[i].data(); bufLen[i] = (int) bufs[i].size(); }
}

// v16.9 drawing: the target of the @draw code running on this thread (null elsewhere: draw calls do nothing)
struct DrawState { draw::Target* t = nullptr; uint32_t col = 0xffffffffu; float textSize = 11.0f; };
static thread_local DrawState tlsDraw;

static double drawCall (int k, const double* a) noexcept
{
    auto& d = tlsDraw;
    if (d.t == nullptr) return 0.0;
    auto& t = *d.t;
    const auto f = [] (double v) { return std::isfinite (v) ? (float) std::clamp (v, -1.0e6, 1.0e6) : 0.0f; };
    switch (k)
    {
        case 0: draw::push (t, draw::Clear, draw::rgba (f (a[0]), f (a[1]), f (a[2]), 1.0f)); break;
        case 1: d.col = draw::rgba (f (a[0]), f (a[1]), f (a[2]), f (a[3])); break;
        case 2: d.col = draw::hsv (f (a[0]), f (a[1]), f (a[2]), f (a[3])); break;
        case 3: draw::push (t, draw::Line, d.col, f (a[0]), f (a[1]), f (a[2]), f (a[3])); break;
        case 4: draw::push (t, draw::Rect, d.col, f (a[0]), f (a[1]), f (a[2]), f (a[3])); break;
        case 5: draw::push (t, draw::FillRect, d.col, f (a[0]), f (a[1]), f (a[2]), f (a[3])); break;
        case 6: draw::push (t, draw::FillRoundRect, d.col, f (a[0]), f (a[1]), f (a[2]), f (a[3]), 4.0f); break;
        case 7: draw::push (t, draw::Ellipse, d.col, f (a[0]) - f (a[2]), f (a[1]) - f (a[2]), 2 * f (a[2]), 2 * f (a[2])); break;
        case 8: draw::push (t, draw::FillEllipse, d.col, f (a[0]) - f (a[2]), f (a[1]) - f (a[2]), 2 * f (a[2]), 2 * f (a[2])); break;
        case 9: draw::push (t, draw::Thickness, d.col, f (a[0])); break;
        case 10: draw::push (t, draw::MoveTo, d.col, f (a[0]), f (a[1])); break;
        case 11: draw::push (t, draw::LineTo, d.col, f (a[0]), f (a[1])); break;
        case 12: draw::push (t, draw::ClosePath, d.col); break;
        case 13: draw::push (t, draw::StrokePath, d.col); break;
        case 14: draw::push (t, draw::FillPath, d.col); break;
        case 15: draw::push (t, draw::Number, d.col, f (a[0]), f (a[1]), d.textSize, f (a[2])); break;
        case 16: d.textSize = std::clamp (f (a[0]), 5.0f, 96.0f); break;
        case 17: return draw::sampleArray (t.wave, t.waveSize, f (a[0]));
        case 18: return draw::sampleArray (t.spectrum, t.spectrumSize, f (a[0]));
        case 19: draw::requestParam (t, (int) std::lround (f (a[0])), f (a[1])); break;
        case 20: return t.width;  case 21: return t.height;
        case 22: return t.mouseX; case 23: return t.mouseY;
        case 24: return t.mouseDown; case 25: return t.mouseClicked;
        case 26: return t.dt;
        default: break;
    }
    return 0.0;
}

static inline double callFn (int id, const double* a, uint32_t& rng) noexcept
{
    if (id >= kDrawFnBase) return drawCall (id - kDrawFnBase, a);
    switch (id)
    {
        case 0: return std::sin (a[0]);   case 1: return std::cos (a[0]);   case 2: return std::tan (a[0]);
        case 3: return std::asin (std::clamp (a[0], -1.0, 1.0)); case 4: return std::acos (std::clamp (a[0], -1.0, 1.0));
        case 5: return std::atan (a[0]);  case 6: return std::atan2 (a[0], a[1]);
        case 7: return std::sinh (std::clamp (a[0], -50.0, 50.0)); case 8: return std::cosh (std::clamp (a[0], -50.0, 50.0)); case 9: return std::tanh (a[0]);
        case 10: return std::exp (std::min (a[0], 80.0)); case 11: return std::exp2 (std::min (a[0], 100.0));
        case 12: return a[0] > 0 ? std::log (a[0]) : -1000.0; case 13: return a[0] > 0 ? std::log2 (a[0]) : -1000.0; case 14: return a[0] > 0 ? std::log10 (a[0]) : -1000.0;
        case 15: return a[0] > 0 ? std::sqrt (a[0]) : 0.0; case 16: return std::abs (a[0]);
        case 17: return std::floor (a[0]); case 18: return std::ceil (a[0]); case 19: return std::round (a[0]);
        case 20: return a[0] - std::floor (a[0]); case 21: return (double) ((a[0] > 0) - (a[0] < 0));
        case 22: return std::min (a[0], a[1]); case 23: return std::max (a[0], a[1]);
        case 24: return std::clamp (a[0], std::min (a[1], a[2]), std::max (a[1], a[2]));
        case 25: return a[0] + (a[1] - a[0]) * a[2];
        case 26: { const double r = std::pow (a[0], a[1]); return std::isfinite (r) ? r : 0.0; }
        case 27: return checkedRemainder (a[0], a[1]);
        case 28: return a[0] - std::floor (a[0]);
        case 29: { const double z = a[0] * 0.25 + 0.25; return 4.0 * std::abs (z - std::floor (z + 0.5)) - 1.0; }
        case 30: { const double y = std::clamp (a[0], -1.5, 1.5); return y - y * y * y * (4.0 / 27.0); }
        case 31: { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (double) rng / 2147483648.0 - 1.0; }
        case 32: return 440.0 * std::exp2 ((a[0] - 69.0) / 12.0);
        case 33: return 69.0 + 12.0 * std::log2 (std::max (a[0], 1.0e-6) / 440.0);
        case 34: return std::pow (10.0, a[0] / 20.0);
        case 35: return 20.0 * std::log10 (std::max (std::abs (a[0]), 1.0e-9));
        case 36: return a[1] >= a[0] ? 1.0 : 0.0;
        case 37: { const double t = std::clamp ((a[2] - a[0]) / (a[1] - a[0] == 0 ? 1e-9 : a[1] - a[0]), 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
        case 38: return 2.0 * (a[0] - std::floor (a[0])) - 1.0;
        case 39: { const double f = a[0] - std::floor (a[0]); return 1.0 - 4.0 * std::abs (f - 0.5); }
        case 40: return (a[0] - std::floor (a[0])) < 0.5 ? 1.0 : -1.0;
        case 41: return (a[0] - std::floor (a[0])) < a[1] ? 1.0 : -1.0;
        case 42: return std::clamp (a[0], -1.0, 1.0);
        default: return 0.0;
    }
}

bool runDraw (const Program& p, State& s, const Env& env, draw::Target& t) noexcept
{
    if (p.drawCode.size() <= 1) return true;
    tlsDraw = DrawState {};
    tlsDraw.t = &t;
    const bool ok = run (p.drawCode, s, env);
    tlsDraw.t = nullptr;
    return ok;
}

bool run (const std::vector<Instr>& code, State& s, const Env& env, int loopBudget) noexcept
{
    double st[64];
    int sp = 0;
    int budget = loopBudget;
    const Instr* c = code.data();
    const int n = (int) code.size();
    int pc = 0;
    auto bufAt = [&] (int b, double idx) -> float&
    {
        auto& v = s.bufs[(size_t) b];
        const long sz = (long) v.size();
        long i = idx >= 0.0 && idx < (double) sz ? (long) idx : std::isfinite (idx) ? (long) std::fmod (std::floor (idx), (double) sz) : 0; if (i < 0) i += sz;
        return v[(size_t) i];
    };
    while (pc < n)
    {
        const Instr& in = c[pc++];
        switch (in.op)
        {
            case OP_CONST: st[sp++] = in.k; break;
            case LVAR:  st[sp++] = s.vars[(size_t) in.a]; break;
            case SVAR:  s.vars[(size_t) in.a] = st[sp - 1]; break;
            case LIN:   st[sp++] = env.in[in.a]; break;
            case LOUT:  st[sp++] = s.out[in.a]; break;
            case SOUT:  s.out[in.a] = st[sp - 1]; break;
            case LPAR:  st[sp++] = env.params[in.a]; break;
            case LBI:   st[sp++] = env.bi[in.a]; break;
            case LBUF:  st[sp - 1] = bufAt (in.a, st[sp - 1]); break;
            case SBUF:  { const double v = st[--sp]; const double idx = st[--sp]; bufAt (in.a, idx) = checkedBufferValue (v); st[sp++] = v; break; }
            case LENBUF: st[sp++] = (double) s.bufs[(size_t) in.a].size(); break;
            case RBUF:
            {
                const double pos = st[sp - 1];
                const double f = std::floor (pos);
                const double t = pos - f;
                st[sp - 1] = (double) bufAt (in.a, f) * (1.0 - t) + (double) bufAt (in.a, f + 1.0) * t;
                break;
            }
            case ADD: --sp; st[sp - 1] += st[sp]; break;
            case SUB: --sp; st[sp - 1] -= st[sp]; break;
            case MUL: --sp; st[sp - 1] *= st[sp]; break;
            case DIV: --sp; st[sp - 1] = checkedDivide (st[sp - 1], st[sp]); break;
            case MOD: --sp; st[sp - 1] = checkedRemainder (st[sp - 1], st[sp]); break;
            case POW: { --sp; const double r = std::pow (st[sp - 1], st[sp]); st[sp - 1] = std::isfinite (r) ? r : 0.0; break; }
            case NEG: st[sp - 1] = -st[sp - 1]; break;
            case NOT: st[sp - 1] = st[sp - 1] == 0 ? 1.0 : 0.0; break;
            case LT: --sp; st[sp - 1] = st[sp - 1] <  st[sp] ? 1.0 : 0.0; break;
            case GT: --sp; st[sp - 1] = st[sp - 1] >  st[sp] ? 1.0 : 0.0; break;
            case LE: --sp; st[sp - 1] = st[sp - 1] <= st[sp] ? 1.0 : 0.0; break;
            case GE: --sp; st[sp - 1] = st[sp - 1] >= st[sp] ? 1.0 : 0.0; break;
            case EQ: --sp; st[sp - 1] = st[sp - 1] == st[sp] ? 1.0 : 0.0; break;
            case NE: --sp; st[sp - 1] = st[sp - 1] != st[sp] ? 1.0 : 0.0; break;
            case AND: --sp; st[sp - 1] = (st[sp - 1] != 0 && st[sp] != 0) ? 1.0 : 0.0; break;
            case OR:  --sp; st[sp - 1] = (st[sp - 1] != 0 || st[sp] != 0) ? 1.0 : 0.0; break;
            case CALL:
            {
                const int na = fnArgs (in.a);
                sp -= na;
                const double r = callFn (in.a, st + sp, s.rng);
                st[sp++] = r;
                break;
            }
            case JMP: if (in.a < pc && --budget <= 0) return false; pc = in.a; break;
            case JZ:  if (st[--sp] == 0) pc = in.a; break;
            case POP: --sp; break;
            case DUP: st[sp] = st[sp - 1]; ++sp; break;
            case SWAP: std::swap (st[sp - 1], st[sp - 2]); break;
            case HALT: return true;
        }
        if (sp > 60) return false;      // runaway expression depth (cannot happen with valid code)
    }
    return true;
}

//==============================================================================
// Runtime check
void CheckReport::add (int line, const std::string& m)
{
    // one report per line and kind of problem (the numbers in the message differ from sample to sample)
    auto key = [] (const std::string& t) { std::string k; for (char c : t) if (! std::isdigit ((unsigned char) c) && c != '.' && c != '-' && c != '+' && c != 'e') k += c; return k; };
    const auto mk = key (m);
    for (auto& i : issues) if (i.line == line && key (i.message) == mk) return;
    if (issues.size() < 12) issues.push_back ({ line, m });
}

bool runChecked (const std::vector<Instr>& code, const std::vector<int>& lines, const Program& prog, State& s, const Env& env, CheckReport& rep)
{
    double st[64];
    int sp = 0, budget = realtimeLoopBudget;
    const int n = (int) code.size();
    int pc = 0;
    auto lineOf = [&] (int at) { return at >= 0 && at < (int) lines.size() ? lines[(size_t) at] : 0; };
    auto num = [] (double v) { char b[48]; std::snprintf (b, sizeof (b), "%.4g", v); return std::string (b); };
    auto bufAt = [&] (int b, double idx) -> float&
    {
        auto& v = s.bufs[(size_t) b];
        const long sz = (long) v.size();
        long i = idx >= 0.0 && idx < (double) sz ? (long) idx : std::isfinite (idx) ? (long) std::fmod (std::floor (idx), (double) sz) : 0; if (i < 0) i += sz;
        return v[(size_t) i];
    };
    auto store = [&] (const std::string& name, double v, int at)
    {
        if (! std::isfinite (v)) rep.add (lineOf (at), "'" + name + "' became " + (std::isnan (v) ? "NaN" : "infinite") + " - the value ran away (unstable feedback, or a division by a tiny number?)");
        else if (std::abs (v) > 1.0e6) rep.add (lineOf (at), "'" + name + "' grew to " + num (v) + " - the value is running away (feedback above 1, missing damping?)");
    };
    while (pc < n)
    {
        const int at = pc;
        const Instr& in = code[(size_t) pc++];
        switch (in.op)
        {
            case OP_CONST: st[sp++] = in.k; break;
            case LVAR:  st[sp++] = s.vars[(size_t) in.a]; break;
            case SVAR:  s.vars[(size_t) in.a] = st[sp - 1]; store (prog.vars[(size_t) in.a], st[sp - 1], at); break;
            case LIN:   st[sp++] = env.in[in.a]; break;
            case LOUT:  st[sp++] = s.out[in.a]; break;
            case SOUT:
                s.out[in.a] = st[sp - 1];
                if (! std::isfinite (st[sp - 1])) rep.add (lineOf (at), "output '" + prog.outs[(size_t) in.a].name + "' is " + (std::isnan (st[sp - 1]) ? "NaN" : "infinite") + " (it is muted in the patch)");
                else if (std::abs (st[sp - 1]) > 64.0 && prog.outs[(size_t) in.a].kind == PortKind::Audio) rep.add (lineOf (at), "output '" + prog.outs[(size_t) in.a].name + "' reaches " + num (st[sp - 1]) + " - far above full scale (1.0)");
                break;
            case LPAR:  st[sp++] = env.params[in.a]; break;
            case LBI:   st[sp++] = env.bi[in.a]; break;
            case LBUF:  st[sp - 1] = bufAt (in.a, st[sp - 1]); break;
            case SBUF:
            {
                const double v = st[--sp]; const double idx = st[--sp];
                if (! std::isfinite (v)) rep.add (lineOf (at), "writing " + std::string (std::isnan (v) ? "NaN" : "Inf") + " into buffer '" + prog.bufs[(size_t) in.a].name + "'");
                bufAt (in.a, idx) = checkedBufferValue (v); st[sp++] = v; break;
            }
            case LENBUF: st[sp++] = (double) s.bufs[(size_t) in.a].size(); break;
            case RBUF:
            {
                const double pos = st[sp - 1], f = std::floor (pos), t = pos - f;
                st[sp - 1] = (double) bufAt (in.a, f) * (1.0 - t) + (double) bufAt (in.a, f + 1.0) * t;
                break;
            }
            case ADD: --sp; st[sp - 1] += st[sp]; break;
            case SUB: --sp; st[sp - 1] -= st[sp]; break;
            case MUL: --sp; st[sp - 1] *= st[sp]; break;
            case DIV:
                --sp;
                if (st[sp] == 0) { rep.add (lineOf (at), "division by zero - the result is replaced by 0 (guard it, e.g. x / max(d, 0.000001))"); st[sp - 1] = 0.0; }
                else st[sp - 1] = checkedDivide (st[sp - 1], st[sp]);
                break;
            case MOD:
                --sp;
                if (st[sp] == 0) { rep.add (lineOf (at), "modulo by zero ( % 0 ) - the result is replaced by 0"); st[sp - 1] = 0.0; }
                else st[sp - 1] = checkedRemainder (st[sp - 1], st[sp]);
                break;
            case POW:
            {
                --sp;
                const double r = std::pow (st[sp - 1], st[sp]);
                if (! std::isfinite (r)) rep.add (lineOf (at), "pow(" + num (st[sp - 1]) + ", " + num (st[sp]) + ") has no real result - replaced by 0 (negative base with a fractional exponent?)");
                st[sp - 1] = std::isfinite (r) ? r : 0.0; break;
            }
            case NEG: st[sp - 1] = -st[sp - 1]; break;
            case NOT: st[sp - 1] = st[sp - 1] == 0 ? 1.0 : 0.0; break;
            case LT: --sp; st[sp - 1] = st[sp - 1] <  st[sp] ? 1.0 : 0.0; break;
            case GT: --sp; st[sp - 1] = st[sp - 1] >  st[sp] ? 1.0 : 0.0; break;
            case LE: --sp; st[sp - 1] = st[sp - 1] <= st[sp] ? 1.0 : 0.0; break;
            case GE: --sp; st[sp - 1] = st[sp - 1] >= st[sp] ? 1.0 : 0.0; break;
            case EQ: --sp; st[sp - 1] = st[sp - 1] == st[sp] ? 1.0 : 0.0; break;
            case NE: --sp; st[sp - 1] = st[sp - 1] != st[sp] ? 1.0 : 0.0; break;
            case AND: --sp; st[sp - 1] = (st[sp - 1] != 0 && st[sp] != 0) ? 1.0 : 0.0; break;
            case OR:  --sp; st[sp - 1] = (st[sp - 1] != 0 || st[sp] != 0) ? 1.0 : 0.0; break;
            case CALL:
            {
                const int na = fnArgs (in.a);
                sp -= na;
                const double* a = st + sp;
                const std::string fn = in.a >= kDrawFnBase ? drawFuncs()[(size_t) (in.a - kDrawFnBase)].name : builtinFuncs()[(size_t) in.a].name;
                switch (in.a)
                {
                    case 3: case 4: if (std::abs (a[0]) > 1.0) rep.add (lineOf (at), fn + "(" + num (a[0]) + ") is outside -1..1 - the argument is clamped"); break;
                    case 7: case 8: if (std::abs (a[0]) > 50.0) rep.add (lineOf (at), fn + "(" + num (a[0]) + ") is too large - the argument is clamped to +-50"); break;
                    case 10: if (a[0] > 80.0) rep.add (lineOf (at), "exp(" + num (a[0]) + ") overflows - the argument is clamped to 80"); break;
                    case 12: case 13: case 14: if (a[0] <= 0.0) rep.add (lineOf (at), fn + "(" + num (a[0]) + ") - the logarithm of zero or a negative number is undefined, the result is -1000"); break;
                    case 15: if (a[0] < 0.0) rep.add (lineOf (at), "sqrt(" + num (a[0]) + ") - square root of a negative number, the result is 0 (use sqrt(abs(x))?)"); break;
                    case 2: if (std::abs (std::cos (a[0])) < 1.0e-6) rep.add (lineOf (at), "tan(" + num (a[0]) + ") is near its pole (pi/2) - the result is huge"); break;
                    default: break;
                }
                const double r = callFn (in.a, a, s.rng);
                if (! std::isfinite (r)) rep.add (lineOf (at), fn + "(...) returned " + (std::isnan (r) ? "NaN" : "Inf"));
                st[sp++] = r;
                break;
            }
            case JMP:
                if (in.a < pc && --budget <= 0)
                {
                    rep.add (lineOf (at), "real-time loop budget exceeded - reduce the loop count or move work off the audio thread");
                    return false;
                }
                pc = in.a; break;
            case JZ:  if (st[--sp] == 0) pc = in.a; break;
            case POP: --sp; break;
            case DUP: st[sp] = st[sp - 1]; ++sp; break;
            case SWAP: std::swap (st[sp - 1], st[sp - 2]); break;
            case HALT: return true;
        }
        if (sp > 60) return false;
    }
    return true;
}

CheckReport checkRuntime (const Program& prog, double sampleRate, int samples)
{
    CheckReport rep;
    if (! prog.ok()) return rep;
    State s; s.reset (prog);
    std::vector<double> params (std::max<size_t> (1, prog.params.size())), ins (16, 0.0);
    for (size_t i = 0; i < prog.params.size(); ++i) params[i] = prog.params[i].defV;
    Env env; env.params = params.data(); env.in = ins.data();
    // built-ins: sample rate, a playing note (A3), gate on, transport stopped
    const auto& bv = builtinVars();
    auto setBi = [&] (const char* name, double v) { for (size_t i = 0; i < bv.size() && i < (size_t) kBiSlots; ++i) if (std::string (bv[i].name) == name) env.bi[i] = v; };
    setBi ("srate", sampleRate); setBi ("nyquist", sampleRate * 0.5); setBi ("pi", 3.141592653589793); setBi ("twopi", 6.283185307179586);
    setBi ("e", 2.718281828459045); setBi ("pitch", 57); setBi ("freq", 220.0); setBi ("gate", 1); setBi ("vel", 0.8);
    setBi ("bpm", 120); setBi ("ch", 0); setBi ("voice", 0); setBi ("blocksize", 64);
    run (prog.initCode, s, env);
    runChecked (prog.initCode, prog.initLines, prog, s, env, rep);
    for (int i = 0; i < samples; ++i)
    {
        if (i % 64 == 0 && ! runChecked (prog.blockCode, prog.blockLines, prog, s, env, rep)) break;
        // inputs: a 220 Hz sine for audio, a slow -1..1 sweep for modulation, gate on, the note pitch
        for (size_t k = 0; k < prog.ins.size() && k < 16; ++k)
        {
            const auto kind = prog.ins[k].kind;
            ins[k] = kind == PortKind::Audio ? 0.8 * std::sin (6.283185307 * 220.0 * i / sampleRate)
                   : kind == PortKind::Gate ? (i < samples * 3 / 4 ? 1.0 : 0.0)
                   : kind == PortKind::Pitch ? 57.0
                   : std::sin (6.283185307 * 0.7 * i / sampleRate * 10.0);
        }
        setBi ("time", i / sampleRate);
        if (! runChecked (prog.sampleCode, prog.sampleLines, prog, s, env, rep)) break;
    }
    return rep;
}

//==============================================================================
// Register translation of stack bytecode
static double foldBin (Op op, double a, double b) noexcept
{
    switch (op)
    {
        case ADD: return a + b;  case SUB: return a - b;  case MUL: return a * b;
        case DIV: return checkedDivide (a, b);
        case MOD: return checkedRemainder (a, b);
        case POW: { const double r = std::pow (a, b); return std::isfinite (r) ? r : 0.0; }
        case LT: return a < b ? 1.0 : 0.0;  case GT: return a > b ? 1.0 : 0.0;
        case LE: return a <= b ? 1.0 : 0.0; case GE: return a >= b ? 1.0 : 0.0;
        case EQ: return a == b ? 1.0 : 0.0; case NE: return a != b ? 1.0 : 0.0;
        case AND: return (a != 0 && b != 0) ? 1.0 : 0.0; case OR: return (a != 0 || b != 0) ? 1.0 : 0.0;
        default: return 0.0;
    }
}

FastCode translateFast (const Program& p, const std::vector<Instr>& code)
{
    FastCode f;
    const int n = (int) code.size();
    if (n == 0) return f;
    // register layout: [consts][vars][outs 16][params 65][builtins kBiSlots][ins 16][scratch][temps]
    std::vector<double> consts;
    // constants are only known after translation: collect them in a map first, lay out at the end
    std::vector<int> constUse;            // placeholder ids < 0 are resolved later
    const int nVars = (int) p.vars.size();
    // provisional bases (consts appended later: we offset every non-const register by the final const count)
    const int varBase = 0, outBase = nVars, parBase = outBase + 16, biBase = parBase + 65, inBase = biBase + kBiSlots, scratch = inBase + 16, tmpBase = scratch + 1;
    // constant registers are encoded as negative numbers: -(1 + const index)
    auto constReg = [&] (double k) -> int
    {
        for (size_t i = 0; i < consts.size(); ++i) if (consts[i] == k && std::signbit (consts[i]) == std::signbit (k)) return -(1 + (int) i);
        consts.push_back (k);
        return -(int) consts.size();
    };
    auto isConst = [] (int r) { return r < 0; };
    auto constVal = [&] (int r) { return consts[(size_t) (-1 - r)]; };

    // leaders: jump targets
    std::vector<char> leader ((size_t) n + 1, char{0});
    for (int i = 0; i < n; ++i) if (code[(size_t) i].op == JMP || code[(size_t) i].op == JZ) { if (code[(size_t) i].a < 0 || code[(size_t) i].a > n) return f; leader[(size_t) code[(size_t) i].a] = 1; }
    std::vector<int> depthAt ((size_t) n + 1, -1);
    std::vector<int> newPc ((size_t) n + 1, -1);
    std::vector<std::pair<size_t, int>> patches;     // (rins index, old target)
    std::vector<RIns> out;
    std::vector<int> vs;                              // virtual stack: register per stack slot
    int maxDepth = 0;
    bool reachable = true;
    auto T = [&] (int pos) { return tmpBase + pos; };
    auto emit = [&] (RIns r) { out.push_back (r); };
    auto mov = [&] (int d, int a) { if (d != a) { RIns r; r.op = R_MOV; r.d = d; r.a = a; emit (r); } };
    auto flush = [&]()
    {
        for (size_t k = 0; k < vs.size(); ++k) if (vs[k] != T ((int) k)) { mov (T ((int) k), vs[k]); vs[k] = T ((int) k); }
    };
    auto materializeRefs = [&] (int reg, size_t exceptTop)
    {
        for (size_t k = 0; k < vs.size(); ++k)
            if (vs[k] == reg && k != exceptTop) { mov (T ((int) k), reg); vs[k] = T ((int) k); }
    };
    for (int pc = 0; pc < n; ++pc)
    {
        if (leader[(size_t) pc])
        {
            if (reachable) { flush(); if (depthAt[(size_t) pc] >= 0 && depthAt[(size_t) pc] != (int) vs.size()) return f; depthAt[(size_t) pc] = (int) vs.size(); }
            if (depthAt[(size_t) pc] < 0) return f;
            vs.clear(); for (int k = 0; k < depthAt[(size_t) pc]; ++k) vs.push_back (T (k));
            reachable = true;
        }
        newPc[(size_t) pc] = (int) out.size();
        if (! reachable) continue;      // dead code after a jump
        const Instr& in = code[(size_t) pc];
        const int top = (int) vs.size() - 1;
        switch (in.op)
        {
            case OP_CONST: vs.push_back (constReg (in.k)); break;
            case LVAR:  vs.push_back (varBase + in.a); break;
            case LIN:   vs.push_back (inBase + in.a); break;
            case LOUT:  vs.push_back (outBase + in.a); break;
            case LPAR:  vs.push_back (parBase + in.a); break;
            case LBI:   vs.push_back (biBase + in.a); break;
            case SVAR: case SOUT:
            {
                if (top < 0) return f;
                const int dst = (in.op == SVAR ? varBase : outBase) + in.a;
                materializeRefs (dst, (size_t) top);
                mov (dst, vs[(size_t) top]);
                break;
            }
            case ADD: case SUB: case MUL: case DIV: case MOD: case POW: case LT: case GT: case LE: case GE: case EQ: case NE: case AND: case OR:
            {
                if (top < 1) return f;
                const int b = vs.back(); vs.pop_back();
                const int a = vs.back(); vs.pop_back();
                if (isConst (a) && isConst (b)) { vs.push_back (constReg (foldBin (in.op, constVal (a), constVal (b)))); break; }
                static const ROp map[] = { R_ADD, R_SUB, R_MUL, R_DIV, R_MOD, R_POW };
                RIns r;
                switch (in.op)
                {
                    case ADD: case SUB: case MUL: case DIV: case MOD: case POW: r.op = map[in.op - ADD]; break;
                    case LT: r.op = R_LT; break; case GT: r.op = R_GT; break; case LE: r.op = R_LE; break; case GE: r.op = R_GE; break;
                    case EQ: r.op = R_EQ; break; case NE: r.op = R_NE; break; case AND: r.op = R_AND; break; default: r.op = R_OR; break;
                }
                r.d = T ((int) vs.size()); r.a = a; r.b = b;
                emit (r); vs.push_back (r.d);
                break;
            }
            case NEG: case NOT:
            {
                if (top < 0) return f;
                const int a = vs.back(); vs.pop_back();
                if (isConst (a)) { const double v = constVal (a); vs.push_back (constReg (in.op == NEG ? -v : (v == 0 ? 1.0 : 0.0))); break; }
                RIns r; r.op = in.op == NEG ? R_NEG : R_NOT; r.d = T ((int) vs.size()); r.a = a; emit (r); vs.push_back (r.d);
                break;
            }
            case CALL:
            {
                if (in.a >= kDrawFnBase) return f;
                const int na = builtinFuncs()[(size_t) in.a].args;
                if (na > 3 || (int) vs.size() < na) return f;
                RIns r; r.op = R_CALL; r.x = in.a;
                int args[3] = { 0, 0, 0 };
                for (int k = na - 1; k >= 0; --k) { args[k] = vs.back(); vs.pop_back(); }
                r.a = args[0]; r.b = args[1]; r.c = args[2];
                r.d = T ((int) vs.size()); emit (r); vs.push_back (r.d);
                break;
            }
            case LBUF: case RBUF:
            {
                if (top < 0) return f;
                const int a = vs.back(); vs.pop_back();
                RIns r; r.op = in.op == LBUF ? R_LBUF : R_RBUF; r.x = in.a; r.a = a; r.d = T ((int) vs.size()); emit (r); vs.push_back (r.d);
                break;
            }
            case SBUF:
            {
                if (top < 1) return f;
                const int v = vs.back(); vs.pop_back();
                const int idx = vs.back(); vs.pop_back();
                RIns r; r.op = R_SBUF; r.x = in.a; r.a = idx; r.b = v; emit (r);
                vs.push_back (v);
                break;
            }
            case LENBUF: { RIns r; r.op = R_LEN; r.x = in.a; r.d = T ((int) vs.size()); emit (r); vs.push_back (r.d); break; }
            case POP: if (top < 0) return f; vs.pop_back(); break;
            case DUP: if (top < 0) return f; vs.push_back (vs.back()); break;
            case SWAP:
            {
                if (top < 1) return f;
                const size_t k = vs.size() - 2;
                const int a = vs[k], b = vs[k + 1];
                mov (scratch, a); mov (T ((int) k), b); mov (T ((int) k + 1), scratch);
                vs[k] = T ((int) k); vs[k + 1] = T ((int) k + 1);
                break;
            }
            case JMP:
            {
                flush();
                if (depthAt[(size_t) in.a] >= 0 && depthAt[(size_t) in.a] != (int) vs.size()) return f;
                depthAt[(size_t) in.a] = (int) vs.size();
                RIns r; r.op = R_JMP; r.x = in.a; r.a = in.a <= pc ? 1 : 0;      // a = backward (runaway budget)
                patches.push_back ({ out.size(), in.a }); emit (r);
                reachable = false;
                break;
            }
            case JZ:
            {
                if (top < 0) return f;
                const int cnd = vs.back(); vs.pop_back();
                // the condition register may be a temp at the current top: keep it out of the flush
                int c2 = cnd;
                if (c2 >= tmpBase && c2 - tmpBase < (int) vs.size()) { mov (scratch, c2); c2 = scratch; }
                flush();
                if (depthAt[(size_t) in.a] >= 0 && depthAt[(size_t) in.a] != (int) vs.size()) return f;
                depthAt[(size_t) in.a] = (int) vs.size();
                RIns r; r.op = R_JZ; r.a = c2; r.x = in.a;
                patches.push_back ({ out.size(), in.a }); emit (r);
                break;
            }
            case HALT: { RIns r; r.op = R_HALT; emit (r); reachable = false; break; }
            default: return f;
        }
        maxDepth = std::max (maxDepth, (int) vs.size());
        if (vs.size() > 60) return f;
    }
    newPc[(size_t) n] = (int) out.size();
    { RIns r; r.op = R_HALT; out.push_back (r); }
    for (auto& [i, t] : patches) { if (newPc[(size_t) t] < 0) return f; out[i].x = newPc[(size_t) t]; }
    // final layout: constants first, everything else shifted by their count
    const int nc = (int) consts.size();
    auto fix = [&] (int& r) { r = r < 0 ? (-1 - r) : r + nc; };
    for (auto& r : out)
    {
        switch (r.op)
        {
            case R_JMP: case R_HALT: break;
            case R_JZ: fix (r.a); break;
            case R_LEN: fix (r.d); break;
            case R_SBUF: fix (r.a); fix (r.b); break;
            case R_LBUF: case R_RBUF: case R_MOV: case R_NEG: case R_NOT: fix (r.d); fix (r.a); break;
            case R_CALL: fix (r.d); fix (r.a); fix (r.b); fix (r.c); break;
            default: fix (r.d); fix (r.a); fix (r.b); break;
        }
    }
    f.code = std::move (out);
    f.consts = std::move (consts);
    f.varBase = varBase + nc; f.outBase = outBase + nc; f.parBase = parBase + nc; f.biBase = biBase + nc; f.inBase = inBase + nc;
    f.tmpBase = tmpBase + nc; f.nRegs = f.tmpBase + maxDepth + 2;
    f.ok = true;
    return f;
}

static bool runRIns (const RIns* c, double* R, State& s) noexcept;
bool runFast (const FastCode& f, double* R, State& s) noexcept { return runRIns (f.code.data(), R, s); }
void runPre (const FastCode& f, double* R, State& s) noexcept
{
    for (auto& [r, v] : f.preInit) R[r] = v;
    if (! f.pre.empty()) runRIns (f.pre.data(), R, s);
}
static bool runRIns (const RIns* c, double* R, State& s) noexcept
{
    int pc = 0, budget = realtimeLoopBudget;
    auto bufAt = [&] (int b, double idx) -> float&
    {
        auto& v = s.bufs[(size_t) b];
        const long sz = (long) v.size();
        long i = idx >= 0.0 && idx < (double) sz ? (long) idx : std::isfinite (idx) ? (long) std::fmod (std::floor (idx), (double) sz) : 0; if (i < 0) i += sz;
        return v[(size_t) i];
    };
    for (;;)
    {
        const RIns& in = c[pc++];
        switch (in.op)
        {
            case R_MOV: R[in.d] = R[in.a]; break;
            case R_ADD: R[in.d] = R[in.a] + R[in.b]; break;
            case R_SUB: R[in.d] = R[in.a] - R[in.b]; break;
            case R_MUL: R[in.d] = R[in.a] * R[in.b]; break;
            case R_DIV: R[in.d] = checkedDivide (R[in.a], R[in.b]); break;
            case R_MOD: R[in.d] = checkedRemainder (R[in.a], R[in.b]); break;
            case R_POW: { const double r = std::pow (R[in.a], R[in.b]); R[in.d] = std::isfinite (r) ? r : 0.0; break; }
            case R_NEG: R[in.d] = -R[in.a]; break;
            case R_NOT: R[in.d] = R[in.a] == 0 ? 1.0 : 0.0; break;
            case R_LT: R[in.d] = R[in.a] <  R[in.b] ? 1.0 : 0.0; break;
            case R_GT: R[in.d] = R[in.a] >  R[in.b] ? 1.0 : 0.0; break;
            case R_LE: R[in.d] = R[in.a] <= R[in.b] ? 1.0 : 0.0; break;
            case R_GE: R[in.d] = R[in.a] >= R[in.b] ? 1.0 : 0.0; break;
            case R_EQ: R[in.d] = R[in.a] == R[in.b] ? 1.0 : 0.0; break;
            case R_NE: R[in.d] = R[in.a] != R[in.b] ? 1.0 : 0.0; break;
            case R_AND: R[in.d] = (R[in.a] != 0 && R[in.b] != 0) ? 1.0 : 0.0; break;
            case R_OR:  R[in.d] = (R[in.a] != 0 || R[in.b] != 0) ? 1.0 : 0.0; break;
            case R_CALL: { const double a3[3] = { R[in.a], R[in.b], R[in.c] }; R[in.d] = callFn (in.x, a3, s.rng); break; }
            case R_LBUF: R[in.d] = bufAt (in.x, R[in.a]); break;
            case R_RBUF:
            {
                const double pos = R[in.a];
                const double fl = std::floor (pos), t = pos - fl;
                R[in.d] = (double) bufAt (in.x, fl) * (1.0 - t) + (double) bufAt (in.x, fl + 1.0) * t;
                break;
            }
            case R_SBUF: bufAt (in.x, R[in.a]) = checkedBufferValue (R[in.b]); break;
            case R_LEN: R[in.d] = (double) s.bufs[(size_t) in.x].size(); break;
            case R_JMP: if (in.a && --budget <= 0) return false; pc = in.x; break;
            case R_JZ: if (R[in.a] == 0) pc = in.x; break;
            case R_HALT: return true;
        }
    }
}

//==============================================================================
// Native code generation
double nativeCallFn (int id, const double* a, uint32_t* rng) { return callFn (id, a, *rng); }

std::string generateCpp (const FastCode& f)
{
    // the built-ins, generated from callFn above (identical formulas -> identical results)
    static const char* const kNativeFnBodies[43] = {
        "{ return std::sin (x0); }",
        "{ return std::cos (x0); }",
        "{ return std::tan (x0); }",
        "{ return std::asin (std::clamp (x0, -1.0, 1.0)); }",
        "{ return std::acos (std::clamp (x0, -1.0, 1.0)); }",
        "{ return std::atan (x0); }",
        "{ return std::atan2 (x0, x1); }",
        "{ return std::sinh (std::clamp (x0, -50.0, 50.0)); }",
        "{ return std::cosh (std::clamp (x0, -50.0, 50.0)); }",
        "{ return std::tanh (x0); }",
        "{ return std::exp (std::min (x0, 80.0)); }",
        "{ return std::exp2 (std::min (x0, 100.0)); }",
        "{ return x0 > 0 ? std::log (x0) : -1000.0; }",
        "{ return x0 > 0 ? std::log2 (x0) : -1000.0; }",
        "{ return x0 > 0 ? std::log10 (x0) : -1000.0; }",
        "{ return x0 > 0 ? std::sqrt (x0) : 0.0; }",
        "{ return std::abs (x0); }",
        "{ return std::floor (x0); }",
        "{ return std::ceil (x0); }",
        "{ return std::round (x0); }",
        "{ return x0 - std::floor (x0); }",
        "{ return (double) ((x0 > 0) - (x0 < 0)); }",
        "{ return std::min (x0, x1); }",
        "{ return std::max (x0, x1); }",
        "{ return std::clamp (x0, std::min (x1, x2), std::max (x1, x2)); }",
        "{ return x0 + (x1 - x0) * x2; }",
        "{ const double r = std::pow (x0, x1); return std::isfinite (r) ? r : 0.0; }",
        "{ return checkedRemainder (x0, x1); }",
        "{ return x0 - std::floor (x0); }",
        "{ const double z = x0 * 0.25 + 0.25; return 4.0 * std::abs (z - std::floor (z + 0.5)) - 1.0; }",
        "{ const double y = std::clamp (x0, -1.5, 1.5); return y - y * y * y * (4.0 / 27.0); }",
        "{ (*rng) ^= (*rng) << 13; (*rng) ^= (*rng) >> 17; (*rng) ^= (*rng) << 5; return (double) (*rng) / 2147483648.0 - 1.0; }",
        "{ return 440.0 * std::exp2 ((x0 - 69.0) / 12.0); }",
        "{ return 69.0 + 12.0 * std::log2 (std::max (x0, 1.0e-6) / 440.0); }",
        "{ return std::pow (10.0, x0 / 20.0); }",
        "{ return 20.0 * std::log10 (std::max (std::abs (x0), 1.0e-9)); }",
        "{ return x1 >= x0 ? 1.0 : 0.0; }",
        "{ const double t = std::clamp ((x2 - x0) / (x1 - x0 == 0 ? 1e-9 : x1 - x0), 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }",
        "{ return 2.0 * (x0 - std::floor (x0)) - 1.0; }",
        "{ const double f = x0 - std::floor (x0); return 1.0 - 4.0 * std::abs (f - 0.5); }",
        "{ return (x0 - std::floor (x0)) < 0.5 ? 1.0 : -1.0; }",
        "{ return (x0 - std::floor (x0)) < x1 ? 1.0 : -1.0; }",
        "{ return std::clamp (x0, -1.0, 1.0); }",
    };
    std::string o;
    char buf[160];
    auto lit = [&] (double v) { std::snprintf (buf, sizeof (buf), "%a", v); std::string r (buf); if (r == "inf") r = "INFINITY"; else if (r == "-inf") r = "-INFINITY"; else if (r == "nan" || r == "-nan") r = "NAN"; return r; };
    const int nc = (int) f.consts.size();
    // registers: constants become literals, temporaries become locals, everything else lives in R
    auto reg = [&] (int r) -> std::string
    {
        if (r < nc) return "(" + lit (f.consts[(size_t) r]) + ")";
        if (r >= f.tmpBase - 1) return "t" + std::to_string (r - (f.tmpBase - 1));      // scratch + temps
        return "R[" + std::to_string (r) + "]";
    };
    int nLocals = 1;
    for (auto& in : f.code) for (int r : { in.d, in.a, in.b, in.c }) if (r >= f.tmpBase - 1) nLocals = std::max (nLocals, r - (f.tmpBase - 1) + 1);
    std::vector<char> target (f.code.size() + 1, char{0});
    for (auto& in : f.code) if (in.op == R_JMP || in.op == R_JZ) target[(size_t) in.x] = 1;
    o += "// generated by Open Grid from a Code node\n#include <cmath>\n#include <cstdint>\n#include <algorithm>\n";
    o += "static inline double checkedDivide (double numerator, double divisor) noexcept { if (!std::isfinite (numerator) || !std::isfinite (divisor) || std::abs (divisor) < 1e-30) return 0.0; const double q = numerator / divisor; return std::isfinite (q) ? q : 0.0; }\n";
    o += "static inline double checkedRemainder (double a, double b) noexcept { return std::isfinite (a) && std::isfinite (b) && std::abs (b) >= 1e-30 ? std::fmod (a, b) : 0.0; }\nstatic inline float checkedBufferValue (double x) noexcept { return std::isfinite (x) ? static_cast<float> (std::clamp (x, -1.0e6, 1.0e6)) : 0.0f; }\n";
    o += "struct NativeCtx { float* const* bufs; const int* bufLen; uint32_t* rng; double (*fn) (int, const double*, uint32_t*); };\n";
    o += "#if defined(_WIN32)\n#define SGX extern \"C\" __declspec(dllexport)\n#else\n#define SGX extern \"C\" __attribute__((visibility(\"default\")))\n#endif\n";
    o += "static inline float& bufAt (const NativeCtx* c, int b, double idx) { const long sz = (long) c->bufLen[b]; long i = idx >= 0.0 && idx < (double) sz ? (long) idx : std::isfinite (idx) ? (long) std::fmod (std::floor (idx), (double) sz) : 0; if (i < 0) i += sz; return c->bufs[b][i]; }\n";
    {
        std::vector<char> used (64, char{0});
        for (auto& in : f.code) if (in.op == R_CALL && in.x >= 0 && in.x < 43) used[(size_t) in.x] = 1;
        for (int k = 0; k < 43; ++k)
            if (used[(size_t) k])
                o += "static inline double fn" + std::to_string (k) + " (double x0, double x1, double x2, uint32_t* rng) { (void) x0; (void) x1; (void) x2; (void) rng; "
                     + std::string (kNativeFnBodies[k]) + " }\n";
    }
    o += "SGX int sg_abi() { return 1; }\n";
    o += "SGX int sg_sample (double* R, const NativeCtx* c)\n{\n    int budget = "
        + std::to_string (realtimeLoopBudget) + ";\n    (void) budget; (void) c;\n";
    o += "    double ";
    for (int k = 0; k < nLocals; ++k) o += (k ? ", t" : "t") + std::to_string (k) + " = 0";
    o += ";\n";
    for (size_t pc = 0; pc < f.code.size(); ++pc)
    {
        const auto& in = f.code[pc];
        if (target[pc]) o += "L" + std::to_string (pc) + ":\n";
        const std::string d = reg (in.d), a = reg (in.a), b = reg (in.b), cc = reg (in.c);
        auto bin = [&] (const char* op) { o += "    " + d + " = " + a + " " + op + " " + b + ";\n"; };
        auto cmp = [&] (const char* op) { o += "    " + d + " = (" + a + " " + op + " " + b + ") ? 1.0 : 0.0;\n"; };
        switch (in.op)
        {
            case R_MOV: o += "    " + d + " = " + a + ";\n"; break;
            case R_ADD: bin ("+"); break;
            case R_SUB: bin ("-"); break;
            case R_MUL: bin ("*"); break;
            case R_DIV: o += "    " + d + " = checkedDivide (" + a + ", " + b + ");\n"; break;
            case R_MOD: o += "    " + d + " = checkedRemainder (" + a + ", " + b + ");\n"; break;
            case R_POW: o += "    { const double r = std::pow (" + a + ", " + b + "); " + d + " = std::isfinite (r) ? r : 0.0; }\n"; break;
            case R_NEG: o += "    " + d + " = -" + a + ";\n"; break;
            case R_NOT: o += "    " + d + " = " + a + " == 0 ? 1.0 : 0.0;\n"; break;
            case R_LT: cmp ("<"); break;  case R_GT: cmp (">"); break;  case R_LE: cmp ("<="); break;
            case R_GE: cmp (">="); break; case R_EQ: cmp ("=="); break; case R_NE: cmp ("!="); break;
            case R_AND: o += "    " + d + " = (" + a + " != 0 && " + b + " != 0) ? 1.0 : 0.0;\n"; break;
            case R_OR:  o += "    " + d + " = (" + a + " != 0 || " + b + " != 0) ? 1.0 : 0.0;\n"; break;
            case R_CALL:
                if (in.x >= 0 && in.x < 43) o += "    " + d + " = fn" + std::to_string (in.x) + " (" + a + ", " + b + ", " + cc + ", c->rng);\n";
                else o += "    { const double args[3] = { " + a + ", " + b + ", " + cc + " }; " + d + " = c->fn (" + std::to_string (in.x) + ", args, c->rng); }\n";
                break;
            case R_LBUF: o += "    " + d + " = bufAt (c, " + std::to_string (in.x) + ", " + a + ");\n"; break;
            case R_RBUF: o += "    { const double pos = " + a + "; const double fl = std::floor (pos), t = pos - fl; " + d + " = (double) bufAt (c, "
                              + std::to_string (in.x) + ", fl) * (1.0 - t) + (double) bufAt (c, " + std::to_string (in.x) + ", fl + 1.0) * t; }\n"; break;
            case R_SBUF: o += "    bufAt (c, " + std::to_string (in.x) + ", " + a + ") = checkedBufferValue (" + b + ");\n"; break;
            case R_LEN: o += "    " + d + " = (double) c->bufLen[" + std::to_string (in.x) + "];\n"; break;
            case R_JMP: o += std::string (in.a ? "    if (--budget <= 0) return 0;\n" : "") + "    goto L" + std::to_string (in.x) + ";\n"; break;
            case R_JZ: o += "    if (" + a + " == 0) goto L" + std::to_string (in.x) + ";\n"; break;
            case R_HALT: o += "    return 1;\n"; break;
        }
    }
    if (target[f.code.size()]) o += "L" + std::to_string (f.code.size()) + ":\n";
    o += "    return 1;\n}\n";
    return o;
}
} // namespace sg::script


//==============================================================================
// v46 live optimizer
namespace sg::script
{
namespace
{
// operand fields of a register instruction
struct Fields { int src[3]; int nSrc = 0; int* dst = nullptr; };
inline void fields (RIns& in, int*& a, int*& b, int*& c, int*& d, int& nSrc)
{
    a = b = c = d = nullptr; nSrc = 0;
    switch (in.op)
    {
        case R_JMP: case R_HALT: return;
        case R_JZ: a = &in.a; nSrc = 1; return;
        case R_LEN: d = &in.d; return;
        case R_SBUF: a = &in.a; b = &in.b; nSrc = 2; return;
        case R_LBUF: case R_RBUF: case R_MOV: case R_NEG: case R_NOT: d = &in.d; a = &in.a; nSrc = 1; return;
        case R_CALL:
        {
            d = &in.d;
            const int na = in.x >= 0 && in.x < (int) builtinFuncs().size() ? builtinFuncs()[(size_t) in.x].args : 3;
            nSrc = std::clamp (na, 0, 3); a = &in.a; b = &in.b; c = &in.c;
            return;
        }
        default: d = &in.d; a = &in.a; b = &in.b; nSrc = 2; return;
    }
}
inline bool pureCall (int x)
{
    if (x < 0 || x >= (int) builtinFuncs().size() || x >= 43) return false;
    const std::string n = builtinFuncs()[(size_t) x].name;
    return n != "noise" && n != "len" && n != "read";
}
inline bool pureOp (const RIns& in)
{
    switch (in.op)
    {
        case R_ADD: case R_SUB: case R_MUL: case R_DIV: case R_MOD: case R_POW: case R_NEG: case R_NOT: case R_LT: case R_GT:
        case R_LE: case R_GE: case R_EQ: case R_NE: case R_AND: case R_OR: return true;
        case R_CALL: return pureCall (in.x);
        default: return false;
    }
}
inline double opCost (const RIns& in)
{
    switch (in.op)
    {
        case R_CALL: return 8.0;
        case R_DIV: case R_MOD: return 4.0;
        case R_POW: return 10.0;
        case R_HALT: return 0.0;
        default: return 1.0;
    }
}
inline double cost (const std::vector<RIns>& c) { double s = 0; for (auto& i : c) s += opCost (i); return s; }
} // namespace

FastCode optimizeFast (const Program& p, const FastCode& f0, OptReport& rep)
{
    rep = OptReport(); rep.tried = true;
    FastCode f = f0;
    const int n = (int) f.code.size();
    rep.before = n - 1; rep.costBefore = cost (f.code);
    const int nc = (int) f.consts.size();
    const int scratch = f.tmpBase - 1;
    constexpr int kH = 1 << 20;                     // placeholder ids of hoisted registers
    auto isTemp = [&] (int r) { return r >= scratch && r < kH; };
    auto isInv = [&] (int r)
    {
        if (r >= kH) return true;
        if (r < nc) return true;
        if (r >= f.parBase && r < f.parBase + 65) return true;
        if (r >= f.biBase && r < f.biBase + kBiSlots && r != f.biBase + 14 && r != f.biBase + 15) return true;
        return false;
    };
    // basic blocks
    std::vector<char> leader ((size_t) n + 1, char{0});
    leader[0] = 1;
    for (int i = 0; i < n; ++i)
        if (f.code[(size_t) i].op == R_JMP || f.code[(size_t) i].op == R_JZ) { leader[(size_t) f.code[(size_t) i].x] = 1; leader[(size_t) i + 1] = 1; }
    std::vector<RIns> pre;
    std::vector<std::pair<int, double>> preInit;
    int nH = 0;
    auto newH = [&] { return kH + nH++; };
    // common subexpressions among the hoisted operations
    auto findPre = [&] (const RIns& r) -> int
    {
        for (auto& q : pre) if (q.op == r.op && q.a == r.a && q.b == r.b && q.c == r.c && q.x == r.x) return q.d;
        return -1;
    };
    // Keep guarded division and power intact. Arithmetic strength reduction can
    // otherwise turn their overflow fallback into a nonfinite multiply.
    // Loop-invariant code motion + copy propagation, block by block.
    std::map<int, int> alias;
    for (int pc = 0; pc < n; ++pc)
    {
        if (leader[(size_t) pc]) alias.clear();
        auto& in = f.code[(size_t) pc];
        int *a, *b, *c, *d; int ns;
        fields (in, a, b, c, d, ns);
        int* srcs[3] = { a, b, c };
        for (int k = 0; k < ns; ++k) if (srcs[k] && isTemp (*srcs[k])) if (auto it = alias.find (*srcs[k]); it != alias.end()) *srcs[k] = it->second;
        bool inv = pureOp (in);
        for (int k = 0; k < ns && inv; ++k) inv = srcs[k] && isInv (*srcs[k]);
        if (inv && d != nullptr)
        {
            RIns h = in; h.d = -1;
            int hr = findPre (h);
            if (hr < 0) { hr = newH(); h.d = hr; pre.push_back (h); ++rep.hoisted; }
            const int dst = *d;
            in = RIns(); in.op = R_MOV; in.d = dst; in.a = hr;
            if (isTemp (dst)) alias[dst] = hr; else alias.erase (dst);
        }
        else if (in.op == R_MOV && d && isTemp (*d) && isInv (in.a)) alias[*d] = in.a;
        else if (d != nullptr)
        {
            alias.erase (*d);
        }
        if (in.op == R_JMP || in.op == R_JZ) alias.clear();
    }
    // 3. dead temporaries: liveness over the blocks, then remove pure writes nobody reads
    std::vector<char> dead ((size_t) n, char{0});
    for (int round = 0; round < 4; ++round)
    {
        // block boundaries
        std::vector<int> starts; for (int i = 0; i < n; ++i) if (leader[(size_t) i]) starts.push_back (i);
        const int nb = (int) starts.size();
        auto blockOf = [&] (int pc) { return (int) (std::upper_bound (starts.begin(), starts.end(), pc) - starts.begin()) - 1; };
        const int nT = f.nRegs - scratch + 2;
        std::vector<std::vector<char>> liveIn ((size_t) nb, std::vector<char> ((size_t) nT, char{0}));
        auto ti = [&] (int r) { return r - scratch; };
        bool changed = true;
        int guard = 0;
        while (changed && ++guard < 100)
        {
            changed = false;
            for (int bI = nb - 1; bI >= 0; --bI)
            {
                const int s0 = starts[(size_t) bI], s1 = bI + 1 < nb ? starts[(size_t) bI + 1] : n;
                std::vector<char> live ((size_t) nT, char{0});
                // successors
                const auto& last = f.code[(size_t) s1 - 1];
                auto addSucc = [&] (int tgt) { if (tgt >= 0 && tgt < n) { const auto& li = liveIn[(size_t) blockOf (tgt)]; for (int k = 0; k < nT; ++k) live[(size_t) k] |= li[(size_t) k]; } };
                if (last.op == R_JMP) addSucc (last.x);
                else if (last.op == R_JZ) { addSucc (last.x); addSucc (s1); }
                else if (last.op != R_HALT) addSucc (s1);
                for (int pc = s1 - 1; pc >= s0; --pc)
                {
                    if (dead[(size_t) pc]) continue;
                    auto in = f.code[(size_t) pc];
                    int *a, *b, *c, *d; int ns; fields (in, a, b, c, d, ns);
                    if (d && isTemp (*d)) live[(size_t) ti (*d)] = 0;
                    int* srcs[3] = { a, b, c };
                    for (int k = 0; k < ns; ++k) if (srcs[k] && isTemp (*srcs[k])) live[(size_t) ti (*srcs[k])] = 1;
                }
                if (live != liveIn[(size_t) bI]) { liveIn[(size_t) bI] = live; changed = true; }
            }
        }
        // remove
        int removedNow = 0;
        for (int bI = 0; bI < nb; ++bI)
        {
            const int s0 = starts[(size_t) bI], s1 = bI + 1 < nb ? starts[(size_t) bI + 1] : n;
            std::vector<char> live ((size_t) nT, char{0});
            const auto& last = f.code[(size_t) s1 - 1];
            auto addSucc = [&] (int tgt) { if (tgt >= 0 && tgt < n) { const auto& li = liveIn[(size_t) blockOf (tgt)]; for (int k = 0; k < nT; ++k) live[(size_t) k] |= li[(size_t) k]; } };
            if (last.op == R_JMP) addSucc (last.x);
            else if (last.op == R_JZ) { addSucc (last.x); addSucc (s1); }
            else if (last.op != R_HALT) addSucc (s1);
            for (int pc = s1 - 1; pc >= s0; --pc)
            {
                if (dead[(size_t) pc]) continue;
                auto in = f.code[(size_t) pc];
                int *a, *b, *c, *d; int ns; fields (in, a, b, c, d, ns);
                const bool removable = (pureOp (in) || in.op == R_MOV) && d && isTemp (*d) && ! live[(size_t) ti (*d)];
                if (removable) { dead[(size_t) pc] = 1; ++removedNow; continue; }
                if (d && isTemp (*d)) live[(size_t) ti (*d)] = 0;
                int* srcs[3] = { a, b, c };
                for (int k = 0; k < ns; ++k) if (srcs[k] && isTemp (*srcs[k])) live[(size_t) ti (*srcs[k])] = 1;
            }
        }
        rep.removed += removedNow;
        if (removedNow == 0) break;
    }
    // MOVs of a register to itself
    for (int pc = 0; pc < n; ++pc) if (f.code[(size_t) pc].op == R_MOV && f.code[(size_t) pc].d == f.code[(size_t) pc].a) dead[(size_t) pc] = 1;
    // 4. compact (jump targets move to the next surviving instruction) and lay out the hoisted registers
    std::vector<int> newIdx ((size_t) n + 1, 0);
    {
        int k = 0;
        for (int pc = 0; pc < n; ++pc) { newIdx[(size_t) pc] = k; if (! dead[(size_t) pc]) ++k; }
        newIdx[(size_t) n] = k;
    }
    std::vector<RIns> code;
    for (int pc = 0; pc < n; ++pc)
        if (! dead[(size_t) pc])
        {
            auto in = f.code[(size_t) pc];
            if (in.op == R_JMP || in.op == R_JZ) in.x = newIdx[(size_t) in.x];
            code.push_back (in);
        }
    const int H = nH;
    auto remap = [&] (int& r) { if (r >= kH) r = scratch + (r - kH); else if (r >= scratch) r += H; };
    auto remapAll = [&] (RIns& in)
    {
        int *a, *b, *c, *d; int ns; fields (in, a, b, c, d, ns);
        if (d) remap (*d);
        int* srcs[3] = { a, b, c };
        for (int k = 0; k < ns; ++k) if (srcs[k]) remap (*srcs[k]);
        if (in.op == R_CALL) { remap (in.a); remap (in.b); remap (in.c); }      // unused call slots stay valid registers
    };
    // unused call operand slots may hold any register; remap them all consistently (only once)
    for (auto& in : code)
    {
        if (in.op == R_CALL)
        {
            for (int* r : { &in.d, &in.a, &in.b, &in.c }) remap (*r);
        }
        else remapAll (in);
    }
    for (auto& in : pre)
    {
        if (in.op == R_CALL) { for (int* r : { &in.d, &in.a, &in.b, &in.c }) remap (*r); }
        else remapAll (in);
    }
    for (auto& [r, v] : preInit) { int x = r; remap (x); r = x; }
    { RIns h; h.op = R_HALT; pre.push_back (h); }
    FastCode o = f;
    o.code = std::move (code);
    o.pre = std::move (pre);
    o.preInit = std::move (preInit);
    o.tmpBase = f.tmpBase + H; o.nRegs = f.nRegs + H;
    rep.after = (int) o.code.size() - 1;
    rep.costAfter = cost (o.code);
    if (rep.hoisted + rep.reduced + rep.removed == 0) { rep.note = "nothing to optimise"; return f0; }

    // 5. verification: original and optimised code on the same random knobs, notes and input signals
    State sa, sb; sa.reset (p); sb.reset (p);
    std::vector<double> Ra ((size_t) f0.nRegs, 0.0), Rb ((size_t) o.nRegs, 0.0);
    for (size_t k = 0; k < sa.vars.size(); ++k) { Ra[(size_t) f0.varBase + k] = sa.vars[k]; Rb[(size_t) o.varBase + k] = sb.vars[k]; }   // the declared start values
    uint32_t rnd = 0x9e3779b9u;
    auto urand = [&rnd] { rnd = rnd * 1664525u + 1013904223u; return (double) (rnd >> 8) * (1.0 / 16777216.0); };
    double worst = 0;
    bool ok = true;
    double tA = 0, tB = 0;
    for (int blk = 0; blk < 48 && ok; ++blk)
    {
        // a new knob setting every 8 blocks
        if (blk % 8 == 0)
            for (size_t k = 0; k < p.params.size() && k < 65; ++k)
            {
                const auto& ps = p.params[k];
                double v = ps.minV + (ps.maxV - ps.minV) * urand();
                if (! ps.choices.empty()) v = std::floor (urand() * (double) ps.choices.size());
                Ra[(size_t) (f0.parBase + (int) k)] = Rb[(size_t) (o.parBase + (int) k)] = v;
            }
        double bi[kBiSlots] {};
        bi[0] = 48000.0; bi[1] = 3.141592653589793; bi[2] = 6.283185307179586; bi[5] = 48.0 + 24.0 * urand(); bi[6] = 440.0 * std::exp2 ((bi[5] - 69.0) / 12.0);
        bi[7] = blk % 16 < 12 ? 1.0 : 0.0; bi[8] = 0.8; bi[13] = 120.0; bi[16] = 1.0; bi[17] = 24000.0; bi[18] = 2.718281828459045; bi[19] = 64.0;
        for (int k = 0; k < kBiSlots; ++k) { Ra[(size_t) (f0.biBase + k)] = bi[k]; Rb[(size_t) (o.biBase + k)] = bi[k]; }
        std::copy (f0.consts.begin(), f0.consts.end(), Ra.begin());
        std::copy (o.consts.begin(), o.consts.end(), Rb.begin());
        runPre (o, Rb.data(), sb);
        for (int i = 0; i < 64 && ok; ++i)
        {
            const double tm = (blk * 64 + i) / 48000.0;
            Ra[(size_t) (f0.biBase + 14)] = Rb[(size_t) (o.biBase + 14)] = tm * 2.0;
            Ra[(size_t) (f0.biBase + 15)] = Rb[(size_t) (o.biBase + 15)] = tm;
            for (int k = 0; k < 16; ++k)
            {
                const double x = std::sin (6.283185307179586 * (110.0 * (k + 1)) * tm) * 0.5 + (urand() - 0.5) * 0.2;
                Ra[(size_t) (f0.inBase + k)] = Rb[(size_t) (o.inBase + k)] = x;
            }
            const bool ra = runFast (f0, Ra.data(), sa), rb = runFast (o, Rb.data(), sb);
            if (ra != rb) { ok = false; rep.note = "loop behaviour differs"; break; }
            // every output and variable must match
            for (int k = 0; k < 16 && ok; ++k)
            {
                const double x = Ra[(size_t) (f0.outBase + k)], y = Rb[(size_t) (o.outBase + k)];
                if (! (std::isfinite (x) || std::isfinite (y))) continue;
                const double e = std::abs (x - y) / (1.0 + std::abs (x));
                worst = std::max (worst, e);
                if (e > 1.0e-9) { ok = false; char m[96]; std::snprintf (m, sizeof m, "kept the original: output differs by %.1e (order-sensitive code)", e); rep.note = m; }
            }
            for (size_t k = 0; k < p.vars.size() && ok; ++k)
            {
                const double x = Ra[(size_t) f0.varBase + k], y = Rb[(size_t) o.varBase + k];
                if (! (std::isfinite (x) || std::isfinite (y))) continue;
                const double e = std::abs (x - y) / (1.0 + std::abs (x));
                worst = std::max (worst, e);
                if (e > 1.0e-9) { ok = false; char m[96]; std::snprintf (m, sizeof m, "kept the original: state differs by %.1e (chaotic / order-sensitive code)", e); rep.note = m; }
            }
        }
    }
    if (! ok) return f0;
    rep.verified = true;
    // measured speed (a short timing run of both, the same inputs)
    {
        auto timeIt = [&] (const FastCode& fc, std::vector<double>& R, State& s, bool withPre)
        {
            const auto t0 = std::chrono::steady_clock::now();
            for (int blk = 0; blk < 64; ++blk)
            {
                if (withPre) runPre (fc, R.data(), s);
                for (int i = 0; i < 64; ++i) { R[(size_t) (fc.biBase + 15)] = (blk * 64 + i) / 48000.0; runFast (fc, R.data(), s); }
            }
            return std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t0).count() / 4096.0;
        };
        tA = timeIt (f0, Ra, sa, false); tB = timeIt (o, Rb, sb, true);
        tA = std::min (tA, timeIt (f0, Ra, sa, false)); tB = std::min (tB, timeIt (o, Rb, sb, true));
        rep.nsBefore = tA; rep.nsAfter = tB;
    }
    rep.applied = true;
    char buf[200];
    std::snprintf (buf, sizeof buf, "%d -> %d ops per sample, %d moved to once per block, %d simplified, %d removed (max deviation %.1e)",
                   rep.before, rep.after, rep.hoisted, rep.reduced, rep.removed, worst);
    rep.note = buf;
    return o;
}
} // namespace sg::script
