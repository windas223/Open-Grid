// =============================================================================
//  Spectra Grid - C++ Code module (see SGCppNode.h)
// =============================================================================
#include "SGCppNode.h"
#include "SGOscillatorModules.h"

namespace
{
#define SG_POLYADAA_CODE(...) #__VA_ARGS__ "\n"
#define SG_POLYADAA_SIMD(...) "SG_POLYADAA_SIMD(" #__VA_ARGS__ ")\n"
constexpr const char* polyadaaSource =
#include "SGPolyADAAImpl.h"
;
#undef SG_POLYADAA_CODE
#undef SG_POLYADAA_SIMD
}
#include <regex>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

void sgRegisterStaticCppModules();          // SGCppStatic.cpp (empty here, generated in exported plugins)

namespace cpp
{
//==============================================================================
// static registry (exported plugins)
static std::map<uint64_t, const Abi*>& staticMap() { static std::map<uint64_t, const Abi*> m; return m; }
void registerStatic (uint64_t h, const Abi* a) { staticMap()[h] = a; }
const Abi* findStatic (uint64_t h)
{
    static const bool once = (sgRegisterStaticCppModules(), true);
    (void) once;
    auto it = staticMap().find (h);
    return it == staticMap().end() ? nullptr : it->second;
}

std::function<void (std::shared_ptr<Module>)>& buildHook() { static std::function<void (std::shared_ptr<Module>)> h; return h; }
std::function<bool (uint64_t)>& isTrustedHook() { static std::function<bool (uint64_t)> h; return h; }
std::function<void (uint64_t)>& trustHook() { static std::function<void (uint64_t)> h; return h; }

uint64_t sourceHash (const std::string& s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

//==============================================================================
// declaration parser
static bool isIdent (const std::string& s)
{
    if (s.empty() || ! (std::isalpha ((unsigned char) s[0]) || s[0] == '_')) return false;
    for (char c : s) if (! (std::isalnum ((unsigned char) c) || c == '_')) return false;
    static const std::set<std::string> reserved { "int", "float", "double", "for", "if", "else", "while", "return", "class", "struct", "const",
                                                  "auto", "bool", "char", "void", "new", "delete", "this", "static", "switch", "case", "default", "do", "break" };
    return reserved.count (s) == 0;
}

Decl parse (const std::string& srcIn)
{
    Decl d;
    int currentPanelPage = 0;
    // blank out comments and string contents' influence on the scan (keep line / column positions)
    std::string s = srcIn;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') s[i++] = ' '; }
        else if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*')
        { s[i] = s[i + 1] = ' '; i += 2; while (i + 1 < s.size() && ! (s[i] == '*' && s[i + 1] == '/')) { if (s[i] != '\n') s[i] = ' '; ++i; } if (i + 1 < s.size()) s[i] = s[i + 1] = ' '; ++i; }
        else if (s[i] == '"') { ++i; while (i < s.size() && s[i] != '"' && s[i] != '\n') { if (s[i] == '\\') ++i; ++i; } }
    }
    auto lineCol = [&] (size_t pos, int& line, int& col)
    {
        line = 1; col = 1;
        for (size_t i = 0; i < pos && i < s.size(); ++i) { if (s[i] == '\n') { ++line; col = 1; } else ++col; }
    };
    auto err = [&] (size_t pos, const std::string& m, bool error = true) { Diag g; lineCol (pos, g.line, g.col); g.error = error; g.message = m; d.diags.push_back (g); };
    auto num = [&] (const std::string& a, float& out, size_t pos, const char* what) -> bool
    {
        char* end = nullptr; const double v = std::strtod (a.c_str(), &end);
        if (a.empty() || end == a.c_str() || *end != 0) { err (pos, std::string (what) + ": '" + a + "' is not a number"); return false; }
        out = (float) v; return true;
    };
    auto unq = [] (std::string a) { if (a.size() >= 2 && a.front() == '"' && a.back() == '"') a = a.substr (1, a.size() - 2); return a; };

    std::set<std::string> inNames, outNames, parNames;
    size_t pos = 0;
    while ((pos = s.find ("SG_", pos)) != std::string::npos)
    {
        if (pos > 0 && (std::isalnum ((unsigned char) s[pos - 1]) || s[pos - 1] == '_')) { pos += 3; continue; }
        size_t e = pos + 3;
        while (e < s.size() && (std::isalnum ((unsigned char) s[e]) || s[e] == '_')) ++e;
        const std::string cmd = s.substr (pos + 3, e - pos - 3);
        size_t p = e; while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
        std::vector<std::string> args;
        const size_t at = pos;
        if (p < s.size() && s[p] == '(')
        {
            // arguments, with commas inside strings kept (use the original text for strings)
            std::string cur; bool q = false; size_t k = p + 1;
            for (; k < s.size(); ++k)
            {
                const char c = srcIn[k];
                if (c == '"' && (k == 0 || srcIn[k - 1] != '\\')) q = ! q;
                if (! q && c == ')') break;
                if (! q && c == ',') { args.push_back (cur); cur.clear(); continue; }
                if (c == '\n' && ! q) { cur += ' '; continue; }
                cur += c;
            }
            if (k >= s.size()) { err (at, "missing ')' after SG_" + cmd); break; }
            args.push_back (cur);
            for (auto& a : args) { size_t b = a.find_first_not_of (" \t"), f = a.find_last_not_of (" \t"); a = b == std::string::npos ? "" : a.substr (b, f - b + 1); }
            if (args.size() == 1 && args[0].empty()) args.clear();
            e = k + 1;
        }
        pos = e;
        int line = 0, col = 0; lineCol (at, line, col);
        if (cmd == "CATEGORY") continue;          // v16.13: browser category of a saved module - SG_CATEGORY ("Filter")
        if (cmd == "HELP") { if (args.size() != 1) err (at, "SG_HELP (\"description shown in the module browser and Help\")"); else d.help = unq (args[0]); continue; }
        if (cmd == "NAME")
        {
            if (args.size() != 1) { err (at, "SG_NAME (\"Module name\")"); continue; }
            d.name = unq (args[0]); if (d.name.empty()) d.name = "C++";
        }
        else if (cmd == "INPUT" || cmd == "OUTPUT")
        {
            const bool isIn = cmd == "INPUT";
            if (args.size() < 2 || args.size() > (isIn ? 3u : 2u)) { err (at, isIn ? "SG_INPUT (audio | mod | pitch | gate, Name [, default value])" : "SG_OUTPUT (audio | mod | pitch | gate, Name)"); continue; }
            PortDecl pd; pd.kind = args[0]; pd.name = args[1]; pd.line = line;
            if (pd.kind != "audio" && pd.kind != "mod" && pd.kind != "pitch" && pd.kind != "gate") { err (at, "port type must be audio, mod, pitch or gate (got '" + pd.kind + "')"); continue; }
            if (! isIdent (pd.name)) { err (at, "'" + pd.name + "' is not a valid C++ name"); continue; }
            auto& names = isIn ? inNames : outNames;
            if (! names.insert (pd.name).second) { err (at, std::string (isIn ? "input" : "output") + " '" + pd.name + "' is declared twice"); continue; }
            if (args.size() == 3 && ! num (args[2], pd.def, at, "default value")) continue;
            auto& v = isIn ? d.ins : d.outs;
            if (v.size() >= 16) { err (at, "at most 16 inputs and 16 outputs"); continue; }
            v.push_back (pd);
        }
        else if (cmd == "PARAM")
        {
            if (args.size() < 4 || args.size() > 6) { err (at, "SG_PARAM (Name, min, max, default [, \"unit\" [, skew]])"); continue; }
            ParamDecl q; q.name = args[0]; q.line = line;
            if (! isIdent (q.name)) { err (at, "'" + q.name + "' is not a valid C++ name"); continue; }
            if (! num (args[1], q.minV, at, "min") || ! num (args[2], q.maxV, at, "max") || ! num (args[3], q.defV, at, "default")) continue;
            if (q.maxV <= q.minV) { err (at, "max must be larger than min"); continue; }
            if (args.size() >= 5) q.unit = unq (args[4]);
            if (args.size() == 6 && ! num (args[5], q.skew, at, "skew")) continue;
            if (q.skew <= 0) q.skew = 1;
            q.defV = std::clamp (q.defV, q.minV, q.maxV);
            if (! parNames.insert (q.name).second) { err (at, "parameter '" + q.name + "' is declared twice"); continue; }
            d.params.push_back (q);
        }
        else if (cmd == "CHOICE" || cmd == "TOGGLE")
        {
            ParamDecl q; q.line = line;
            if (cmd == "CHOICE")
            {
                if (args.size() < 3) { err (at, "SG_CHOICE (Name, \"first\", \"second\", ...)"); continue; }
                q.name = args[0];
                for (size_t i = 1; i < args.size(); ++i) q.choices.push_back (unq (args[i]));
            }
            else
            {
                if (args.empty() || args.size() > 2) { err (at, "SG_TOGGLE (Name [, 0 or 1])"); continue; }
                q.name = args[0]; q.choices = { "Off", "On" };
                if (args.size() == 2 && ! num (args[1], q.defV, at, "default")) continue;
            }
            if (! isIdent (q.name)) { err (at, "'" + q.name + "' is not a valid C++ name"); continue; }
            if (! parNames.insert (q.name).second) { err (at, "parameter '" + q.name + "' is declared twice"); continue; }
            q.minV = 0; q.maxV = (float) q.choices.size() - 1; q.defV = std::clamp (std::round (q.defV), 0.0f, q.maxV);
            d.params.push_back (q);
        }
        else if (cmd == "DISPLAY")
        {
            float h = 0;
            if (args.size() != 1 || ! num (args[0], h, at, "height")) { if (args.size() != 1) err (at, "SG_DISPLAY (height in pixels, 30 .. 600)"); continue; }
            if (h < 30 || h > 600) { err (at, "SG_DISPLAY height must be 30 .. 600 pixels"); continue; }
            d.displayHeight = (int) h;
        }
        else if (cmd == "PAGE")
        {
            if (args.size() != 1) { err (at, "SG_PAGE (\"Page name\")"); continue; }
            const std::string name = unq (args[0]);
            if (name.empty()) { err (at, "SG_PAGE needs a non-empty name"); continue; }
            auto it = std::find_if (d.ui.begin(), d.ui.end(), [&] (const auto& u) { return u.kind == "__page" && u.text == name; });
            if (it == d.ui.end())
            {
                currentPanelPage = 1;
                for (const auto& u : d.ui) if (u.kind == "__page") ++currentPanelPage;
                d.ui.push_back ({ "__page", {}, {}, name, {}, line, -1, -1, currentPanelPage });
            }
            else currentPanelPage = it->page;
        }
        else if (cmd == "UI")
        {
            // Panel widgets supported by the C++ Code module become normal PanelModel widgets.
            static const std::set<std::string> ok { "knob", "slider", "vslider", "toggle", "button", "dropdown", "number", "wheel", "pad", "xy",
                                                    "meter", "led", "value", "lcd", "scope", "spectrum", "display", "keyboard", "label",
                                                    "group", "image", "tabs", "snapshot", "rect", "line", "triggerpad" };
            if (args.empty() || ! ok.count (args[0])) { err (at, "SG_UI (knob | slider | vslider | toggle | button | dropdown | number | wheel | pad | xy | meter | led | value | lcd | scope | spectrum | display | keyboard | label | group | image | tabs | snapshot | rect | line | triggerpad, name [, name2] [, \"label\"] [, \"tooltip\"] [, style or MIDI note])"); continue; }
            Decl::UiItem u; u.kind = args[0]; u.line = line;
            for (size_t k = 1; k < args.size(); ++k)
            {
                if (! args[k].empty() && args[k][0] == '"')
                {
                    if (u.text.empty()) u.text = unq (args[k]);
                    else if (u.tooltip.empty()) u.tooltip = unq (args[k]);
                    else err (at, "SG_UI accepts a label and one tooltip string");
                }
                else if (! args[k].empty() && (std::isdigit ((unsigned char) args[k][0]) || args[k][0] == '-' || args[k][0] == '+'))
                {
                    char* end = nullptr;
                    const long number = std::strtol (args[k].c_str(), &end, 10);
                    if (end == args[k].c_str() || *end != 0) { err (at, "SG_UI numeric style or MIDI note must be an integer"); continue; }
                    if (u.kind == "triggerpad")
                    {
                        if (u.value < 0) u.value = (int) std::clamp (number, 0l, 127l);
                        else err (at, "triggerpad accepts one MIDI note number; it has no style option");
                    }
                    else u.style = (int) std::clamp (number, 0l, 4l);
                }
                else if (u.a.empty()) u.a = args[k];
                else u.b = args[k];
            }
            if (u.kind == "label" && u.text.empty()) { err (at, "SG_UI (label, \"text\")"); continue; }
            if (u.kind == "triggerpad" && u.value < 0) u.value = 36;
            if (u.kind == "xy" && u.b.empty()) { err (at, "SG_UI (xy, ParamX, ParamY)"); continue; }
            u.page = currentPanelPage;
            d.ui.push_back (u);
        }
        else if (cmd == "MONO") d.mono = true;
        else if (cmd == "STEREO") d.stereo = true;
        else if (cmd == "DC_OFF") d.dcBlock = false;            // v45
        else if (cmd == "DC_ON") d.dcBlock = true;
        else if (cmd == "GLOBAL") d.global = true;
        else err (at, "unknown declaration SG_" + cmd + " (use SG_NAME, SG_INPUT, SG_OUTPUT, SG_PARAM, SG_CHOICE, SG_TOGGLE, SG_MONO, SG_STEREO, SG_GLOBAL, SG_HELP, SG_DC_OFF, SG_DISPLAY, SG_CATEGORY, SG_PAGE, SG_UI)");
        if (d.params.size() > 64) { err (at, "at most 64 parameters"); d.params.resize (64); }
    }
    // v16.9: a draw (const Voice&, Draw&) function gives the module its own animated display
    {
        static const std::regex drawFn (R"(\bdraw\s*\(\s*(const\s+)?Voice\s*&\s*\w*\s*,\s*Draw\s*&)");
        d.hasDraw = std::regex_search (srcIn, drawFn);
        if (d.hasDraw && d.displayHeight == 0) d.displayHeight = 110;
    }
    if (d.outs.empty()) { Diag g; g.line = 1; g.message = "declare at least one output, e.g. SG_OUTPUT (audio, Out)"; d.diags.push_back (g); }
    return d;
}

//==============================================================================
// v16.9: the Draw class the user's draw() gets (plain code: compiled into the user's DLL)
static std::string drawApiSource()
{
    return R"SGD(
struct Draw
{
    ::sg_cpp_draw* d;
    float W, H, time, dt, mouseX, mouseY; bool mouseDown, clicked;
    explicit Draw (::sg_cpp_draw* x) : d (x), W (x->width), H (x->height), time (x->time), dt (x->dt), mouseX (x->mouseX), mouseY (x->mouseY),
                                        mouseDown (x->mouseDown != 0), clicked (x->mouseClicked != 0) {}
    uint32_t col = 0xffffffffu; float textSize = 11.0f;
    static uint32_t pack (float r, float g, float b, float a)
    {
        auto c = [] (float v) { v = v < 0 ? 0 : (v > 1 ? 1 : v); return (uint32_t) (v * 255.0f + 0.5f); };
        return (c (a) << 24) | (c (r) << 16) | (c (g) << 8) | c (b);
    }
    void push (int op, float a0 = 0, float a1 = 0, float a2 = 0, float a3 = 0, float a4 = 0, float a5 = 0, int text = -1)
    {
        if (d->cmds == nullptr || d->numCmds >= d->maxCmds) return;
        auto& c = d->cmds[d->numCmds++];
        c.op = op; c.a[0] = a0; c.a[1] = a1; c.a[2] = a2; c.a[3] = a3; c.a[4] = a4; c.a[5] = a5; c.rgba = col; c.textOff = text;
    }
    // colour
    void color (float r, float g, float b, float a = 1.0f) { col = pack (r, g, b, a); }
    void hsv (float h, float s, float v, float a = 1.0f)
    {
        h -= std::floor (h); s = std::clamp (s, 0.0f, 1.0f); v = std::clamp (v, 0.0f, 1.0f);
        const float hh = h * 6.0f; const int i = (int) hh; const float f = hh - (float) i;
        const float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
        const float rgb[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
        col = pack (rgb[i % 6][0], rgb[i % 6][1], rgb[i % 6][2], a);
    }
    // shapes (pixels, 0,0 = top left)
    void clear (float r, float g, float b) { const uint32_t k = col; col = pack (r, g, b, 1); push (0); col = k; }
    void thickness (float w) { push (6, w); }
    void line (float x1, float y1, float x2, float y2) { push (1, x1, y1, x2, y2); }
    void rect (float x, float y, float w, float h) { push (2, x, y, w, h); }
    void fillRect (float x, float y, float w, float h) { push (3, x, y, w, h); }
    void roundRect (float x, float y, float w, float h, float radius = 4.0f) { push (13, x, y, w, h, radius); }
    void circle (float cx, float cy, float r) { push (4, cx - r, cy - r, 2 * r, 2 * r); }
    void fillCircle (float cx, float cy, float r) { push (5, cx - r, cy - r, 2 * r, 2 * r); }
    void ellipse (float x, float y, float w, float h) { push (4, x, y, w, h); }
    void fillEllipse (float x, float y, float w, float h) { push (5, x, y, w, h); }
    void moveTo (float x, float y) { push (7, x, y); }
    void lineTo (float x, float y) { push (8, x, y); }
    void closePath() { push (9); }
    void strokePath() { push (10); }
    void fillPath() { push (11); }
    void text (const char* s, float x, float y, float size = 11.0f)
    {
        if (d->text == nullptr || s == nullptr) return;
        int n = 0; while (s[n] != 0 && n < 255) ++n;
        if (d->textUsed + n + 1 > d->textMax) return;
        const int off = d->textUsed;
        for (int i = 0; i < n; ++i) d->text[off + i] = s[i];
        d->text[off + n] = 0; d->textUsed += n + 1;
        push (12, x, y, size, 0, 0, 0, off);
    }
    void number (float v, float x, float y, float size = 11.0f) { push (14, x, y, size, v); }
    // what the module plays, its knobs, a few floats kept between frames (for animation)
    int waveSize() const { return d->waveSize; }
    float wave (int i) const { return (d->wave != nullptr && i >= 0 && i < d->waveSize) ? d->wave[i] : 0.0f; }
    float spectrum (float pos01) const
    {
        if (d->spectrum == nullptr || d->spectrumSize <= 0) return 0.0f;
        const int i = std::clamp ((int) (pos01 * (float) (d->spectrumSize - 1)), 0, d->spectrumSize - 1);
        return d->spectrum[i];
    }
    float param (int i) const { return (d->params != nullptr && i >= 0 && i < d->numParams) ? d->params[i] : 0.0f; }
    void setParam (int i, float v)
    {
        for (int k = 0; k < d->numSet; ++k) if (d->setIndex[k] == i) { d->setValue[k] = v; return; }
        if (d->numSet < 8) { d->setIndex[d->numSet] = i; d->setValue[d->numSet] = v; ++d->numSet; }
    }
    float& state (int i) { static float dummy = 0; return (d->state != nullptr && i >= 0 && i < d->numState) ? d->state[i] : dummy; }
};
)SGD";
}

//==============================================================================
// code generation
std::string generate (const std::string& src, const Decl& d, bool forStatic)
{
    const uint64_t h = sourceHash (src);
    char hx[32]; std::snprintf (hx, sizeof (hx), "%016llx", (unsigned long long) h);
    const std::string ns = std::string ("sgu_") + hx;
    std::string o;
    o += "// generated by Open Grid from a C++ Code module\n";
    if (! forStatic)
    {
        o += "#include <cmath>\n#include <cstdint>\n#include <cstddef>\n#include <cstring>\n#include <cstdlib>\n#include <algorithm>\n#include <array>\n"
             "#include <vector>\n#include <complex>\n#include <limits>\n#include <numeric>\n#include <random>\n#include <utility>\n#include <new>\n";
        o += "extern \"C\" {\nstruct sg_cpp_host { " SG_CPP_STR (SG_CPP_HOST_FIELDS) " };\n";
        o += "struct sg_cpp_context { " SG_CPP_STR (SG_CPP_CONTEXT_FIELDS) " };\n";
        o += "struct sg_draw_cmd { " SG_CPP_STR (SG_DRAW_CMD_FIELDS) " };\n";
        o += "struct sg_cpp_draw { " SG_CPP_STR (SG_DRAW_FIELDS) " };\n";
        o += "struct sg_cpp_abi { " SG_CPP_STR (SG_CPP_ABI_FIELDS) " };\n}\n";
        o += "#if defined(_WIN32)\n#define SGX extern \"C\" __declspec(dllexport)\n#else\n#define SGX extern \"C\" __attribute__((visibility(\"default\")))\n#endif\n";
    }
    // The same implementation is embedded in live and exported C++ modules.
    o += "#ifndef SG_GENERATED_POLYADAA\n#define SG_GENERATED_POLYADAA\n#include <numbers>\n";
    o += "#if defined(__SSE2__) || defined(_M_X64)\n#include <emmintrin.h>\n#define SG_POLYADAA_SIMD(...) __VA_ARGS__\n"
         "#else\n#define SG_POLYADAA_SIMD(...)\n#endif\n";
    o += polyadaaSource;
    o += "#undef SG_POLYADAA_SIMD\n";
    o += "\n#endif\n";
    o += "namespace " + ns + "\n{\n";
    o += "using Context = ::sg_cpp_context;\n"
         "constexpr double pi = 3.14159265358979323846, twoPi = 6.28318530717958647692;\n"
         "inline float mtof (float note) { return 440.0f * std::exp2 ((note - 69.0f) / 12.0f); }\n"
         "inline float dbToGain (float db) { return std::pow (10.0f, db / 20.0f); }\n"
         "inline float gainToDb (float g) { return 20.0f * std::log10 (std::max (std::abs (g), 1.0e-9f)); }\n";
    o += "struct Inputs {"; for (auto& p : d.ins) o += " const float* " + p.name + ";" + (d.stereo ? " const float* " + p.name + "_R;" : std::string()); o += " };\n";
    o += "struct Outputs {"; for (auto& p : d.outs) o += " float* " + p.name + ";" + (d.stereo ? " float* " + p.name + "_R;" : std::string()); o += " };\n";
    o += "struct Params {"; for (auto& p : d.params) o += (p.choices.empty() ? " float " : " int ") + p.name + ";"; o += " };\n";
    o += drawApiSource();
    o += "#define SG_NAME(...)\n#define SG_INPUT(...)\n#define SG_OUTPUT(...)\n#define SG_PARAM(...)\n#define SG_CHOICE(...)\n#define SG_TOGGLE(...)\n#define SG_MONO\n#define SG_STEREO\n#define SG_HELP(...)\n#define SG_GLOBAL\n#define SG_DC_OFF\n#define SG_DC_ON\n#define SG_DISPLAY(...)\n#define SG_CATEGORY(...)\n#define SG_PAGE(...)\n#define SG_UI(...)\n";
    o += "#line 1 \"module.cpp\"\n";
    o += src;
    o += "\n#line 1 \"sg_wrapper.cpp\"\n";
    o += "template <class V> auto sgNoteOn (V& v, const Context& c, int) -> decltype (noteOn (v, c), void()) { noteOn (v, c); }\n"
         "template <class V> void sgNoteOn (V&, const Context&, long) {}\n"
         "static void* sgCreate() { return new Voice(); }\n"
         "static void sgDestroy (void* p) { delete static_cast<Voice*> (p); }\n"
         // a module that defines noteOnKeep (Voice&, const Context&) keeps its voice state across notes (graph compositions)
         "template <class V> auto sgNoteKeep (V& v, const Context& c, int) -> decltype (noteOnKeep (v, c), void()) { noteOnKeep (v, c); }\n"
         "template <class V> void sgNoteKeep (V& v, const Context& c, long) { v.~V(); new (&v) V(); sgNoteOn (v, c, 0); }\n"
         "static void sgNote (void* p, const Context* c) { sgNoteKeep (*static_cast<Voice*> (p), *c, 0); }\n"
         "static void sgProcess (void* p, const Context* c, const float* const* in, float* const* out, const float* par, int n)\n{\n";
    o += "    (void) in; (void) out; (void) par;\n";
    if (d.stereo)          // in / out hold left, right of port 0, then left, right of port 1 ...
    {
        o += "    const Inputs I {"; for (size_t i = 0; i < d.ins.size(); ++i) o += (i ? ", in[" : " in[") + std::to_string (2 * i) + "], in[" + std::to_string (2 * i + 1) + "]"; o += " };\n";
        o += "    Outputs O {"; for (size_t i = 0; i < d.outs.size(); ++i) o += (i ? ", out[" : " out[") + std::to_string (2 * i) + "], out[" + std::to_string (2 * i + 1) + "]"; o += " };\n";
    }
    else
    {
        o += "    const Inputs I {"; for (size_t i = 0; i < d.ins.size(); ++i) o += (i ? ", in[" : " in[") + std::to_string (i) + "]"; o += " };\n";
        o += "    Outputs O {"; for (size_t i = 0; i < d.outs.size(); ++i) o += (i ? ", out[" : " out[") + std::to_string (i) + "]"; o += " };\n";
    }
    o += "    const Params P {";
    for (size_t i = 0; i < d.params.size(); ++i)
        o += std::string (i ? ", " : " ") + (d.params[i].choices.empty() ? "par[" + std::to_string (i) + "]" : "(int) std::lround (par[" + std::to_string (i) + "])");
    o += " };\n";
    o += "    process (*static_cast<Voice*> (p), *c, I, O, P, n);\n}\n";
    o += "template <class V> auto sgHasDraw (int) -> decltype (draw (std::declval<const V&> (), std::declval<Draw&> ()), bool()) { return true; }\n"
         "template <class V> bool sgHasDraw (long) { return false; }\n"
         "template <class V> auto sgDrawCall (const V& v, Draw& g, int) -> decltype (draw (v, g), void()) { draw (v, g); }\n"
         "template <class V> void sgDrawCall (const V&, Draw&, long) {}\n"
         "static void sgDraw (const void* p, ::sg_cpp_draw* d) { Draw g (d); sgDrawCall (*static_cast<const Voice*> (p), g, 0); }\n";
    o += "static const sg_cpp_abi sgAbi { 2, sgCreate, sgDestroy, sgNote, sgProcess, sgHasDraw<Voice> (0) ? sgDraw : nullptr };\n";
    o += "#undef SG_NAME\n#undef SG_INPUT\n#undef SG_OUTPUT\n#undef SG_PARAM\n#undef SG_CHOICE\n#undef SG_TOGGLE\n#undef SG_MONO\n#undef SG_STEREO\n#undef SG_HELP\n#undef SG_GLOBAL\n#undef SG_DC_OFF\n#undef SG_DC_ON\n#undef SG_DISPLAY\n#undef SG_CATEGORY\n#undef SG_PAGE\n#undef SG_UI\n";
    o += "} // namespace " + ns + "\n";
    if (! forStatic)
        o += "SGX int sg_cpp_version() { return 1; }\nSGX const sg_cpp_abi* sg_cpp_module() { return &" + ns + "::sgAbi; }\n";
    return o;
}

//==============================================================================
std::string defaultSource()
{
    return R"(// C++ module: real C++, compiled with your C++ compiler and swapped in while you play.
// 1. declare ports and knobs with SG_ lines   2. keep per-voice state in 'struct Voice'
// 3. write the sample loop in process(). <cmath>, <algorithm>, <array>, <vector> ... are included.
SG_NAME   ("C++ Filter")
SG_INPUT  (audio, In)
SG_INPUT  (mod, CutoffMod)                    // unconnected inputs read 0
SG_OUTPUT (audio, Out)
SG_PARAM  (Cutoff, 20, 20000, 1200, "Hz", 0.25)
SG_PARAM  (Resonance, 0, 1, 0.3)
SG_CHOICE (Mode, "Low pass", "Band pass", "High pass")

struct Voice                  // one per voice and channel, rebuilt on every new note
{
    float ic1 = 0, ic2 = 0;   // TPT state-variable filter state
};

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    const float sr = (float) ctx.sampleRate;
    const float k = 2.0f - 1.95f * p.Resonance;
    for (int i = 0; i < n; ++i)
    {
        const float fc = std::clamp (p.Cutoff * std::exp2 (in.CutoffMod[i] * 5.0f), 20.0f, sr * 0.45f);
        const float g = std::tan ((float) pi * fc / sr);
        const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const float v3 = in.In[i] - v.ic2;
        const float v1 = a1 * v.ic1 + a2 * v3, v2 = v.ic2 + a2 * v.ic1 + a3 * v3;
        v.ic1 = 2.0f * v1 - v.ic1;
        v.ic2 = 2.0f * v2 - v.ic2;
        out.Out[i] = p.Mode == 0 ? v2 : p.Mode == 1 ? v1 : in.In[i] - k * v1 - v2;
    }
}
)";
}

const std::vector<Example>& examples()
{
    static const std::vector<Example> e {
        { "State-variable filter (default)", defaultSource() },
        { "PolyBLEP saw oscillator", R"(// band-limited saw (PolyBLEP). Pitch follows the note when nothing is connected.
SG_NAME   ("BLEP Saw")
SG_INPUT  (pitch, Pitch)
SG_INPUT  (gate, Gate)
SG_OUTPUT (audio, Out)
SG_PARAM  (Detune, -100, 100, 0, "ct")
SG_PARAM  (Level, 0, 1, 0.5)

struct Voice { double phase = 0; float env = 0; };

static float blep (double t, double dt)
{
    if (t < dt)       { t /= dt; return (float) (t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
    return 0.0f;
}

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    for (int i = 0; i < n; ++i)
    {
        const double dt = mtof (in.Pitch[i] + p.Detune * 0.01f) / ctx.sampleRate;
        float s = (float) (2.0 * v.phase - 1.0) - blep (v.phase, dt);
        v.phase += dt; if (v.phase >= 1.0) v.phase -= 1.0;
        v.env += ((in.Gate[i] > 0 ? 1.0f : 0.0f) - v.env) * 0.002f;      // simple click-free gate
        out.Out[i] = s * v.env * p.Level;
    }
}
)" },
        { "Karplus-Strong string", R"(// plucked string: a noise burst into a tuned delay line with a damped feedback loop
SG_NAME   ("KS String")
SG_INPUT  (pitch, Pitch)
SG_OUTPUT (audio, Out)
SG_PARAM  (Decay, 0.9, 0.9999, 0.996)
SG_PARAM  (Brightness, 0, 1, 0.5)
SG_MONO                                   // one channel computed, copied to the right

struct Voice
{
    std::array<float, 4096> line {};       // fixed size: no allocation on the audio thread
    int write = 0, burst = 0;
    float lp = 0;
    uint32_t rng = 12345;
};

void noteOn (Voice& v, const Context& ctx) { v.burst = (int) (ctx.sampleRate / ctx.freq); }   // optional

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    for (int i = 0; i < n; ++i)
    {
        const float len = std::clamp ((float) ctx.sampleRate / mtof (in.Pitch[i]), 2.0f, 4000.0f);
        float rd = (float) v.write - len; if (rd < 0) rd += 4096.0f;
        const int i0 = (int) rd, i1 = (i0 + 1) & 4095; const float f = rd - (float) i0;
        float y = v.line[(size_t) i0] * (1 - f) + v.line[(size_t) i1] * f;
        v.lp += (y - v.lp) * (0.1f + 0.9f * p.Brightness);
        float x = 0;
        if (v.burst > 0) { --v.burst; v.rng = v.rng * 1664525u + 1013904223u; x = (float) (v.rng >> 9) / 4194304.0f - 1.0f; }
        v.line[(size_t) v.write] = x + v.lp * p.Decay;
        v.write = (v.write + 1) & 4095;
        out.Out[i] = y;
    }
}
)" },
        { "Drive with 2x oversampling", R"(// tanh drive, run at twice the sample rate inside the loop (simple linear-phase halfband-ish smoothing)
SG_NAME   ("C++ Drive")
SG_INPUT  (audio, In)
SG_OUTPUT (audio, Out)
SG_PARAM  (Drive, 0, 36, 12, "dB")
SG_PARAM  (Output, -24, 6, -6, "dB")

struct Voice { float prev = 0, y1 = 0, y2 = 0; };

void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params& p, int n)
{
    const float g = dbToGain (p.Drive), og = dbToGain (p.Output);
    for (int i = 0; i < n; ++i)
    {
        const float x = in.In[i];
        const float a = std::tanh (g * 0.5f * (x + v.prev)), b = std::tanh (g * x);   // two samples per input sample
        v.prev = x;
        const float y = 0.25f * v.y1 + 0.5f * a + 0.25f * b;                           // decimate
        v.y1 = b;
        out.Out[i] = y * og;
    }
}
)" },
        { "Stereo feedback delay (global)", R"(// one delay for the whole patch (SG_GLOBAL): put it after the voices are summed
SG_NAME   ("C++ Delay")
SG_INPUT  (audio, In)
SG_OUTPUT (audio, Out)
SG_PARAM  (Time, 1, 1000, 330, "ms", 0.5)
SG_PARAM  (Feedback, 0, 0.95, 0.45)
SG_PARAM  (Mix, 0, 1, 0.35)
SG_GLOBAL

struct Voice                              // per channel here (global module: one 'voice')
{
    std::vector<float> buf = std::vector<float> (192000 * 2);   // allocated when the module is created, not while playing
    size_t w = 0;
};

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    const size_t size = v.buf.size();
    const float t = (float) ctx.sampleRate * p.Time * 0.001f * (ctx.channel == 1 ? 1.07f : 1.0f);
    for (int i = 0; i < n; ++i)
    {
        float rd = (float) v.w - t; while (rd < 0) rd += (float) size;
        const size_t i0 = (size_t) rd % size; const float f = rd - std::floor (rd);
        const float d = v.buf[i0] * (1 - f) + v.buf[(i0 + 1) % size] * f;
        v.buf[v.w] = in.In[i] + d * p.Feedback;
        v.w = (v.w + 1) % size;
        out.Out[i] = in.In[i] + (d - in.In[i]) * p.Mix;
    }
}
)" },
        { "Animated GUI: orbiting oscillator display (draw)", R"(// draw() gives the module its own animated display (grid face + panel Module editor widget).
// It runs on the UI thread 30-60 times a second, under the same crash guard as process().
// g.W / g.H / g.time / g.mouseX ... ; g.color / line / fillRect / fillCircle / moveTo / lineTo / strokePath /
// text / number ; g.wave (i) = the first output, g.spectrum (0..1), g.param (i) / g.setParam (i, v), g.state (i) = floats kept between frames
SG_NAME    ("Orbit Osc")
SG_INPUT   (pitch, Pitch)
SG_INPUT   (gate, Gate)
SG_OUTPUT  (audio, Out)
SG_PARAM   (Ratio, 0.5, 8, 2)
SG_PARAM   (Index, 0, 10, 2)
SG_DISPLAY (140)

struct Voice { double ph = 0, mph = 0; float env = 0, level = 0; };

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    for (int i = 0; i < n; ++i)
    {
        const double f = mtof (in.Pitch[i]);
        v.mph += f * p.Ratio / ctx.sampleRate; v.mph -= std::floor (v.mph);
        v.ph += f / ctx.sampleRate; v.ph -= std::floor (v.ph);
        v.env += ((in.Gate[i] > 0 ? 1.0f : 0.0f) - v.env) * 0.002f;
        const float y = (float) std::sin (twoPi * v.ph + p.Index * std::sin (twoPi * v.mph)) * v.env * 0.3f;
        out.Out[i] = y;
        v.level = std::max (std::abs (y), v.level * 0.9995f);
    }
}

void draw (const Voice& v, Draw& g)
{
    g.clear (0.04f, 0.05f, 0.07f);
    const float cx = g.W * 0.3f, cy = g.H * 0.5f, R = g.H * 0.36f;
    // two orbits: carrier and modulator, the modulator turns Ratio times faster
    float& a = g.state (0);
    a += g.dt * 1.5f;
    g.color (0.2f, 0.25f, 0.3f); g.circle (cx, cy, R);
    const float mx = cx + R * std::cos (a), my = cy + R * std::sin (a);
    const float r2 = R * 0.25f * (1.0f + g.param (1) * 0.15f);
    const float sx = mx + r2 * std::cos (a * g.param (0)), sy = my + r2 * std::sin (a * g.param (0));
    g.color (0.35f, 0.8f, 1.0f); g.thickness (2.0f); g.line (cx, cy, mx, my); g.line (mx, my, sx, sy);
    g.color (1.0f, 0.6f, 0.2f, 0.5f + v.level); g.fillCircle (sx, sy, 4.0f + v.level * 30.0f);
    // the output waveform
    g.color (0.4f, 1.0f, 0.6f); g.thickness (1.2f);
    const int n = g.waveSize();
    for (int i = 0; i < 160; ++i)
    {
        const float x = g.W * 0.6f + g.W * 0.38f * (float) i / 159.0f, y = cy - g.wave (n - 160 + i) * g.H * 1.2f;
        if (i == 0) g.moveTo (x, y); else g.lineTo (x, y);
    }
    g.strokePath();
    g.color (0.8f, 0.8f, 0.9f); g.text ("ratio", g.W * 0.6f, 14.0f, 10.0f); g.number (g.param (0), g.W * 0.6f + 34.0f, 14.0f, 10.0f);
    // click to step the ratio through 1, 2, 3 ...
    if (g.clicked) g.setParam (0, std::fmod (std::round (g.param (0)) + 1.0f, 8.0f) + (std::round (g.param (0)) + 1.0f >= 8.0f ? 1.0f : 0.0f));
}
)" } };
    return e;
}

std::string apiHelp()
{
    return "SG_INPUT (audio|mod|pitch|gate, Name)  SG_OUTPUT (...)  SG_PARAM (Name, min, max, default, \"unit\", skew)  SG_CHOICE (Name, \"a\", \"b\")  "
           "SG_TOGGLE (Name)  SG_MONO  SG_GLOBAL  SG_DISPLAY (height)  SG_PAGE (\"name\")  SG_UI (slider|toggle|xy|meter|tabs|snapshot|image|triggerpad|...)  "
           "|  process (Voice&, const Context&, const Inputs&, Outputs&, const Params&, int n)  "
           "|  optional draw (const Voice&, Draw& g): own animated display  "
           "|  ctx: sampleRate channel voice note freq gate velocity pressure timbre bend bpm ppq playing stackIndex stackCount macro[0..15] cc(n)";
}

//==============================================================================
Module::Module (std::string src, Decl d)
    : source (std::move (src)), decl (std::move (d)), hash (sourceHash (source)),
      slots (std::make_unique<std::atomic<void*>[]> ((size_t) kMaxVoices * 2))
{
    for (int i = 0; i < kMaxVoices * 2; ++i) slots[(size_t) i].store (nullptr);
    watch = faultguard::acquire();
}

Module::~Module()
{
    auto* a = abi.load();
    if (a == nullptr) return;
    for (int i = 0; i < kMaxVoices * 2; ++i)
    {
        void* p = slots[(size_t) i].exchange (nullptr);
        if (p == nullptr || crashed()) continue;               // after a crash the instances are leaked, never touched again
        auto del = [a, p] { a->destroy (p); };
        if (const int r = faultguard::run (del, (const void*) a->destroy, 4000)) markFault (r, 4);
    }
}

void Module::fill()
{
    auto* a = abi.load();
    if (a == nullptr || crashed()) return;
    for (int i = 0; i < std::min (wanted, kMaxVoices) * 2; ++i)
        if (slots[(size_t) i].load() == nullptr)
        {
            void* inst = nullptr;
            auto make = [a, &inst] { inst = a->create(); };
            if (const int r = faultguard::run (make, (const void*) a->create, 4000)) { markFault (r, 3); return; }
            slots[(size_t) i].store (inst, std::memory_order_release);
        }
}

std::string Module::faultText() const
{
    const int f = fault.load();
    if (f == 0) return {};
    const int w = faultWhere.load();
    const char* where = w == 1 ? "process()" : w == 2 ? "noteOn()" : w == 3 ? "the Voice constructor" : w == 4 ? "the Voice destructor" : w == 5 ? "draw()" : "the module";
    return std::string ("crashed in ") + where + ": " + faultguard::describe (f);
}

void Module::setAbi (const Abi* a)
{
    const std::lock_guard<std::mutex> g (lock);
    if (! abiOk (a) || abi.load() != nullptr) return;
    abi.store (a, std::memory_order_release);
    fill();
    state.store (2);
}

void Module::setFailed (std::vector<Diag> e, std::string l)
{
    const std::lock_guard<std::mutex> g (lock);
    errs = std::move (e); log = std::move (l);
    state.store (3);
}

std::vector<Diag> Module::errors() const { const std::lock_guard<std::mutex> g (lock); return errs; }
std::string Module::buildLog() const { const std::lock_guard<std::mutex> g (lock); return log; }

void Module::want (int voices)
{
    const std::lock_guard<std::mutex> g (lock);
    wanted = std::max (wanted, std::clamp (voices, 1, kMaxVoices));
    fill();
}
} // namespace cpp

//==============================================================================
static SigType sigOf (const std::string& k) { return k == "mod" ? SigType::Mod : k == "pitch" ? SigType::Pitch : k == "gate" ? SigType::Gate : SigType::Audio; }

CppCodeNode::CppCodeNode (const NodeSpec& r) : OwnedSpec (r), Node (*own)
{
    source = cpp::defaultSource();
}

void CppCodeNode::rebuildSpec (const cpp::Decl& d)
{
    NodeSpec& s = *own;
    s.ins.clear(); s.outs.clear(); s.params.clear();
    s.name = d.name;
    if (! d.help.empty()) s.help = d.help;                    // SG_HELP: module browser and Help text
    for (auto& p : d.ins)
    {
        const auto def = p.kind == "pitch" ? DefSrc::NotePitch : p.kind == "gate" ? DefSrc::NoteGate : DefSrc::Constant;
        s.ins.push_back (pin (p.name, sigOf (p.kind), -1, InMode::Add, def, p.def));
    }
    for (auto& p : d.outs) s.outs.push_back (pout (p.name, sigOf (p.kind)));
    for (auto& q : d.params)
        s.params.push_back (q.choices.empty() ? prm (q.name, q.minV, q.maxV, q.defV, q.unit, q.skew) : choice (q.name, q.choices, (int) q.defV));
    s.defaultGlobal = d.global;
    const size_t np = s.params.size();
    params = std::make_unique<std::atomic<float>[]> (std::max<size_t> (np, 1));
    smPrev.assign (np, 0.0f); smNow.assign (np, 0.0f); smBlockPrev.assign (np, 0.0f); smBlockNow.assign (np, 0.0f); parameterRamps.resize (np);
    for (size_t i = 0; i < np; ++i) { params[i].store (s.params[i].defV); smPrev[i] = smNow[i] = s.params[i].defV; parameterRamps[i].snap (s.params[i].defV); }
    watchNames.clear();
    for (const auto& u : d.ui)
        if ((u.kind == "meter" || u.kind == "led" || u.kind == "value" || u.kind == "lcd") && ! u.a.empty()
            && watchNames.size() < kMaxWatch
            && std::find (watchNames.begin(), watchNames.end(), u.a) == watchNames.end())
        {
            const bool known = std::any_of (d.ins.begin(), d.ins.end(), [&] (const auto& p) { return p.name == u.a; })
                            || std::any_of (d.outs.begin(), d.outs.end(), [&] (const auto& p) { return p.name == u.a; })
                            || std::any_of (d.params.begin(), d.params.end(), [&] (const auto& p) { return p.name == u.a; });
            if (known) watchNames.push_back (u.a);
        }
}

const cpp::Decl& CppCodeNode::applySource (const std::string& src, std::shared_ptr<cpp::Module> ready)
{
    source = src;
    if (ready == nullptr || ready->source != src)
    {
        auto d = cpp::parse (src);
        ready = std::make_shared<cpp::Module> (src, d);
        if (d.ok())
        {
            if (auto* a = cpp::findStatic (ready->hash)) ready->setAbi (a);       // built into Open Grid: always safe
            else
            {
                // v72: code from a patch file is not built until the user trusted it (by source hash)
                const bool trusted = ! fromPatch || (cpp::isTrustedHook() && cpp::isTrustedHook() (ready->hash));
                blocked = ! trusted;
                if (trusted)
                {
                    if (! fromPatch && cpp::trustHook()) cpp::trustHook() (ready->hash);   // the user's own code
                    if (auto& h = cpp::buildHook()) h (ready);
                }
            }
        }
    }
    mod = ready;
    if (mod->decl.ok()) rebuildSpec (mod->decl);
    mod->want (voiceReserve);
    return mod->decl;
}

void CppCodeNode::prepare (float sampleRate)
{
    Node::prepare (sampleRate);
    dcBank.prepare (sampleRate);
    if (mod == nullptr)
    {
        // first use of a fresh module: build the default code (ports already match the registered spec)
        auto d = cpp::parse (source);
        mod = std::make_shared<cpp::Module> (source, d);
        if (auto* a = cpp::findStatic (mod->hash)) mod->setAbi (a);
        else if (auto& h = cpp::buildHook()) h (mod);
    }
    mod->want (voiceReserve);
    std::fill (std::begin (needInit), std::end (needInit), (uint8_t) 1);
    prepareEmbeddedGraph();
}

// DSP Lab native compositions: every instance of the embedded graph is built and compiled HERE (message thread),
// never on the audio thread; the module then only acquires prepared instances
void CppCodeNode::prepareEmbeddedGraph()
{
    namespace h = sg::discovery::graph::oscillator::modules::host;
    const auto description = h::embedded (source);
    if (description.empty() || ! (sr > 0)) return;
    const bool perChannel = mod != nullptr && ! mod->decl.mono && ! mod->decl.stereo;
    h::prepare (description, (double) sr, std::clamp (voiceReserve, 1, kMaxVoices) * (perChannel ? 2 : 1) + 2);
}

void CppCodeNode::reserveVoices (int n) { if (mod) mod->want (n); voiceReserve = std::max (voiceReserve, n); prepareEmbeddedGraph(); }

void CppCodeNode::noteOn (int v, const VoiceInfo&) { if (v >= 0 && v < kMaxVoices) needInit[v] = 1; }

void CppCodeNode::beginBlock (const GlobalInfo&)
{
    const int np = std::min (numParams(), 64);
    for (int i = 0; i < np; ++i) paramVals[i] = p (i);
}

void CppCodeNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    const int nOut = (int) spec.outs.size(), nIn = (int) spec.ins.size();
    auto* m = mod.get();
    const cpp::Abi* a = m ? m->getAbi() : nullptr;
    auto silence = [&] { for (int o = 0; o < nOut; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); };
    if (a == nullptr || nOut == 0 || (int) m->decl.outs.size() != nOut || (int) m->decl.ins.size() != nIn) { silence(); return; }
    const int v = c.perVoice ? std::clamp (c.voice, 0, kMaxVoices - 1) : 0;
    const auto* vi = c.vi;
    const auto* gi = c.gi;
    cpp::Context x {};
    x.sampleRate = c.sr; x.bpm = gi ? gi->bpm : 120.0; x.ppq = gi ? gi->ppq : 0.0; x.sampleTime = gi ? gi->sampleCounter : 0;
    x.voice = v; x.playing = gi && gi->playing ? 1 : 0;
    x.stackIndex = vi ? vi->stackIndex : 0; x.stackCount = vi ? vi->stackCount : 1;
    x.note = vi ? vi->pitchEnd : 60.0f; x.freq = 440.0f * std::exp2 ((x.note - 69.0f) / 12.0f);
    x.gate = vi && vi->gate ? 1.0f : 0.0f; x.velocity = vi ? vi->velocity : 0.0f; x.pressure = vi ? vi->pressure : 0.0f;
    x.timbre = vi ? vi->timbre : 0.0f; x.bend = vi ? vi->noteBend : 0.0f;
    x.host = sg::discovery::graph::oscillator::modules::host::table();     // DSP Lab native compositions
    if (gi)                                                   // v38: host macros 1..16 (0..1) + MIDI CCs (any channel)
    {
        for (int k = 0; k < 16 && k < kNumMacros; ++k) x.macro[k] = gi->macros[k];
        std::copy (gi->cc[16], gi->cc[16] + 128, x.ccv);
    }
    const int chans = m->decl.mono ? 1 : 2;
    const bool stereo = m->decl.stereo && ! m->decl.mono;
    const int calls = stereo ? 1 : chans;                     // SG_STEREO: one instance sees both channels
    if (m->crashed()) { silence(); return; }
    // User DSP may leave a channel or part of a block unwritten.
    silence();
    const float* ip[32]; float* op[32];
    int where = 2;
    // the user's code runs under the crash guard: a crash or an endless loop switches this module off,
    // never the host
    auto userCode = [&]
    {
        if (c.perVoice && needInit[v])
        {
            needInit[v] = 0;
            dcBank.clearVoice (v);
            for (int ch = 0; ch < calls; ++ch)
                if (void* inst = m->instance (v * 2 + ch)) { x.channel = ch; a->noteOn (inst, &x); }
        }
        where = 1;
        if (stereo)
        {
            void* inst = m->instance (v * 2);
            if (inst == nullptr || nIn > 16 || nOut > 16) { for (int o = 0; o < nOut; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); return; }
            x.channel = -1;
            for (int k = 0; k < nIn; ++k) { ip[2 * k] = SG_IN (k, 0); ip[2 * k + 1] = SG_IN (k, 1); }
            for (int o = 0; o < nOut; ++o) { op[2 * o] = SG_OUT (o, 0); op[2 * o + 1] = SG_OUT (o, 1); }
            a->process (inst, &x, ip, op, paramVals, c.n);
            return;
        }
        for (int ch = 0; ch < chans; ++ch)
        {
            void* inst = m->instance (v * 2 + ch);
            if (inst == nullptr) { for (int o = 0; o < nOut; ++o) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); continue; }
            x.channel = ch;
            for (int k = 0; k < nIn; ++k) ip[k] = SG_IN (k, ch);
            for (int o = 0; o < nOut; ++o) op[o] = SG_OUT (o, ch);
            a->process (inst, &x, ip, op, paramVals, c.n);
        }
    };
    if (const int fr = faultguard::run (userCode, (const void*) a->process, hangLimitMs))
    {
        m->markFault (fr, where);
        silence();
        return;
    }
    // guard the rest of the patch against NaN / runaway values
    bool invalidOutput = false;
    for (int ch = 0; ch < chans; ++ch)
        for (int o = 0; o < nOut; ++o)
        {
            float* y = SG_OUT (o, ch);
            const bool audio = spec.outs[(size_t) o].type == SigType::Audio;
            bool bad = NumericalFaults::scrub (y, c.n, audio ? 8.0f : 1.0e6f, audio);
            if (audio && m->decl.dcBlock)
            {
                dcBank.run (y, c.n, v, ch, o);
                bad |= NumericalFaults::scrub (y, c.n, 8.0f);
            }
            invalidOutput |= bad;
        }
    if (invalidOutput) reportOutputFault (c);
    if (chans == 1) for (int o = 0; o < nOut; ++o) std::copy (SG_OUT (o, 0), SG_OUT (o, 0) + c.n, SG_OUT (o, 1));
    const bool scopeVoice = vi == nullptr || ! c.perVoice || vi->age >= scopeAge.load (std::memory_order_relaxed);
    if (scopeVoice)
    {
        if (vi) scopeAge.store (vi->age, std::memory_order_relaxed);
        for (size_t w = 0; w < watchNames.size(); ++w)
        {
            const auto& name = watchNames[w];
            float value = 0.0f;
            bool found = false;
            for (int k = 0; k < nIn && k < 16; ++k) if (m->decl.ins[(size_t) k].name == name) { value = SG_IN (k, 0)[c.n - 1]; found = true; break; }
            for (int k = 0; ! found && k < nOut && k < 16; ++k) if (m->decl.outs[(size_t) k].name == name) { value = SG_OUT (k, 0)[c.n - 1]; found = true; }
            for (int k = 0; ! found && k < numParams() && k < 64; ++k) if (m->decl.params[(size_t) k].name == name) { value = paramVals[k]; found = true; }
            watch[w].store (found ? value : 0.0f, std::memory_order_relaxed);
        }
    }
    if (scopeVoice)
    {
        scope.write (SG_OUT (0, 0), c.n);
        drawSlot.store (v * 2, std::memory_order_relaxed);
    }
}

void CppCodeNode::saveExtra (ExtraData& d) const
{
    d.strings["cppsource"] = source;
    std::vector<float> vals; std::string names;
    for (int i = 0; i < numParams(); ++i) { vals.push_back (p (i)); names += spec.params[(size_t) i].name + "\n"; }
    d.arrays["pvals"] = vals;
    d.strings["pnames"] = names;
}

void CppCodeNode::trustAndBuild()
{
    if (mod == nullptr) return;
    if (cpp::trustHook()) cpp::trustHook() (mod->hash);
    blocked = false;
    if (mod->decl.ok() && ! cpp::findStatic (mod->hash)) if (auto& h = cpp::buildHook()) h (mod);
}

void CppCodeNode::loadExtra (const ExtraData& d)
{
    auto s = d.strings.find ("cppsource");
    if (s == d.strings.end()) return;
    fromPatch = true;                 // v72: native code from a file needs the user's trust before it is built
    applySource (s->second);
    fromPatch = false;
    auto v = d.arrays.find ("pvals"); auto nm = d.strings.find ("pnames");
    if (v == d.arrays.end() || nm == d.strings.end()) return;
    std::vector<std::string> names; std::string cur;
    for (char ch : nm->second) { if (ch == '\n') { names.push_back (cur); cur.clear(); } else cur += ch; }
    for (size_t i = 0; i < names.size() && i < v->second.size(); ++i)
        for (int k = 0; k < numParams(); ++k)
            if (spec.params[(size_t) k].name == names[i]) setParam (k, v->second[i]);
}

bool CppCodeNode::restart (Patch& patch, int nodeId, float sampleRate)
{
    std::shared_ptr<cpp::Module> old;
    if (auto* pn = patch.find (nodeId))
        if (auto* cn = dynamic_cast<CppCodeNode*> (pn->node.get())) old = cn->getModule();
    if (old == nullptr || old->getAbi() == nullptr) return false;
    // fresh instances of the same compiled code (the crashed ones are left alone)
    auto fresh = std::make_shared<cpp::Module> (old->source, old->decl);
    fresh->buildSeconds = 0;
    fresh->setAbi (old->getAbi());
    return replaceInPatch (patch, nodeId, fresh, sampleRate);
}

bool CppCodeNode::replaceInPatch (Patch& patch, int nodeId, std::shared_ptr<cpp::Module> m, float sampleRate)
{
    auto* pn = patch.find (nodeId);
    if (pn == nullptr || pn->node == nullptr || m == nullptr || ! m->decl.ok()) return false;
    auto fresh = Registry::get().create ("cpp_code");
    auto* cn = dynamic_cast<CppCodeNode*> (fresh.get());
    if (cn == nullptr) return false;
    cn->voiceReserve = pn->node->voiceReserve;
    cn->applySource (m->source, m);
    const auto& oldSpec = pn->node->spec;
    for (int i = 0; i < pn->node->numParams(); ++i)
        for (int k = 0; k < cn->numParams(); ++k)
            if (cn->spec.params[(size_t) k].name == oldSpec.params[(size_t) i].name) cn->setParam (k, pn->node->p (i));
    auto portIndex = [] (const std::vector<PortSpec>& v, const std::string& n) { for (size_t i = 0; i < v.size(); ++i) if (v[i].name == n) return (int) i; return -1; };
    std::vector<Cable> kept;
    for (auto c : patch.cables)
    {
        if (c.dstNode == nodeId)
        {
            const int ni = c.dstPort < (int) oldSpec.ins.size() ? portIndex (cn->spec.ins, oldSpec.ins[(size_t) c.dstPort].name) : -1;
            if (ni < 0) continue;
            c.dstPort = ni;
        }
        if (c.srcNode == nodeId)
        {
            const int no = c.srcPort < (int) oldSpec.outs.size() ? portIndex (cn->spec.outs, oldSpec.outs[(size_t) c.srcPort].name) : -1;
            if (no < 0) continue;
            c.srcPort = no;
        }
        kept.push_back (c);
    }
    patch.cables = kept;
    cn->prepare (sampleRate);
    cn->snapSmoothing();
    if (m->decl.global) pn->global = true;
    fresh->bypassed.store (pn->node->bypassed.load());
    pn->node = std::shared_ptr<Node> (std::move (fresh));
    return true;
}

//==============================================================================
void registerCppModules (Registry& r)
{
    NodeSpec s; s.id = "cpp_code"; s.name = "C++ Code"; s.cat = Category::Util;
    s.help = "Write real C++ DSP: declare ports and knobs with SG_ lines, keep per-voice state in a struct and write the sample loop in "
             "process(). Compiled in the background with your C++ compiler (Visual Studio on Windows) and swapped in while you play; "
             "compiler errors show on your lines. Double-click to open the editor.";
    s.editor = "cppcode";
    const auto d = cpp::parse (cpp::defaultSource());
    for (auto& p : d.ins)
        s.ins.push_back (pin (p.name, sigOf (p.kind), -1, InMode::Add, p.kind == "pitch" ? DefSrc::NotePitch : p.kind == "gate" ? DefSrc::NoteGate : DefSrc::Constant, p.def));
    for (auto& p : d.outs) s.outs.push_back (pout (p.name, sigOf (p.kind)));
    for (auto& q : d.params) s.params.push_back (q.choices.empty() ? prm (q.name, q.minV, q.maxV, q.defV, q.unit, q.skew) : choice (q.name, q.choices, (int) q.defV));
    reg<CppCodeNode> (r, s);
}
} // namespace sg

namespace sg
{
int CppCodeNode::runDraw (sg_cpp_draw& t)
{
    auto* m = mod.get();
    const cpp::Abi* a = m ? m->getAbi() : nullptr;
    const auto fn = cpp::abiDraw (a);
    if (fn == nullptr || m->crashed()) return -1;
    const void* inst = m->instance (std::clamp (drawSlot.load (std::memory_order_relaxed), 0, kMaxVoices * 2 - 1));
    if (inst == nullptr) inst = m->instance (0);
    if (inst == nullptr) return -1;
    auto call = [&] { fn (inst, &t); };
    if (const int fr = faultguard::run (call, (const void*) fn, 400)) { m->markFault (fr, 5); return fr; }
    return 0;
}
} // namespace sg
