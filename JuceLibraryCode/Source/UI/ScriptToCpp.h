// =============================================================================
//  Open Grid - v71 "Convert to C++": turns a Script module into a C++ Code module source as a starting point.
//  Handles the common Script subset (header lines, var / buf state, @sample body, the usual math helpers); anything it
//  cannot translate is kept as a "// TODO port:" comment so nothing is silently lost. Plain C++ (no JUCE).
// =============================================================================
#pragma once
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace sgui::scriptconv
{
inline std::string trim (std::string s) { const auto a = s.find_first_not_of (" \t\r"); if (a == std::string::npos) return {}; const auto b = s.find_last_not_of (" \t\r"); return s.substr (a, b - a + 1); }
inline std::vector<std::string> words (const std::string& s)
{
    std::vector<std::string> w; std::string cur; bool q = false;
    for (char c : s) { if (c == '"') { q = ! q; cur += c; continue; } if (! q && (c == ' ' || c == '\t' || c == ',')) { if (! cur.empty()) w.push_back (cur), cur.clear(); } else cur += c; }
    if (! cur.empty()) w.push_back (cur);
    return w;
}

inline std::string convert (const std::string& script)
{
    std::istringstream is (script);
    std::string line, section = "header";
    std::vector<std::string> head, body, todo, vars, bufs;
    std::set<std::string> ins, outs, params, locals, state;
    std::string name = "Converted Script";
    while (std::getline (is, line))
    {
        std::string t = trim (line);
        const auto cpos = t.find ("//"); std::string comment;
        if (cpos != std::string::npos) { comment = t.substr (cpos); t = trim (t.substr (0, cpos)); }
        if (t.empty()) { if (section == "sample" && ! comment.empty()) body.push_back (comment); continue; }
        if (t[0] == '@')
        {
            if (t.rfind ("@name", 0) == 0) { name = trim (t.substr (5)); if (name.size() > 1 && name.front() == '"') name = name.substr (1, name.size() - 2); continue; }
            if (t == "@sample") { section = "sample"; continue; }
            if (t == "@global") { head.push_back ("// (the Script ran globally - @global; C++ modules run per voice)"); continue; }
            section = t.substr (1);
            todo.push_back ("section " + t + " (only @sample is converted)");
            continue;
        }
        if (section == "header")
        {
            auto w = words (t);
            if (w.empty()) continue;
            if (w[0] == "in" && w.size() >= 3) { head.push_back ("SG_INPUT  (" + w[1] + ", " + w[2] + ")"); ins.insert (w[2]); }
            else if (w[0] == "out" && w.size() >= 3) { head.push_back ("SG_OUTPUT (" + w[1] + ", " + w[2] + ")"); outs.insert (w[2]); }
            else if (w[0] == "param" && w.size() >= 5)
            {
                std::string l = "SG_PARAM  (" + w[1] + ", " + w[2] + ", " + w[3] + ", " + w[4];
                if (w.size() >= 6) l += ", " + w[5];
                head.push_back (l + ")"); params.insert (w[1]);
            }
            else if (w[0] == "choice" && w.size() >= 3)
            {
                std::string l = "SG_CHOICE (" + w[1]; for (size_t k = 2; k < w.size(); ++k) l += ", " + w[k];
                head.push_back (l + ")"); params.insert (w[1]);
            }
            else if (w[0] == "var") { for (size_t k = 1; k < w.size(); ++k) { std::string v = w[k]; if (! v.empty() && v.back() == ';') v.pop_back(); if (! v.empty()) { vars.push_back (v); state.insert (v); } } }
            else if (w[0] == "buf" && w.size() >= 2)
            {
                std::smatch m; const std::string b = w[1];
                if (std::regex_match (b, m, std::regex (R"((\w+)\[(\d+)\];?)"))) { bufs.push_back (m[1].str() + "|" + m[2].str()); state.insert (m[1].str()); }
                else todo.push_back ("buf " + b);
            }
            else if (w[0] == "ui") head.push_back ("// ui: " + t + " (Script-only display)");
            else todo.push_back (t);
            continue;
        }
        if (section != "sample") { todo.push_back (t); continue; }
        // @sample statements: rename ports / knobs / state, declare first-assigned locals
        std::string s = t;
        auto replaceWord = [&] (const std::string& from, const std::string& to)
        { s = std::regex_replace (s, std::regex ("\\b" + from + "\\b(?!\\s*\\()"), to); };
        bool hasMod = s.find ('%') != std::string::npos;
        std::istringstream ss (s); std::string stmt; std::string outLine;
        while (std::getline (ss, stmt, ';'))
        {
            stmt = trim (stmt); if (stmt.empty()) continue;
            std::smatch m;
            std::string decl;
            if (std::regex_match (stmt, m, std::regex (R"((\w+)\s*=[^=].*)")))
            {
                const std::string v = m[1].str();
                if (! ins.count (v) && ! outs.count (v) && ! params.count (v) && ! state.count (v) && ! locals.count (v)) { locals.insert (v); decl = "float "; }
            }
            s = stmt;
            for (auto& v : ins) replaceWord (v, "in." + v + "[i]");
            for (auto& v : outs) replaceWord (v, "out." + v + "[i]");
            for (auto& v : params) replaceWord (v, "p." + v);
            for (auto& v : state) replaceWord (v, "v." + v);
            replaceWord ("srate", "sr");
            replaceWord ("ch", "ctx.channel");
            outLine += decl + s + "; ";
        }
        body.push_back ("        " + trim (outLine) + (hasMod ? "   // TODO: '%' on floats -> use std::fmod" : "") + (comment.empty() ? "" : "  " + comment));
    }
    std::ostringstream o;
    o << "// Converted from a Script module by Open Grid (Convert to C++). Check it, then press Build.\n"
      << "// Script -> C++: ports / knobs keep their names, 'var' and 'buf' become per-voice state in struct Voice,\n"
      << "// the @sample code runs once per sample in process(). Lines marked TODO need a manual port.\n";
    o << "SG_NAME   (\"" << name << " (C++)\")\n";
    for (auto& h : head) o << h << "\n";
    o << "\nstruct Voice\n{\n";
    for (auto& v : vars) o << "    float " << v << " = 0;\n";
    for (auto& b : bufs) { const auto bar = b.find ('|'); o << "    std::vector<float> " << b.substr (0, bar) << " = std::vector<float> (" << b.substr (bar + 1) << ", 0.0f);\n"; }
    o << "};\n\n"
      << "// Script helpers used by the converted code\n"
      << "static inline float mix (float a, float b, float t) { return a + (b - a) * t; }\n"
      << "static inline float clamp (float x, float lo, float hi) { return std::clamp (x, lo, hi); }\n"
      << "static inline int len (const std::vector<float>& b) { return (int) b.size(); }\n"
      << "static inline float read (const std::vector<float>& b, float pos)\n{\n    const int n = (int) b.size(); float f = std::fmod (pos, (float) n); if (f < 0) f += (float) n;\n"
      << "    const int i0 = (int) f; const float fr = f - (float) i0; return b[(size_t) i0] + (b[(size_t) ((i0 + 1) % n)] - b[(size_t) i0]) * fr;\n}\n\n";
    o << "void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)\n{\n"
      << "    const float sr = (float) ctx.sampleRate;\n    (void) sr;\n    for (int i = 0; i < n; ++i)\n    {\n";
    for (auto& b : body) o << b << "\n";
    o << "    }\n}\n";
    if (! todo.empty()) { o << "\n// TODO port (not converted automatically):\n"; for (auto& t : todo) o << "//   " << t << "\n"; }
    return o.str();
}
}
