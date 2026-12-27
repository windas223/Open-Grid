#pragma once
#include "../Core/SGNode.h"
namespace sgui::gridcontrol {
inline void applyKnob(sg::Node& node,int index,float norm)
{
    node.setParam(index,node.spec.params[(size_t)index].fromNorm(std::clamp(norm,0.f,1.f)));
}
inline void applyChoice(sg::Node& node,int index,int menuId)
{
    node.setParam(index,float(menuId-1));
}
enum class Probe { ok, fixed, noWrite, noRestore };
inline Probe probe(sg::Node& node,int index,bool choice)
{
    const auto& spec=node.spec.params[(size_t)index];
    const float original=node.p(index);
    if(spec.maxV<=spec.minV || (choice && spec.choices.size()<2))return Probe::fixed;
    const bool up=spec.toNorm(original)<.5f;
    const float expected=choice ? float(up ? spec.choices.size()-1 : 0) : spec.fromNorm(up?1.f:0.f);
    if(original==expected)return Probe::fixed;
    if(choice)applyChoice(node,index,int(expected)+1);
    else applyKnob(node,index,up?1.f:0.f);
    const auto actual=node.p(index);
    node.setParam(index,original);
    if(node.p(index)!=original)return Probe::noRestore;
    return std::isfinite(actual) && actual!=original && std::abs(actual-expected)<=1.e-5f*(1.f+std::abs(expected))
        ? Probe::ok : Probe::noWrite;
}
}
