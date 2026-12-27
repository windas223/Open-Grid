#pragma once

#include "SGDspGraphGenome.h"

namespace sg::discovery::graph
{
inline std::optional<std::string> source (const Genome& g, bool native, bool instrument = false, bool spectral = false,
    const std::vector<std::string>* parameterNames = nullptr)
{
    if ((parameterNames && parameterNames->size() != g.parameters.size()) || ! g.valid() || g.inputs.size() > 16 || g.outputs.size() > 16 || g.parameters.size() > (instrument ? 63 : 64)) return {};
    std::string text = native ? "SG_NAME (\"Research graph\")\nSG_DC_OFF\n" : "@name \"Research graph\"\n@dc off\n";
    const auto name = [] (const char* prefix, size_t i) { return prefix + std::to_string (i + 1); };
    const auto port = [&] (const char* macro, const char* keyword, Domain domain, const std::string& id)
    {
        const auto type = domain == Domain::signal ? "audio" : "mod";
        return native ? std::string (macro) + "(" + type + ", " + id + ")\n"
                      : std::string (keyword) + " " + type + " " + id + "\n";
    };
    if (! instrument)
        for (size_t i = 0; i < g.inputs.size(); ++i)
            text += port ("SG_INPUT ", "in", spectral && i == 2 ? Domain::phase : g.inputs[i], name ("In", i));
    for (size_t i = 0; i < g.outputs.size(); ++i) text += port ("SG_OUTPUT ", "out", *g.domain (g.outputs[i]), name ("Out", i));
    if (instrument) text += native ? "SG_PARAM (Trim, 0, 2, 1)\n" : "param Trim 0 2 1\n";
    for (size_t i = 0; i < g.parameters.size(); ++i)
    {
        const auto& p = g.parameters[i];
        const auto id = parameterNames ? (*parameterNames)[i] : name ("Param", i);
        if (id.empty()) continue;
        text += native ? "SG_PARAM (" + id + ", " + number (p.minimum) + ", " + number (p.maximum) + ", " + number (p.value) + ")\n"
                       : "param " + id + " " + number (p.minimum) + " " + number (p.maximum) + " " + number (p.value) + "\n";
    }
    if (native)
    {
        if (instrument) text += "SG_UI (knob, Trim)\n";
        for (size_t i = 0; i < g.parameters.size(); ++i)
        {
            const auto id = parameterNames ? (*parameterNames)[i] : name ("Param", i);
            if (! id.empty()) text += "SG_UI (knob, " + id + ")\n";
        }
        // Output names may be rewritten by specialized exporters; keep their panel generation separate.
    }
    const auto state = [&](size_t i) { return (native ? "v." : "") + name ("st", i); };
    if (native) text += "struct Voice {\n";
    if (instrument)
    {
        text += native ? "double env = 0;\n" : "var voiceEnv;\n";
        for (size_t i = 0; i < g.inputs.size(); ++i)
            text += native ? "double " + name ("osc", i) + " = 0;\n" : "var " + name ("osc", i) + ";\n";
    }
    for (size_t i = 0; i < g.instructions.size(); ++i)
    {
        const auto& n = g.instructions[i];
        if (n.kind != Kind::history && (n.kind != Kind::operation || ! stateful (n.op))) continue;
        text += native ? "double " + name ("st", i) + " = " + number (n.kind == Kind::history ? n.value : 0) + ";\n"
                       : "var " + state (i) + ";\n";
    }
    if (native) text += "};\nvoid process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)\n{\nfor (int i=0;i<n;++i) {\n";
    else
    {
        text += "@init\n";
        for (size_t i = 0; i < g.instructions.size(); ++i)
            if (g.instructions[i].kind == Kind::history) text += state (i) + " = " + number (g.instructions[i].value) + ";\n";
        text += "@sample\n";
    }
    const auto reg = [&](size_t i) { return name ("r", i); };
    const auto write = [&](const std::string& dest, const std::string& expr)
    {
        text += (native ? "const double " : "") + dest + " = " + expr + ";\n";
    };
    const auto limit = [&](const std::string& value, double min, double max)
    {
        return native ? "std::clamp(double(" + value + "),double(" + number (min) + "),double(" + number (max) + "))"
                      : "clamp(" + value + "," + number (min) + "," + number (max) + ")";
    };
    if (instrument)
        text += native ? "v.env += std::min(1.0,150.0/ctx.sampleRate)*(ctx.gate*ctx.velocity-v.env);\n"
                       : "voiceEnv = voiceEnv+min(1,150/srate)*(gate*vel-voiceEnv);\n";
    for (size_t i = 0; i < g.inputs.size(); ++i)
    {
        if (! instrument)
        {
            write (reg (i), (native ? "in." : "") + name ("In", i) + (native ? "[i]" : ""));
            continue;
        }
        const auto osc = (native ? "v." : "") + name ("osc", i);
        const auto hz = (native ? "double(ctx.freq)/ctx.sampleRate" : "freq/srate");
        text += osc + " = " + osc + "+" + (native ? "std::min(0.45," : "min(0.45,")
            + number (1.0 + double (i) * 0.5) + "*(" + hz + "));\n";
        text += osc + " = " + osc + "-" + (native ? "std::floor(" : "floor(") + osc + ");\n";
        write (reg (i), g.inputs[i] == Domain::phase ? osc
            : (native ? "std::sin(" : "sin(") + std::string ("6.283185307179586*") + osc + ")");
    }
    for (size_t i = 0; i < g.instructions.size(); ++i)
    {
        const auto& n = g.instructions[i];
        const auto dest = reg (g.inputs.size() + i);
        std::string expr;
        switch (n.kind)
        {
            case Kind::constant: expr = number (n.value); break;
            case Kind::parameter:
            {
                const auto id = parameterNames ? (*parameterNames)[n.a] : name ("Param", n.a);
                expr = id.empty() ? number (g.parameters[n.a].value) : (native ? "p." : "") + id;
                break;
            }
            case Kind::history: expr = state (i); break;
            case Kind::clamp: expr = limit (reg (n.a), n.value, n.upper); break;
            case Kind::operation: expr = expression (n.op, reg (n.a), reg (n.b), native, state (i)); break;
        }
        write (dest, expr);
        if (n.kind == Kind::operation && stateful (n.op))
            text += state (i) + " = " + limit (n.op == Op::leaky ? dest : reg (n.a), -4, 4) + ";\n";
    }
    for (size_t i = 0; i < g.instructions.size(); ++i)
        if (g.instructions[i].kind == Kind::history) text += state (i) + " = " + reg (g.instructions[i].a) + ";\n";
    for (size_t i = 0; i < g.outputs.size(); ++i)
        text += (native ? "out." : "") + name ("Out", i) + (native ? "[i]" : "") + " = " + reg (g.outputs[i])
            + (instrument ? (native ? "*p.Trim*v.env*0.32" : "*Trim*voiceEnv*0.32") : "") + ";\n";
    return text + (native ? "}\n}\n" : "");
}
}
