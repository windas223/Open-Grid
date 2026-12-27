#pragma once
#include "../Core/SGEngine.h"

namespace sgui::modulecontrols
{
inline bool primaryInput(const sg::PortSpec& p)
{
    return p.def != sg::DefSrc::Constant || p.type == sg::SigType::Pitch ||
           p.type == sg::SigType::Gate || p.name == "Pitch" || p.name == "Gate" ||
           p.name == "Velocity" || p.name == "Clock" || p.name == "Run" ||
           p.name == "Reset" || p.name == "Sync" || p.name == "Trig" ||
           p.name == "Trigger" || p.name == "Sidechain" || p.name == "FM";
}

inline bool primaryInput(const sg::NodeSpec& spec, const sg::PortSpec& p)
{
    if (primaryInput(p)) return true;
    if (spec.cat != sg::Category::FFT || !p.autoMod) return false;
    return p.name == "Feedback" || p.name == "Threshold" || p.name == "Reduction" ||
           p.name == "Formant Shift" || p.name == "Resolution" || p.name == "Depth" ||
           p.name == "Separation" || p.name == "Phase" || p.name == "Smooth";
}

// Only hide controls whose dependency is known. A normal parameter input may
// still be edited without a cable, so it must never be treated as redundant.
inline int externalFmPort(const sg::NodeSpec& spec)
{
    if (spec.cat != sg::Category::Filter) return -1;
    for (int i = 0; i < (int)spec.ins.size(); ++i)
    {
        const auto& p = spec.ins[(size_t)i];
        if (p.name == "FM" && p.type == sg::SigType::Audio && p.param == -1 && !p.autoMod && p.def == sg::DefSrc::Constant && p.defValue == 0.f)
            return i;
    }
    return -1;
}
inline bool isExternalFmControl(const sg::NodeSpec& spec, int param)
{
    if (param < 0 || param >= (int)spec.params.size() || externalFmPort(spec) < 0) return false;
    const auto& name = spec.params[(size_t)param].name;
    return name == "FM Amt" || name == "FM Mode";
}
inline bool fmConnected(const sg::NodeSpec& spec, int nodeId, const std::vector<sg::Cable>& cables)
{
    const int port = externalFmPort(spec);
    if (port < 0) return false;
    for (const auto& cable : cables)
        if (cable.dstNode == nodeId && cable.dstPort == port) return true;
    return false;
}
inline bool fmConnected(const sg::Patch& patch, const sg::PatchNode& node)
{
    return node.node && fmConnected(node.node->spec, node.id, patch.cables);
}
inline bool advancedOnly(const sg::NodeSpec& spec, int param)
{
    if (param < 0 || param >= (int)spec.params.size()) return true;
    const auto& name = spec.params[(size_t)param].name;
    return name == "Unused" || (spec.id == "svf" && (name == "Character" || name == "Quality"));
}
inline bool visible(const sg::NodeSpec& spec, int param, bool fmWired)
{
    return !advancedOnly(spec, param) && (!isExternalFmControl(spec, param) || fmWired);
}
inline bool visible(const sg::Patch& patch, const sg::PatchNode& node, int param)
{
    return node.node && visible(node.node->spec, param, fmConnected(patch, node));
}
}
