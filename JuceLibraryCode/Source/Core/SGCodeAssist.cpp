#include "SGCodeAssist.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>

namespace sg::assist
{
const char* kindName (Kind k)
{
    switch (k)
    {
        case Kind::Input: return "input";   case Kind::Output: return "output";  case Kind::Param: return "knob";
        case Kind::Field: return "field";   case Kind::Member: return "voice";   case Kind::Function: return "function";
        case Kind::Macro: return "macro";   case Kind::Keyword: return "keyword"; case Kind::Type: return "type";
        case Kind::Local: return "variable"; case Kind::Constant: return "constant";
    }
    return "";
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
            const int cur = d[j];
            const bool same = std::tolower ((unsigned char) a[i - 1]) == std::tolower ((unsigned char) b[j - 1]);
            d[j] = std::min ({ d[j] + 1, d[j - 1] + 1, prev + (same ? 0 : 1) });
            prev = cur;
        }
    }
    return d[b.size()];
}

int matchScore (const std::string& prefix, const std::string& candidate)
{
    if (prefix.empty()) return 0;
    if (candidate.size() < prefix.size()) return 10000;
    auto lower = [] (char c) { return (char) std::tolower ((unsigned char) c); };
    bool exactPrefix = true, sameCase = true;
    for (size_t i = 0; i < prefix.size(); ++i)
    {
        if (lower (prefix[i]) != lower (candidate[i])) exactPrefix = false;
        if (prefix[i] != candidate[i]) sameCase = false;
    }
    if (exactPrefix) return sameCase ? 0 : 1;

    size_t at = 0;
    int gaps = 0, boundaryBonus = 0;
    for (char q : prefix)
    {
        const size_t begin = at;
        while (at < candidate.size() && lower (candidate[at]) != lower (q)) ++at;
        if (at == candidate.size()) return 10000;
        if (at > begin) gaps += (int) (at - begin);
        if (at == 0 || candidate[at - 1] == '_' || std::isupper ((unsigned char) candidate[at])) --boundaryBonus;
        ++at;
    }
    return 20 + (int) (candidate.size() - prefix.size()) + gaps * 3 + boundaryBonus * 2;
}

std::string closest (const std::string& w, const std::vector<std::string>& cands)
{
    std::string best; int bd = 99;
    for (auto& c : cands)
    {
        if (c == w || c.empty()) continue;
        int d = editDistance (w, c);
        // a case-only difference or a prefix match counts as very close
        if (d > 0 && w.size() >= 3 && c.size() > w.size() && c.compare (0, w.size(), w) == 0) d = 1;
        if (d < bd || (d == bd && std::abs ((int) c.size() - (int) w.size()) < std::abs ((int) best.size() - (int) w.size()))) { bd = d; best = c; }
    }
    return bd <= std::max (1, (int) w.size() / 3 + (w.size() >= 6 ? 1 : 0)) ? best : std::string();
}

//==============================================================================
// Tokens of C++ source (comments and strings skipped, lines tracked)
namespace
{
struct Tok { enum T { Id, Num, Op, Str } t; std::string s; int line, pos; };

static bool idStart (char c) { return std::isalpha ((unsigned char) c) || c == '_'; }
static bool idChar (char c)  { return std::isalnum ((unsigned char) c) || c == '_'; }

std::vector<Tok> lex (const std::string& src, int stopAt = -1)
{
    std::vector<Tok> out;
    const int n = stopAt >= 0 ? std::min (stopAt, (int) src.size()) : (int) src.size();
    int i = 0, line = 1;
    while (i < n)
    {
        const char c = src[(size_t) i];
        if (c == '\n') { ++line; ++i; continue; }
        if (std::isspace ((unsigned char) c)) { ++i; continue; }
        if (c == '/' && i + 1 < n && src[(size_t) i + 1] == '/') { while (i < n && src[(size_t) i] != '\n') ++i; continue; }
        if (c == '/' && i + 1 < n && src[(size_t) i + 1] == '*')
        {
            i += 2;
            while (i < n && ! (src[(size_t) i] == '*' && i + 1 < n && src[(size_t) i + 1] == '/')) { if (src[(size_t) i] == '\n') ++line; ++i; }
            i += 2; continue;
        }
        if (c == '#')                                         // preprocessor line: skip
        {
            bool first = true;
            for (int k = i - 1; k >= 0 && src[(size_t) k] != '\n'; --k) if (! std::isspace ((unsigned char) src[(size_t) k])) { first = false; break; }
            if (first) { while (i < n && src[(size_t) i] != '\n') ++i; continue; }
        }
        if (c == '"' || c == '\'')
        {
            const int s0 = i; ++i;
            while (i < n && src[(size_t) i] != c && src[(size_t) i] != '\n') { if (src[(size_t) i] == '\\') ++i; ++i; }
            ++i;
            out.push_back ({ Tok::Str, src.substr ((size_t) s0, (size_t) std::max (0, std::min (i, n) - s0)), line, s0 });
            continue;
        }
        if (idStart (c))
        {
            const int s0 = i; while (i < n && idChar (src[(size_t) i])) ++i;
            out.push_back ({ Tok::Id, src.substr ((size_t) s0, (size_t) (i - s0)), line, s0 });
            continue;
        }
        if (std::isdigit ((unsigned char) c) || (c == '.' && i + 1 < n && std::isdigit ((unsigned char) src[(size_t) i + 1])))
        {
            const int s0 = i;
            while (i < n && (idChar (src[(size_t) i]) || src[(size_t) i] == '.'
                             || ((src[(size_t) i] == '+' || src[(size_t) i] == '-') && (src[(size_t) i - 1] == 'e' || src[(size_t) i - 1] == 'E')))) ++i;
            out.push_back ({ Tok::Num, src.substr ((size_t) s0, (size_t) (i - s0)), line, s0 });
            continue;
        }
        static const char* ops[] = { "::", "->", "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=", "++", "--", "<<", ">>" };
        bool m = false;
        for (auto* o : ops) if (src.compare ((size_t) i, 2, o) == 0 && i + 1 < n) { out.push_back ({ Tok::Op, o, line, i }); i += 2; m = true; break; }
        if (m) continue;
        out.push_back ({ Tok::Op, std::string (1, c), line, i }); ++i;
    }
    return out;
}

struct Fn { const char* name; const char* sig; const char* help; };

const std::vector<Fn>& stdFns()
{
    static const std::vector<Fn> v {
        { "sin", "float sin (float x)", "sine of x (radians)" }, { "cos", "float cos (float x)", "cosine of x (radians)" },
        { "tan", "float tan (float x)", "tangent - huge near pi/2" }, { "tanh", "float tanh (float x)", "smooth saturation -1..1" },
        { "atan", "float atan (float x)", "arc tangent" }, { "atan2", "float atan2 (float y, float x)", "angle of the point (x, y)" },
        { "asin", "float asin (float x)", "x must be -1..1" }, { "acos", "float acos (float x)", "x must be -1..1" },
        { "sinh", "float sinh (float x)", "hyperbolic sine" }, { "cosh", "float cosh (float x)", "hyperbolic cosine" },
        { "exp", "float exp (float x)", "e to the power x" }, { "exp2", "float exp2 (float x)", "2 to the power x (octaves -> ratio)" },
        { "log", "float log (float x)", "natural log, x > 0" }, { "log2", "float log2 (float x)", "log base 2, x > 0" },
        { "log10", "float log10 (float x)", "log base 10, x > 0" }, { "pow", "float pow (float base, float exp)", "base to the power exp" },
        { "sqrt", "float sqrt (float x)", "square root, x >= 0" }, { "cbrt", "float cbrt (float x)", "cube root" },
        { "abs", "float abs (float x)", "absolute value" }, { "fabs", "float fabs (float x)", "absolute value" },
        { "floor", "float floor (float x)", "round down" }, { "ceil", "float ceil (float x)", "round up" },
        { "round", "float round (float x)", "round to nearest" }, { "trunc", "float trunc (float x)", "drop the fraction" },
        { "fmod", "float fmod (float x, float y)", "remainder of x / y (sign of x)" }, { "hypot", "float hypot (float x, float y)", "sqrt(x*x + y*y)" },
        { "min", "T min (T a, T b)", "smaller value - a and b must have the same type (x, 1.0f)" },
        { "max", "T max (T a, T b)", "larger value - a and b must have the same type (x, 0.0f)" },
        { "clamp", "T clamp (T x, T lo, T hi)", "limit x to lo..hi - all three the same type" },
        { "copysign", "float copysign (float mag, float sign)", "magnitude with the sign of 'sign'" },
        { "isfinite", "bool isfinite (float x)", "false for NaN / Inf - use it to guard feedback" },
        { "isnan", "bool isnan (float x)", "true for NaN" }, { "swap", "void swap (T& a, T& b)", "exchange two values" },
        { "fill", "void fill (It first, It last, const T& value)", "set a range, e.g. std::fill (v.buf, v.buf + 1024, 0.0f)" },
        { "lerp", "float lerp (float a, float b, float t)", "a + t * (b - a)  (C++20)" },
        { "array", "std::array<T, N>", "fixed-size array (no allocation, safe in Voice)" },
        { "numeric_limits", "std::numeric_limits<T>", "limits of a type" },
    };
    return v;
}

const std::vector<Fn>& helpers()
{
    static const std::vector<Fn> v {
        { "mtof", "float mtof (float note)", "MIDI note -> Hz (69 = 440 Hz)" },
        { "dbToGain", "float dbToGain (float db)", "decibels -> linear gain" },
        { "gainToDb", "float gainToDb (float gain)", "linear gain -> decibels" },
        { "pi", "constexpr double pi", "3.14159..." }, { "twoPi", "constexpr double twoPi", "6.28318..." },
    };
    return v;
}

const std::vector<Fn>& macros()
{
    static const std::vector<Fn> v {
        { "SG_NAME", "SG_NAME (\"title\")", "module title on the grid" },
        { "SG_INPUT", "SG_INPUT (audio|mod|pitch|gate, Name)", "an input port -> in.Name[i]" },
        { "SG_OUTPUT", "SG_OUTPUT (audio|mod|pitch|gate, Name)", "an output port -> out.Name[i] = ..." },
        { "SG_PARAM", "SG_PARAM (Name, min, max, default, \"unit\", skew)", "a knob -> p.Name (float)" },
        { "SG_CHOICE", "SG_CHOICE (Name, \"a\", \"b\", ...)", "a menu -> p.Name (int, 0 = first)" },
        { "SG_TOGGLE", "SG_TOGGLE (Name)", "an on/off switch -> p.Name (int 0/1)" },
        { "SG_MONO", "SG_MONO", "one instance for both channels (process sees channel 0)" },
        { "SG_GLOBAL", "SG_GLOBAL", "one instance for all voices (an effect)" },
        { "SG_DC_OFF", "SG_DC_OFF", "keep DC on the audio outputs (they are DC-blocked by default)" },
    };
    return v;
}

const std::vector<Fn>& juceTypes()
{
    static const std::vector<Fn> v {
        { "AudioBuffer", "juce::AudioBuffer<float>", "stereo or multichannel audio storage" },
        { "AudioProcessor", "juce::AudioProcessor", "base class for an audio plugin" },
        { "AudioProcessorValueTreeState", "juce::AudioProcessorValueTreeState", "host-automatable plugin parameters and state" },
        { "Button", "juce::Button", "interactive button component" }, { "Colour", "juce::Colour", "RGBA colour value" },
        { "Component", "juce::Component", "JUCE user-interface component" }, { "Decibels", "juce::Decibels", "gain and decibel conversion helpers" },
        { "File", "juce::File", "filesystem path and file operations" }, { "Graphics", "juce::Graphics", "2D drawing context" },
        { "Label", "juce::Label", "text label component" }, { "MathConstants", "juce::MathConstants<float>", "typed constants such as pi and twoPi" },
        { "MemoryBlock", "juce::MemoryBlock", "resizable byte buffer" }, { "MidiBuffer", "juce::MidiBuffer", "timestamped MIDI event buffer" },
        { "MidiMessage", "juce::MidiMessage", "MIDI event helpers" }, { "Path", "juce::Path", "vector drawing path" },
        { "Point", "juce::Point<float>", "2D point" }, { "Random", "juce::Random", "random number generator" },
        { "Rectangle", "juce::Rectangle<float>", "2D rectangle and layout helpers" }, { "ScopedLock", "juce::ScopedLock", "RAII critical-section lock" },
        { "ScopedTryLock", "juce::ScopedTryLock", "non-blocking RAII critical-section lock" }, { "Slider", "juce::Slider", "slider component" },
        { "String", "juce::String", "Unicode string" }, { "StringArray", "juce::StringArray", "list of strings" },
        { "TextButton", "juce::TextButton", "text button component" }, { "Timer", "juce::Timer", "message-thread timer" },
        { "ValueTree", "juce::ValueTree", "hierarchical state tree" }, { "dsp", "juce::dsp::", "JUCE audio DSP namespace" },
    };
    return v;
}

const std::vector<Fn>& stdTypes()
{
    static const std::vector<Fn> v {
        { "array", "std::array<T, N>", "fixed-size container" }, { "atomic", "std::atomic<T>", "atomic value" },
        { "complex", "std::complex<T>", "complex number" }, { "memory", "std::unique_ptr<T>", "smart pointer types" },
        { "optional", "std::optional<T>", "optional value" }, { "span", "std::span<T>", "non-owning contiguous view" },
        { "string", "std::string", "byte string" }, { "vector", "std::vector<T>", "dynamic array" },
    };
    return v;
}

const std::vector<Fn>& juceDspTypes()
{
    static const std::vector<Fn> v {
        { "Convolution", "juce::dsp::Convolution", "partitioned convolution processor" },
        { "FirstOrderTPTFilter", "juce::dsp::FirstOrderTPTFilter<float>", "first-order topology-preserving filter" },
        { "LinkwitzRileyFilter", "juce::dsp::LinkwitzRileyFilter<float>", "crossover filter with phase-aligned bands" },
        { "ProcessContextReplacing", "juce::dsp::ProcessContextReplacing<float>", "in-place DSP process context" },
        { "ProcessSpec", "juce::dsp::ProcessSpec", "sample rate, block size and channel count" },
        { "StateVariableTPTFilter", "juce::dsp::StateVariableTPTFilter<float>", "topology-preserving state-variable filter" },
        { "Oversampling", "juce::dsp::Oversampling<float>", "oversampling with anti-alias filtering" },
    };
    return v;
}

const std::vector<Fn>& sgTypes()
{
    static const std::vector<Fn> v {
        { "Category", "sg::Category", "module browser category" }, { "Ctx", "sg::Ctx", "audio-block and voice context" },
        { "FFT", "sg::FFT", "shared fast Fourier transform" }, { "Node", "sg::Node", "base DSP module" },
        { "NodeSpec", "sg::NodeSpec", "module ports, parameters and metadata" }, { "PortSpec", "sg::PortSpec", "signal port declaration" },
        { "ParamSpec", "sg::ParamSpec", "parameter declaration and value mapping" }, { "Rng", "sg::Rng", "deterministic random generator" },
        { "SigType", "sg::SigType", "Audio, Pitch, Gate, Mod or Phase" }, { "VoiceInfo", "sg::VoiceInfo", "note, velocity and per-note expression" },
        { "clampf", "sg::clampf (float x, float lo, float hi)", "fast float clamp" },
        { "dbToGain", "sg::dbToGain (float db)", "decibels to linear gain" },
        { "pitchToFreq", "sg::pitchToFreq (float midiNote)", "MIDI note to frequency in Hz" },
        { "kMaxBlock", "sg::kMaxBlock", "maximum audio block size" }, { "kMaxVoices", "sg::kMaxVoices", "maximum engine voice count" },
        { "kPi", "sg::kPi", "single-precision pi constant" }, { "kTwoPi", "sg::kTwoPi", "single-precision 2*pi constant" },
    };
    return v;
}

const std::vector<Fn>& ctxFields()
{
    static const std::vector<Fn> v {
        { "sampleRate", "double sampleRate", "samples per second" }, { "bpm", "double bpm", "host tempo" },
        { "ppq", "double ppq", "host position in quarter notes" }, { "sampleTime", "int64_t sampleTime", "host position in samples" },
        { "channel", "int channel", "0 = left, 1 = right" }, { "voice", "int voice", "voice index" },
        { "playing", "int playing", "1 while the transport plays" }, { "stackIndex", "int stackIndex", "index in a unison stack" },
        { "stackCount", "int stackCount", "voices in the unison stack" }, { "note", "float note", "MIDI note (with bend and glide)" },
        { "freq", "float freq", "note frequency in Hz" }, { "gate", "float gate", "1 while the key is held" },
        { "velocity", "float velocity", "note-on velocity 0..1" }, { "pressure", "float pressure", "aftertouch / MPE pressure 0..1" },
        { "timbre", "float timbre", "MPE slide (CC74) 0..1" }, { "bend", "float bend", "per-note bend in semitones" },
    };
    return v;
}

const std::vector<std::string>& cppKeywords()
{
    static const std::vector<std::string> v { "float", "double", "int", "bool", "auto", "const", "constexpr", "static", "struct",
        "return", "if", "else", "for", "while", "do", "break", "continue", "switch", "case", "default", "true", "false",
        "uint32_t", "int64_t", "static_cast", "inline", "void", "sizeof", "nullptr", "unsigned" };
    return v;
}

static std::string stdSig (const Fn& f)
{
    std::string s = f.sig;
    const auto p = s.find (std::string (f.name) + " ");
    const auto q = s.find (std::string (f.name) + "<");
    const auto at = p != std::string::npos ? p : q;
    if (at != std::string::npos) s.insert (at, "std::"); else s = "std::" + s;
    return s;
}

static std::string trim (const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace ((unsigned char) s[a])) ++a;
    while (b > a && std::isspace ((unsigned char) s[b - 1])) --b;
    return s.substr (a, b - a);
}

static int lineOfOffset (const std::string& src, int off)
{
    int l = 1;
    for (int i = 0; i < off && i < (int) src.size(); ++i) if (src[(size_t) i] == '\n') ++l;
    return l;
}

static bool isTypeWord (const std::string& s)
{
    static const std::set<std::string> t { "float", "double", "int", "bool", "auto", "uint32_t", "int64_t", "int32_t", "uint64_t",
                                           "unsigned", "char", "size_t", "Voice", "Context", "Inputs", "Outputs", "Params" };
    return t.count (s) > 0;
}
} // namespace

//==============================================================================
CppModel analyseCpp (const std::string& src)
{
    CppModel m;
    m.decl = sg::cpp::parse (src);
    const auto t = lex (src);
    const int n = (int) t.size();
    auto is = [&] (int i, const char* s) { return i >= 0 && i < n && t[(size_t) i].s == s; };
    std::set<std::string> seen;
    for (int i = 0; i < n; ++i)
    {
        // struct Voice { ... };
        if (is (i, "struct") && is (i + 1, "Voice") && is (i + 2, "{"))
        {
            m.hasVoice = true;
            int depth = 0, j = i + 2;
            std::vector<Tok> stmt;
            for (; j < n; ++j)
            {
                const auto& k = t[(size_t) j];
                if (k.s == "{") { if (++depth == 1) continue; }
                if (k.s == "}") { if (--depth == 0) break; }
                if (depth == 1 && k.s == ";")
                {
                    // "float a = 0, b[4] {}, c" : a name is an identifier at bracket depth 0 that follows a type word / '>' / '*' / '&' / ','
                    // and is followed by '=', '[', '{', ',' or the end of the statement
                    bool fn = false;
                    { int d0 = 0; for (auto& s : stmt) { if (s.s == "{" || s.s == "[" || s.s == "<") ++d0; else if (s.s == "}" || s.s == "]" || s.s == ">") --d0; else if (d0 == 0 && s.s == "=") break; else if (d0 == 0 && s.s == "(") { fn = true; break; } } }
                    if (fn)
                    {
                        for (size_t r = 1; r < stmt.size(); ++r) if (stmt[r].s == "(" && stmt[r - 1].t == Tok::Id) { m.voice.push_back ({ stmt[r - 1].s, "method", stmt[r - 1].line }); break; }
                    }
                    else
                    {
                        std::string type; int d2 = 0; bool haveType = false;
                        for (size_t q = 0; q < stmt.size(); ++q)
                        {
                            const auto& s = stmt[q];
                            if (s.s == "(" || s.s == "[" || s.s == "{" || (s.s == "<" && ! haveType)) { ++d2; if (! haveType) type += s.s; continue; }
                            if (s.s == ")" || s.s == "]" || s.s == "}" || (s.s == ">" && ! haveType)) { --d2; if (! haveType) type += s.s; continue; }
                            if (d2 != 0) { if (! haveType) type += s.s; continue; }
                            const std::string nx = q + 1 < stmt.size() ? stmt[q + 1].s : std::string();
                            const bool endsName = nx.empty() || nx == "=" || nx == "[" || nx == "{" || nx == ",";
                            if (s.t == Tok::Id && endsName && q > 0 && (stmt[q - 1].t == Tok::Id || stmt[q - 1].s == ">" || stmt[q - 1].s == "*" || stmt[q - 1].s == "&" || stmt[q - 1].s == ","))
                            {
                                haveType = true;
                                std::string ty = type;
                                if (nx == "[") { ty += "["; for (size_t r = q + 2; r < stmt.size() && stmt[r].s != "]"; ++r) ty += stmt[r].s; ty += "]"; }
                                m.voice.push_back ({ s.s, trim (ty), s.line });
                                // skip the initialiser up to the next ',' at depth 0
                                int d3 = 0; size_t r = q + 1;
                                for (; r < stmt.size(); ++r) { const auto& x = stmt[r].s; if (x == "(" || x == "[" || x == "{") ++d3; else if (x == ")" || x == "]" || x == "}") --d3; else if (d3 == 0 && x == ",") break; }
                                q = r;
                                continue;
                            }
                            if (! haveType && s.s != "static" && s.s != "mutable") type += (type.empty() || s.s == "::" || type.back() == ':' ? "" : " ") + s.s;
                        }
                    }
                    stmt.clear();
                    continue;
                }
                if (depth >= 1) stmt.push_back (k);
            }
            i = j;
            continue;
        }
        // process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
        if (is (i, "process") && is (i + 1, "(") && i > 0 && is (i - 1, "void"))
        {
            m.hasProcess = true; m.processLine = t[(size_t) i].line;
            for (int j = i + 2; j < n && t[(size_t) j].s != ")"; ++j)
            {
                if (t[(size_t) j].t != Tok::Id) continue;
                const auto& ty = t[(size_t) j].s;
                int k = j + 1; while (k < n && (t[(size_t) k].s == "&" || t[(size_t) k].s == "*")) ++k;
                if (k >= n || t[(size_t) k].t != Tok::Id) continue;
                const auto& nm = t[(size_t) k].s;
                if (ty == "Voice") m.vName = nm; else if (ty == "Context") m.ctxName = nm; else if (ty == "Inputs") m.inName = nm;
                else if (ty == "Outputs") m.outName = nm; else if (ty == "Params") m.pName = nm; else if (ty == "int") m.nName = nm;
            }
        }
        // functions:  type name ( ...   at the top level
        if (t[(size_t) i].t == Tok::Id && isTypeWord (t[(size_t) i].s) && i + 2 < n && t[(size_t) i + 1].t == Tok::Id && is (i + 2, "("))
        {
            int d = 0; for (int k = 0; k < i; ++k) { if (t[(size_t) k].s == "{") ++d; else if (t[(size_t) k].s == "}") --d; }
            if (d == 0 && t[(size_t) i + 1].s != "process")
            {
                std::string sig = t[(size_t) i].s + " " + t[(size_t) i + 1].s + " (";
                int k = i + 3; bool first = true;
                for (; k < n && t[(size_t) k].s != ")"; ++k) { if (! first && t[(size_t) k].s != "," && t[(size_t) k].s != "&" && t[(size_t) k].s != "*") sig += " "; sig += t[(size_t) k].s; first = false; }
                sig += ")";
                m.functions.push_back ({ t[(size_t) i + 1].s, sig, t[(size_t) i + 1].line });
                continue;
            }
        }
        // locals:  type name [=,;[(]   (also function parameters)
        if (t[(size_t) i].t == Tok::Id && isTypeWord (t[(size_t) i].s))
        {
            int j = i + 1;
            while (j < n && (t[(size_t) j].s == "&" || t[(size_t) j].s == "*" || t[(size_t) j].s == "const")) ++j;
            while (j < n && t[(size_t) j].t == Tok::Id && ! isTypeWord (t[(size_t) j].s))
            {
                const auto& nm = t[(size_t) j].s;
                if (j + 1 < n && (t[(size_t) j + 1].s == "=" || t[(size_t) j + 1].s == ";" || t[(size_t) j + 1].s == "," || t[(size_t) j + 1].s == "["
                                  || t[(size_t) j + 1].s == ")" || t[(size_t) j + 1].s == "{" || t[(size_t) j + 1].s == ":"))
                {
                    if (! seen.count (nm)) { seen.insert (nm); m.locals.push_back ({ nm, t[(size_t) i].s, t[(size_t) j].line }); }
                }
                else break;
                // "float a = 1, b = 2": skip to the next ',' at depth 0 in the same statement
                int d = 0, k = j + 1;
                for (; k < n; ++k)
                {
                    const auto& s = t[(size_t) k].s;
                    if (s == "(" || s == "[" || s == "{") ++d; else if (s == ")" || s == "]" || s == "}") { if (--d < 0) break; }
                    else if (d == 0 && (s == "," || s == ";")) break;
                }
                if (k < n && t[(size_t) k].s == ",") { j = k + 1; continue; }
                break;
            }
        }
    }
    return m;
}

//==============================================================================
// Completion
static void addItem (Completion& c, const std::string& label, const std::string& insert, const std::string& detail, Kind k)
{
    const auto& w = c.prefix;
    if (label.size() < w.size()) return;
    bool match = true;
    for (size_t i = 0; i < w.size(); ++i) if (std::tolower ((unsigned char) label[i]) != std::tolower ((unsigned char) w[i])) { match = false; break; }
    if (! match || label == w)
    {
        if (matchScore (w, label) >= 10000 || label == w) return;
    }
    for (auto& it : c.items) if (it.label == label) return;
    c.items.push_back ({ label, insert, detail, k });
}

static std::string paramDetail (const sg::cpp::ParamDecl& p)
{
    char b[96];
    if (! p.choices.empty())
    {
        std::string s = "int: ";
        for (size_t i = 0; i < p.choices.size() && i < 6; ++i) s += (i ? ", " : "") + std::to_string (i) + "=" + p.choices[i];
        return s;
    }
    std::snprintf (b, sizeof (b), "float %g..%g (default %g)%s%s", p.minV, p.maxV, p.defV, p.unit.empty() ? "" : " ", p.unit.c_str());
    return b;
}

Completion completeCpp (const std::string& src, int caret, bool force, bool includeHostApis)
{
    Completion c;
    caret = std::clamp (caret, 0, (int) src.size());
    int s = caret;
    while (s > 0 && idChar (src[(size_t) s - 1])) --s;
    c.start = s; c.prefix = src.substr ((size_t) s, (size_t) (caret - s));
    // inside a comment or a string: nothing
    {
        const auto ln = src.rfind ('\n', s > 0 ? (size_t) s - 1 : 0);
        const auto lineStart = ln == std::string::npos ? 0 : ln + 1;
        const auto before = src.substr (lineStart, (size_t) s - lineStart);
        if (before.find ("//") != std::string::npos) return c;
        if (std::count (before.begin(), before.end(), '"') % 2 == 1) return c;
    }
    // object before '.', '->' or '::'
    int o = s;
    std::string sep;
    if (o >= 1 && src[(size_t) o - 1] == '.') { sep = "."; o -= 1; }
    else if (o >= 2 && src.compare ((size_t) o - 2, 2, "->") == 0) { sep = "."; o -= 2; }
    else if (o >= 2 && src.compare ((size_t) o - 2, 2, "::") == 0) { sep = "::"; o -= 2; }
    if (! sep.empty())
    {
        while (o > 0 && src[(size_t) o - 1] == ' ') --o;
        int a = o; while (a > 0 && idChar (src[(size_t) a - 1])) --a;
        c.object = src.substr ((size_t) a, (size_t) (o - a));
    }
    if (sep.empty() && c.prefix.size() < (force ? 0u : 2u)) return c;
    if (! sep.empty() && c.object.empty()) return c;
    if (c.prefix.size() > 0 && std::isdigit ((unsigned char) c.prefix[0])) return c;

    const auto m = analyseCpp (src);
    auto sortItems = [&]
    {
        std::stable_sort (c.items.begin(), c.items.end(), [&] (const Item& a, const Item& b)
        {
            const int sa = matchScore (c.prefix, a.label), sb = matchScore (c.prefix, b.label);
            if (sa != sb) return sa < sb;
            return (int) a.kind < (int) b.kind;
        });
    };
    if (sep == "::")
    {
        if (c.object == "std") for (auto& f : stdFns())
        {
            const bool callable = std::strchr (f.sig, '(') != nullptr;
            const std::string insert = std::string (f.name) + (callable ? " (" : f.name == std::string ("array") ? "<" : "");
            addItem (c, f.name, insert, f.sig, callable ? Kind::Function : Kind::Type);
        }
        if (includeHostApis && c.object == "std")
            for (const auto& f : stdTypes()) addItem (c, f.name, std::string (f.name) + (std::string (f.name) == "string" ? "" : "<"), f.sig + std::string (" - ") + f.help, Kind::Type);
        if (includeHostApis && c.object == "juce")
            for (const auto& f : juceTypes())
            {
                std::string insert = f.name;
                if (insert == "AudioBuffer" || insert == "MathConstants" || insert == "Point" || insert == "Rectangle") insert += "<float>";
                if (insert == "dsp") insert += "::";
                addItem (c, f.name, insert, f.sig + std::string (" - ") + f.help, Kind::Type);
            }
        if (includeHostApis && c.object == "dsp")
            for (const auto& f : juceDspTypes())
            {
                std::string insert = f.name;
                if (insert == "FirstOrderTPTFilter" || insert == "LinkwitzRileyFilter" || insert == "StateVariableTPTFilter" || insert == "ProcessContextReplacing" || insert == "Oversampling") insert += "<float>";
                addItem (c, f.name, insert, f.sig + std::string (" - ") + f.help, Kind::Type);
            }
        if (includeHostApis && c.object == "sg")
            for (const auto& f : sgTypes())
                addItem (c, f.name, std::string (f.name) + (std::strchr (f.sig, '(') ? " (" : ""), f.sig + std::string (" - ") + f.help,
                         std::strchr (f.sig, '(') ? Kind::Function : Kind::Type);
        sortItems();
        return c;
    }
    if (sep == ".")
    {
        if (c.object == m.inName)
            for (auto& p : m.decl.ins) addItem (c, p.name, p.name + "[i]", "const float*  " + p.kind + " input - read in." + p.name + "[i]", Kind::Input);
        else if (c.object == m.outName)
            for (auto& p : m.decl.outs) addItem (c, p.name, p.name + "[i]", "float*  " + p.kind + " output - write out." + p.name + "[i] = ...", Kind::Output);
        else if (c.object == m.pName)
            for (auto& p : m.decl.params) addItem (c, p.name, p.name, paramDetail (p), Kind::Param);
        else if (c.object == m.ctxName)
            for (auto& f : ctxFields()) addItem (c, f.name, f.name, std::string (f.sig) + " - " + f.help, Kind::Field);
        else if (c.object == m.vName)
            for (auto& v : m.voice) addItem (c, v.name, v.name + (v.type == "method" ? " (" : ""), v.type == "method" ? "Voice method" : v.type + "  (per voice, reset on each note)", Kind::Member);
        else
        {
            // a local of type Voice / Context / ... used through another name
            for (auto& l : m.locals)
                if (l.name == c.object)
                {
                    if (l.type == "Voice") for (auto& v : m.voice) addItem (c, v.name, v.name, v.type, Kind::Member);
                    if (l.type == "Context") for (auto& f : ctxFields()) addItem (c, f.name, f.name, f.sig, Kind::Field);
                }
        }
        return c;
    }
    // top level: everything in scope
    for (auto& l : m.locals) addItem (c, l.name, l.name, l.type, Kind::Local);
    for (auto& f : m.functions) addItem (c, f.name, f.name + " (", f.type, Kind::Function);
    for (auto& f : helpers()) addItem (c, f.name, f.name + std::string (std::strchr (f.sig, '(') ? " (" : ""), std::string (f.sig) + " - " + f.help, std::strchr (f.sig, '(') ? Kind::Function : Kind::Constant);
    addItem (c, m.inName, m.inName + ".", "Inputs: " + std::to_string (m.decl.ins.size()) + " ports", Kind::Local);
    addItem (c, m.outName, m.outName + ".", "Outputs: " + std::to_string (m.decl.outs.size()) + " ports", Kind::Local);
    addItem (c, m.ctxName, m.ctxName + ".", "Context: note, freq, gate, sampleRate ...", Kind::Local);
    if (m.hasVoice) addItem (c, m.vName, m.vName + ".", "Voice: " + std::to_string (m.voice.size()) + " members", Kind::Local);
    addItem (c, "std", "std::", "C++ standard library (math, min/max, clamp ...)", Kind::Type);
    if (includeHostApis)
    {
        addItem (c, "juce", "juce::", "JUCE framework: audio, DSP, plugin and UI APIs", Kind::Type);
        addItem (c, "sg", "sg::", "Open Grid engine and DSP APIs", Kind::Type);
    }
    for (auto& f : macros()) addItem (c, f.name, f.name + std::string (std::strchr (f.sig, '(') ? " (" : ""), f.sig, Kind::Macro);
    for (auto& k : cppKeywords()) addItem (c, k, k, "keyword", Kind::Keyword);
    // bare std functions typed without std:: (common): offer the qualified form
    if (c.prefix.size() >= 2)
        for (auto& f : stdFns())
            if (std::strncmp (f.name, c.prefix.c_str(), c.prefix.size()) == 0)
                c.items.push_back ({ std::string ("std::") + f.name, std::string ("std::") + f.name + (std::strchr (f.sig, '(') ? " (" : ""), f.sig, Kind::Function });
    // prefix matches first, exact-case first
    sortItems();
    return c;
}

//==============================================================================
// Help line and hover
static std::string describe (const CppModel& m, const std::string& obj, const std::string& word)
{
    if (! obj.empty())
    {
        if (obj == m.inName)  for (auto& p : m.decl.ins)  if (p.name == word) return obj + "." + word + "  -  const float*  " + p.kind + " input (line " + std::to_string (p.line) + "), read " + obj + "." + word + "[i]";
        if (obj == m.outName) for (auto& p : m.decl.outs) if (p.name == word) return obj + "." + word + "  -  float*  " + p.kind + " output (line " + std::to_string (p.line) + "), write " + obj + "." + word + "[i] = ...";
        if (obj == m.pName)   for (auto& p : m.decl.params) if (p.name == word) return obj + "." + word + "  -  knob, " + paramDetail (p);
        if (obj == m.ctxName) for (auto& f : ctxFields()) if (word == f.name) return obj + "." + word + "  -  " + f.sig + ": " + f.help;
        if (obj == m.vName)   for (auto& v : m.voice) if (v.name == word) return obj + "." + word + "  -  " + v.type + " in struct Voice (line " + std::to_string (v.line) + ")";
        if (obj == "std")     for (auto& f : stdFns()) if (word == f.name) return stdSig (f) + "  -  " + f.help;
        if (obj == "juce")   for (auto& f : juceTypes()) if (word == f.name) return std::string (f.sig) + "  -  " + f.help;
        if (obj == "dsp")    for (auto& f : juceDspTypes()) if (word == f.name) return std::string (f.sig) + "  -  " + f.help;
        if (obj == "sg")     for (auto& f : sgTypes()) if (word == f.name) return std::string (f.sig) + "  -  " + f.help;
    }
    for (auto& f : helpers()) if (word == f.name) return std::string (f.sig) + "  -  " + f.help;
    for (auto& f : macros()) if (word == f.name) return std::string (f.sig) + "  -  " + f.help;
    for (auto& f : m.functions) if (word == f.name) return f.type + "  (your function, line " + std::to_string (f.line) + ")";
    if (word == "process") return "void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n) - called once per block of n samples";
    if (word == "Voice") return "struct Voice - your per-voice state, one per voice and channel, rebuilt on every new note";
    if (word == m.inName) return m.inName + " - Inputs: " + std::to_string (m.decl.ins.size()) + " ports (" + m.inName + ".Name[i])";
    if (word == m.outName) return m.outName + " - Outputs: " + std::to_string (m.decl.outs.size()) + " ports (" + m.outName + ".Name[i] = ...)";
    if (word == m.pName) return m.pName + " - Params: your knobs (" + m.pName + ".Name)";
    if (word == m.ctxName) return m.ctxName + " - Context: sampleRate, note, freq, gate, velocity, bpm ...";
    if (word == m.nName) return m.nName + " - samples in this block; loop for (int i = 0; i < " + m.nName + "; ++i)";
    if (word == "juce") return "juce - JUCE framework namespace: audio, DSP, plugin and UI APIs";
    if (word == "sg") return "sg - Open Grid engine namespace: nodes, ports, parameters and DSP helpers";
    for (auto& l : m.locals) if (l.name == word) return word + "  -  " + l.type + " (declared on line " + std::to_string (l.line) + ")";
    for (auto& f : stdFns()) if (word == f.name) return stdSig (f) + "  -  " + f.help + "  (write std::" + word + ")";
    return {};
}

static void wordAt (const std::string& src, int off, std::string& obj, std::string& word)
{
    off = std::clamp (off, 0, (int) src.size());
    int a = off, b = off;
    while (a > 0 && idChar (src[(size_t) a - 1])) --a;
    while (b < (int) src.size() && idChar (src[(size_t) b])) ++b;
    word = src.substr ((size_t) a, (size_t) (b - a));
    obj.clear();
    int o = a;
    if (o >= 1 && src[(size_t) o - 1] == '.') o -= 1;
    else if (o >= 2 && (src.compare ((size_t) o - 2, 2, "::") == 0 || src.compare ((size_t) o - 2, 2, "->") == 0)) o -= 2;
    else return;
    int s = o; while (s > 0 && idChar (src[(size_t) s - 1])) --s;
    obj = src.substr ((size_t) s, (size_t) (o - s));
}

std::string hoverCpp (const std::string& src, int offset)
{
    std::string obj, word;
    wordAt (src, offset, obj, word);
    if (word.empty()) return {};
    return describe (analyseCpp (src), obj, word);
}

std::string helpCpp (const std::string& src, int caret)
{
    caret = std::clamp (caret, 0, (int) src.size());
    // innermost unclosed '(' on this line -> signature of that call
    const auto ls = src.rfind ('\n', caret > 0 ? (size_t) caret - 1 : 0);
    const int lineStart = ls == std::string::npos || caret == 0 ? 0 : (int) ls + 1;
    int depth = 0, argIndex = 0;
    for (int i = caret - 1; i >= lineStart; --i)
    {
        const char ch = src[(size_t) i];
        if (ch == ')') ++depth;
        else if (ch == ',' && depth == 0) ++argIndex;
        else if (ch == '(')
        {
            if (depth == 0)
            {
                int e = i; while (e > lineStart && src[(size_t) e - 1] == ' ') --e;
                int a = e; while (a > lineStart && idChar (src[(size_t) a - 1])) --a;
                if (a == e) break;
                const auto name = src.substr ((size_t) a, (size_t) (e - a));
                std::string sig;
                for (auto& f : stdFns()) if (name == f.name) sig = stdSig (f) + "  -  " + f.help;
                for (auto& f : helpers()) if (name == f.name) sig = std::string (f.sig) + "  -  " + f.help;
                for (auto& f : macros()) if (name == f.name) sig = std::string (f.sig) + "  -  " + f.help;
                if (sig.empty()) { const auto m = analyseCpp (src); for (auto& f : m.functions) if (name == f.name) sig = f.type; }
                if (! sig.empty()) return sig + "   [argument " + std::to_string (argIndex + 1) + "]";
                break;
            }
            --depth;
        }
    }
    std::string obj, word;
    wordAt (src, caret, obj, word);
    if (! word.empty()) if (auto d = describe (analyseCpp (src), obj, word); ! d.empty()) return d;
    return {};
}

//==============================================================================
// Linter
std::vector<sg::cpp::Diag> lintCpp (const std::string& src)
{
    std::vector<sg::cpp::Diag> r;
    auto add = [&] (int line, bool err, const std::string& msg)
    {
        for (auto& d : r) if (d.line == line && d.message == msg) return;
        if (r.size() < 40) r.push_back ({ line, 0, err, msg });
    };
    const auto m = analyseCpp (src);
    const auto t = lex (src);
    const int n = (int) t.size();

    // 1. brackets
    {
        std::vector<const Tok*> st;
        auto match = [] (const std::string& o) { return o == "(" ? ")" : o == "[" ? "]" : "}"; };
        for (auto& k : t)
        {
            if (k.s == "(" || k.s == "[" || k.s == "{") st.push_back (&k);
            else if (k.s == ")" || k.s == "]" || k.s == "}")
            {
                if (st.empty()) { add (k.line, true, "unexpected '" + k.s + "' - there is no matching '" + (k.s == ")" ? "(" : k.s == "]" ? "[" : "{") + "' before it (one too many closing brackets)"); continue; }
                if (match (st.back()->s) != k.s)
                {
                    if (k.s == "}")
                    {
                        // a '}' is strong: everything opened after the last '{' was never closed
                        while (! st.empty() && st.back()->s != "{") { add (st.back()->line, true, "this '" + st.back()->s + "' is never closed - add the matching '" + match (st.back()->s) + "'"); st.pop_back(); }
                        if (! st.empty()) st.pop_back();
                        else add (k.line, true, "unexpected '}' - there is no matching '{' before it (one too many closing braces)");
                    }
                    else if (st.back()->s == "{")
                        add (k.line, true, "unexpected '" + k.s + "' - there is no matching '" + (k.s == ")" ? "(" : "[") + "' on this line (one too many closing brackets)");
                    else
                    {
                        add (st.back()->line, true, "'" + st.back()->s + "' opened here is closed by '" + k.s + "' on line " + std::to_string (k.line) + " - expected '" + match (st.back()->s) + "'");
                        st.pop_back();
                    }
                    continue;
                }
                st.pop_back();
            }
        }
        for (auto* o : st) add (o->line, true, "this '" + o->s + "' is never closed - add the matching '" + std::string (o->s == "(" ? ")" : o->s == "[" ? "]" : "}") + "'");
    }

    // 2. the frame every module needs
    if (m.decl.ok())
    {
        if (! m.hasVoice) add (1, true, "missing 'struct Voice { ... };' - declare it (it may be empty) to hold the per-voice state");
        if (! m.hasProcess) add (1, true, "missing 'void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)'");
    }

    // 3. member access on in / out / p / ctx / v
    std::vector<std::string> inN, outN, parN, ctxN, voiceN;
    for (auto& p : m.decl.ins) inN.push_back (p.name);
    for (auto& p : m.decl.outs) outN.push_back (p.name);
    for (auto& p : m.decl.params) parN.push_back (p.name);
    for (auto& f : ctxFields()) ctxN.push_back (f.name);
    for (auto& v : m.voice) voiceN.push_back (v.name);
    auto list = [] (const std::vector<std::string>& v)
    {
        if (v.empty()) return std::string ("none declared");
        std::string s; for (size_t i = 0; i < v.size() && i < 8; ++i) s += (i ? ", " : "") + v[i];
        return v.size() > 8 ? s + ", ..." : s;
    };
    auto unknown = [&] (const Tok& at, const std::string& obj, const std::string& name, const std::vector<std::string>& names, const std::string& what, const std::string& howToAdd)
    {
        if (std::find (names.begin(), names.end(), name) != names.end()) return false;
        const auto best = closest (name, names);
        add (at.line, true, "'" + obj + "." + name + "' does not exist - " + what + ": " + list (names) + "."
                            + (best.empty() ? " " + howToAdd : " Did you mean '" + obj + "." + best + "'?"));
        return true;
    };
    int depth = 0;
    bool inProcess = false; int processDepth = -1;
    for (int i = 0; i < n; ++i)
    {
        const auto& k = t[(size_t) i];
        if (k.s == "{") { ++depth; if (inProcess && processDepth < 0) processDepth = depth; }
        if (k.s == "}") { if (inProcess && depth == processDepth) { inProcess = false; processDepth = -1; } --depth; }
        if (k.s == "process" && i > 0 && t[(size_t) i - 1].s == "void") inProcess = true;
        if (k.t != Tok::Id || i + 2 >= n || t[(size_t) i + 1].s != "." || t[(size_t) i + 2].t != Tok::Id) continue;
        if (t[(size_t) i + 2].line != k.line) continue;          // "p." at the end of a line: still being typed
        if (i > 0 && (t[(size_t) i - 1].s == "." || t[(size_t) i - 1].s == "->")) continue;
        const auto& obj = k.s; const auto& mem = t[(size_t) i + 2];
        const auto next = i + 3 < n ? t[(size_t) i + 3].s : std::string();
        const auto next2 = i + 4 < n ? t[(size_t) i + 4].s : std::string();
        if (obj == m.inName)
        {
            if (unknown (k, obj, mem.s, inN, "the inputs are", "Declare it with SG_INPUT (audio, " + mem.s + ")")) continue;
            if (next == "=" ) add (k.line, true, "'" + obj + "." + mem.s + "' is an input - inputs are read-only (write to an output or a local variable)");
            else if (next == "[" )
            {
                // in.X[i] = ...  -> find the matching ']' then '='
                int d = 0, j = i + 3;
                for (; j < n; ++j) { if (t[(size_t) j].s == "[") ++d; if (t[(size_t) j].s == "]" && --d == 0) break; }
                if (j + 1 < n && (t[(size_t) j + 1].s == "=" || t[(size_t) j + 1].s == "+=" || t[(size_t) j + 1].s == "-=" || t[(size_t) j + 1].s == "*=" || t[(size_t) j + 1].s == "/="))
                    add (k.line, true, "'" + obj + "." + mem.s + "[...]' is an input - inputs are read-only (copy it: float x = " + obj + "." + mem.s + "[i];)");
            }
            else if (next == "+" || next == "-" || next == "*" || next == "/" || next == ";" || next == ")" || next == ",")
            {
                if (! (next == ";" || next == ")" || next == ",") || (i > 0 && (t[(size_t) i - 1].s == "*" || t[(size_t) i - 1].s == "+" || t[(size_t) i - 1].s == "-" || t[(size_t) i - 1].s == "/" || t[(size_t) i - 1].s == "=")))
                {
                    bool pointerInit = i >= 3 && t[(size_t) i - 1].s == "=" && t[(size_t) i - 3].s == "*";   // const float* x = in.X;
                    if (! pointerInit) add (k.line, true, "'" + obj + "." + mem.s + "' is the whole block of samples (a pointer) - read one sample with " + obj + "." + mem.s + "[i]");
                }
            }
        }
        else if (obj == m.outName)
        {
            if (unknown (k, obj, mem.s, outN, "the outputs are", "Declare it with SG_OUTPUT (audio, " + mem.s + ")")) continue;
            if (next == "=" || next == "+=" || next == "-=" || next == "*=") add (k.line, true, "'" + obj + "." + mem.s + "' is the whole block of samples - write one sample: " + obj + "." + mem.s + "[i] = ...");
        }
        else if (obj == m.pName)
        {
            if (unknown (k, obj, mem.s, parN, "the knobs are", "Declare it with SG_PARAM (" + mem.s + ", 0, 1, 0.5)")) continue;
            if (next == "=" ) add (k.line, true, "'" + obj + "." + mem.s + "' is a knob - knobs are read-only inside process (copy it to a local variable)");
            if (next == "[") add (k.line, true, "'" + obj + "." + mem.s + "' is one value per block, not a buffer - remove the [ ]");
        }
        else if (obj == m.ctxName)
        {
            if (unknown (k, obj, mem.s, ctxN, "Context has", "")) continue;
            if (next == "=") add (k.line, true, "'" + obj + "." + mem.s + "' is read-only (the host sets it)");
        }
        else if (obj == m.vName && m.hasVoice && inProcess)
        {
            if (unknown (k, obj, mem.s, voiceN, "struct Voice has", "Add it to struct Voice, e.g. float " + mem.s + " = 0;")) continue;
        }
        (void) next2;
    }

    // 4. statement-level checks per line (missing ';', '=' in if, integer division, allocation on the audio thread)
    {
        std::vector<std::vector<const Tok*>> byLine ((size_t) lineOfOffset (src, (int) src.size()) + 2);
        for (auto& k : t) if (k.line < (int) byLine.size()) byLine[(size_t) k.line].push_back (&k);
        int d = 0;   // brace depth at the start of each line
        std::vector<int> depthAt (byLine.size(), 0), parenAt (byLine.size(), 0);
        int paren = 0;
        for (size_t l = 1; l < byLine.size(); ++l)
        {
            depthAt[l] = d; parenAt[l] = paren;
            for (auto* k : byLine[l]) { if (k->s == "{") ++d; else if (k->s == "}") --d; else if (k->s == "(" || k->s == "[") ++paren; else if (k->s == ")" || k->s == "]") paren = std::max (0, paren - 1); }
        }
        for (size_t l = 1; l < byLine.size(); ++l)
        {
            auto& L = byLine[l];
            if (L.empty()) continue;
            const auto first = L.front()->s, last = L.back()->s;
            // missing ';': a complete statement inside a function, followed by a new statement or '}'
            if (depthAt[l] >= 1 && parenAt[l] == 0)
            {
                int bal = 0; for (auto* k : L) { if (k->s == "(" || k->s == "[") ++bal; else if (k->s == ")" || k->s == "]") --bal; }
                static const std::set<std::string> ctl { "if", "for", "while", "else", "do", "switch", "case", "default", "struct", "public", "private", "template", "SG_NAME", "SG_INPUT", "SG_OUTPUT", "SG_PARAM", "SG_CHOICE", "SG_TOGGLE", "SG_MONO", "SG_GLOBAL", "SG_DC_OFF" };
                const bool endsValue = L.back()->t == Tok::Id || L.back()->t == Tok::Num || L.back()->t == Tok::Str || last == ")" || last == "]" || last == "++" || last == "--";
                size_t nl = l + 1; while (nl < byLine.size() && byLine[nl].empty()) ++nl;
                if (bal == 0 && endsValue && ! ctl.count (first) && first != "}" && ! (L.size() >= 2 && L[L.size() - 2]->s == "else")
                    && nl < byLine.size())
                {
                    const auto* nx = byLine[nl].front();
                    const bool nextStarts = nx->t == Tok::Id || nx->s == "}" || nx->s == "++" || nx->s == "--";
                    // a declaration header or a control line whose body is on the next line: "void f (...)" / "else" / "for (...)"
                    const bool header = (last == ")" && L.size() >= 2 && L.front()->t == Tok::Id && (isTypeWord (first) || first == "void" || first == "static" || first == "inline"));
                    if (nextStarts && ! header && ! (nx->s == "else") && ! (L.size() == 1 && L.front()->t == Tok::Id && (nx->t == Tok::Id) && isTypeWord (first)))
                        add ((int) l, true, "missing ';' at the end of this line - every statement ends with a semicolon");
                }
            }
            // '=' inside if / while condition
            if ((first == "if" || first == "while" || (L.size() > 1 && L[0]->s == "}" && L[1]->s == "while")) )
            {
                int b = 0; bool started = false;
                for (size_t q = 0; q < L.size(); ++q)
                {
                    if (L[q]->s == "(") { ++b; started = true; }
                    else if (L[q]->s == ")") { if (--b == 0 && started) break; }
                    else if (b == 1 && L[q]->s == "=") { add ((int) l, false, "'=' inside the condition assigns a value - did you mean '==' (compare)?"); break; }
                }
            }
            // integer division of two integer literals
            for (size_t q = 1; q + 1 < L.size(); ++q)
                if (L[q]->s == "/" && L[q - 1]->t == Tok::Num && L[q + 1]->t == Tok::Num
                    && L[q - 1]->s.find_first_of (".eEfF") == std::string::npos && L[q + 1]->s.find_first_of (".eEfF") == std::string::npos
                    && (q < 2 || L[q - 2]->s != "."))
                {
                    const long a = std::atol (L[q - 1]->s.c_str()), b = std::atol (L[q + 1]->s.c_str());
                    if (b != 0 && a % b != 0)
                        add ((int) l, false, L[q - 1]->s + " / " + L[q + 1]->s + " is integer division and gives " + std::to_string (a / b) + " - write " + L[q - 1]->s + ".0f / " + L[q + 1]->s);
                }
            // division by literal zero
            for (size_t q = 0; q + 1 < L.size(); ++q)
                if ((L[q]->s == "/" || L[q]->s == "/=") && L[q + 1]->t == Tok::Num && std::atof (L[q + 1]->s.c_str()) == 0.0 && L[q + 1]->s.find_first_not_of ("0.fF") == std::string::npos)
                    add ((int) l, true, "division by zero - the result is Inf / NaN and silences the output");
            // memory allocation / locks inside process (audio thread)
            for (size_t q = 0; q < L.size(); ++q)
            {
                const auto& s = L[q]->s;
                static const std::set<std::string> bad { "new", "malloc", "push_back", "emplace_back", "resize", "reserve", "insert", "mutex", "lock_guard", "printf", "cout", "make_unique", "make_shared" };
                if (bad.count (s) && depthAt[l] >= 1)
                {
                    bool inProc = false;
                    for (int dl = (int) l; dl >= 1; --dl) { if (! byLine[(size_t) dl].empty() && byLine[(size_t) dl].front()->s == "struct") break;
                        bool found = false; for (auto* k : byLine[(size_t) dl]) if (k->s == "process") found = true; if (found) { inProc = true; break; } }
                    if (inProc) { add ((int) l, false, "'" + s + "' allocates memory or blocks - inside process() this runs on the audio thread and can cause clicks. Use fixed arrays in struct Voice (float buf[4096] {};)"); break; }
                }
            }
            // a float assigned from std::abs(int) etc. is fine; flag "std::min (x, 1)" type mismatch
            for (size_t q = 0; q + 5 < L.size(); ++q)
                if (L[q]->s == "std" && L[q + 1]->s == "::" && (L[q + 2]->s == "min" || L[q + 2]->s == "max" || L[q + 2]->s == "clamp") && L[q + 3]->s == "(")
                {
                    int b = 0; bool anyIntLit = false, anyFloat = false;
                    for (size_t r2 = q + 3; r2 < L.size(); ++r2)
                    {
                        if (L[r2]->s == "(") ++b; else if (L[r2]->s == ")") { if (--b == 0) break; }
                        else if (b == 1 && L[r2]->t == Tok::Num)
                        {
                            const bool isF = L[r2]->s.find_first_of (".eEfF") != std::string::npos;
                            (isF ? anyFloat : anyIntLit) = true;
                        }
                        else if (b == 1 && L[r2]->t == Tok::Id && L[r2]->s != "std") anyFloat = true;   // most variables are float here
                    }
                    if (anyIntLit && anyFloat)
                        add ((int) l, false, "std::" + L[q + 2]->s + " needs all arguments of the same type - write integer literals as floats (1.0f, 0.0f)");
                }
        }
    }
    std::stable_sort (r.begin(), r.end(), [] (const sg::cpp::Diag& a, const sg::cpp::Diag& b) { return a.line < b.line; });
    return r;
}

//==============================================================================
// Compiler messages in plain words
static std::string quoted (const std::string& msg, size_t from = 0)
{
    // first 'x' / ‘x’ / "x" in the message
    static const char* opens[] = { "'", "\xE2\x80\x98", "\"" };
    static const char* closes[] = { "'", "\xE2\x80\x99", "\"" };
    size_t best = std::string::npos; int which = -1;
    for (int k = 0; k < 3; ++k) { const auto p = msg.find (opens[k], from); if (p != std::string::npos && p < best) { best = p; which = k; } }
    if (which < 0) return {};
    const auto a = best + std::strlen (opens[which]);
    const auto b = msg.find (closes[which], a);
    return b == std::string::npos ? std::string() : msg.substr (a, b - a);
}

std::string explainCpp (const std::string& msg, const std::string& src)
{
    const auto m = analyseCpp (src);
    auto has = [&] (const char* s) { return msg.find (s) != std::string::npos; };
    std::vector<std::string> names;
    for (auto& l : m.locals) names.push_back (l.name);
    for (auto& f : m.functions) names.push_back (f.name);
    for (auto& f : helpers()) names.push_back (f.name);
    names.insert (names.end(), { m.vName, m.ctxName, m.inName, m.outName, m.pName, m.nName });
    std::string hint;
    // undeclared names
    if (has ("was not declared") || has ("undeclared identifier") || has ("C2065") || has ("C3861") || has ("identifier not found"))
    {
        auto w = quoted (msg);
        if (! w.empty())
        {
            bool isStd = false; for (auto& f : stdFns()) if (w == f.name) isStd = true;
            std::vector<std::string> members;
            for (auto& p : m.decl.ins) if (p.name == w) members.push_back (m.inName + "." + w + "[i]");
            for (auto& p : m.decl.outs) if (p.name == w) members.push_back (m.outName + "." + w + "[i]");
            for (auto& p : m.decl.params) if (p.name == w) members.push_back (m.pName + "." + w);
            for (auto& v : m.voice) if (v.name == w) members.push_back (m.vName + "." + w);
            for (auto& f : ctxFields()) if (w == f.name) members.push_back (m.ctxName + "." + w);
            if (isStd) hint = "'" + w + "' is a standard function - write std::" + w;
            else if (! members.empty()) hint = "'" + w + "' is not a plain variable - write " + members.front();
            else
            {
                // nearest name anywhere: locals, helpers, ports, knobs, voice members, ctx fields, std functions
                std::vector<std::string> plain = names, qualified = names;
                auto addQ = [&] (const std::string& n, const std::string& q) { plain.push_back (n); qualified.push_back (q); };
                for (auto& p : m.decl.ins) addQ (p.name, m.inName + "." + p.name + "[i]");
                for (auto& p : m.decl.outs) addQ (p.name, m.outName + "." + p.name + "[i]");
                for (auto& p : m.decl.params) addQ (p.name, m.pName + "." + p.name);
                for (auto& v : m.voice) addQ (v.name, m.vName + "." + v.name);
                for (auto& f : ctxFields()) addQ (f.name, m.ctxName + "." + f.name);
                for (auto& f : stdFns()) addQ (f.name, std::string ("std::") + f.name);
                const auto b = closest (w, plain);
                if (! b.empty())
                    for (size_t q = 0; q < plain.size(); ++q) if (plain[q] == b) { hint = "'" + w + "' is not defined - did you mean '" + qualified[q] + "'?"; break; }
            }
            if (hint.empty()) hint = "'" + w + "' is not defined - declare it first (e.g. float " + w + " = 0;) or check the spelling";
        }
    }
    else if (has ("has no member named") || has ("no member named") || has ("is not a member of") || has ("C2039"))
    {
        const auto w = has ("has no member named") ? quoted (msg, msg.find ("has no member named")) : quoted (msg);
        std::string in = has ("Inputs") ? "Inputs" : has ("Outputs") ? "Outputs" : has ("Params") ? "Params" : has ("Context") || has ("sg_cpp_context") ? "Context" : has ("Voice") ? "Voice" : "";
        std::vector<std::string> cands; std::string obj;
        if (in == "Inputs") { for (auto& p : m.decl.ins) cands.push_back (p.name); obj = m.inName; }
        if (in == "Outputs") { for (auto& p : m.decl.outs) cands.push_back (p.name); obj = m.outName; }
        if (in == "Params") { for (auto& p : m.decl.params) cands.push_back (p.name); obj = m.pName; }
        if (in == "Context") { for (auto& f : ctxFields()) cands.push_back (f.name); obj = m.ctxName; }
        if (in == "Voice") { for (auto& v : m.voice) cands.push_back (v.name); obj = m.vName; }
        if (! in.empty())
        {
            const auto b = closest (w, cands);
            hint = in + " has no '" + w + "'" + (b.empty() ? "" : " - did you mean '" + obj + "." + b + "'?");
            if (b.empty())
                hint += in == "Inputs" ? " - declare it with SG_INPUT (audio, " + w + ")" : in == "Outputs" ? " - declare it with SG_OUTPUT (audio, " + w + ")"
                      : in == "Params" ? " - declare it with SG_PARAM (" + w + ", 0, 1, 0.5)" : in == "Voice" ? " - add 'float " + w + " = 0;' to struct Voice" : "";
        }
    }
    else if (has ("expected ';'") || has ("C2143") || has ("missing ';'"))
        hint = "a ';' is missing - usually at the end of the previous statement (look at the line above)";
    else if (has ("expected '}'") || has ("end of input") || has ("C1075") || has ("unexpected end of file"))
        hint = "a '{' is never closed - add the missing '}' (each '{' needs one)";
    else if (has ("expected ')'") || has ("expected primary-expression"))
        hint = "the expression is incomplete or has a wrong bracket - check ( ) pairs and that every operator has a value on both sides";
    else if (has ("read-only") || has ("C3892") || has ("C2166") || has ("assignment of member") || has ("cannot assign to variable") || has ("const-qualified"))
        hint = "you are writing to something read-only - inputs, knobs and ctx can only be read; write to out.Name[i], v.member or a local variable";
    else if (has ("no matching function for call to") && (has ("min") || has ("max") || has ("clamp")))
        hint = "std::min / std::max / std::clamp need all arguments of the same type - write 1.0f instead of 1, or cast: (float) x";
    else if (has ("no matching function") || has ("C2660") || has ("too few arguments") || has ("too many arguments"))
        hint = "the call does not fit the function - check the number and types of the arguments";
    else if (has ("invalid conversion") || has ("cannot convert") || has ("C2440") || has ("C2664"))
        hint = has ("float*") || has ("const float*") ? "a whole buffer (pointer) is used where one sample is expected - add [i] (in.Name[i])"
                                                     : "the types do not match - convert explicitly, e.g. (float) x or static_cast<int> (x)";
    else if (has ("invalid operands") || has ("C2296") || has ("C2297") || has ("C2677"))
        hint = has ("float*") ? "maths on a whole buffer (pointer) - read one sample with [i]" : "these values cannot be combined with this operator - check their types";
    else if (has ("narrowing") || has ("C4244") || has ("possible loss of data"))
        hint = "a double is stored in a float (or float in int) - write float literals (0.5f) or cast: (float) value";
    else if (has ("redefinition") || has ("redeclaration") || has ("C2086") || has ("C2374"))
        hint = "this name is declared twice in the same scope - rename one, or drop the type to assign instead of declare";
    else if (has ("unused variable") || has ("C4101") || has ("C4189"))
        hint = "this variable is never used - remove it or use it";
    else if (has ("control reaches end") || has ("C4715") || has ("must return a value"))
        hint = "this function promises a value but a path ends without 'return'";
    else if (has ("subscripted value") || has ("C2109") || has ("subscript requires array"))
        hint = "[ ] is used on a single value - only buffers (in.X, out.X) and arrays can be indexed";
    else if (has ("uninitialized") || has ("C4700"))
        hint = "this variable is used before it gets a value - initialise it (float x = 0;)";
    else if (has ("does not name a type") || has ("unknown type name") || has ("C4430") || has ("C2146"))
    {
        const auto w = quoted (msg);
        hint = "'" + w + "' is not a type - use float, int, bool, double or auto" + (w == "string" || w == "vector" || w == "array" ? " (or write std::" + w + ")" : "");
    }
    else if (has ("expected unqualified-id") || has ("C2059"))
        hint = "something is in the wrong place - often a stray character, a missing name or an extra ';' after a function";
    if (hint.empty()) return msg;
    return hint + "   [compiler: " + msg + "]";
}

std::vector<sg::cpp::Diag> diagnoseCpp (const std::string& src, const std::vector<sg::cpp::Diag>& given)
{
    std::vector<sg::cpp::Diag> r;
    auto push = [&] (sg::cpp::Diag d)
    {
        for (auto& x : r) if (x.line == d.line && x.message == d.message) return;
        r.push_back (std::move (d));
    };
    for (auto d : given)
    {
        if (d.message.find ("   [compiler: ") == std::string::npos && d.message.find ("SG_") == std::string::npos) d.message = explainCpp (d.message, src);
        push (d);
    }
    // lint results on lines the compiler did not already explain (the compiler is the authority on its own lines)
    for (auto& d : lintCpp (src))
    {
        bool lineTaken = false;
        for (auto& x : given) if (x.line == d.line && x.error) lineTaken = true;
        if (! lineTaken) push (d);
    }
    std::stable_sort (r.begin(), r.end(), [] (const sg::cpp::Diag& a, const sg::cpp::Diag& b)
    {
        if (a.error != b.error) return a.error;
        return a.line < b.line;
    });
    return r;
}

//==============================================================================
std::string explainScript (const std::string& m)
{
    auto has = [&] (const char* s) { return m.find (s) != std::string::npos; };
    if (has ("unknown name") && ! has ("did you mean"))
        return m + " - declare it first: a port (in audio X / out audio Y), a knob (param), or a variable (var x = 0)";
    if (has ("expected ')'") || has ("to close")) return m + " - a bracket is missing; every '(' needs a ')'";
    if (has ("expression is incomplete")) return m + " - an operator is missing a value on one side (e.g. 'x = a +')";
    if (has ("unexpected 'end of line'")) return m + " - the line ends too early; finish the expression or remove the trailing operator";
    if (has ("arguments") && has ("takes")) return m;
    return m;
}
} // namespace sg::assist
