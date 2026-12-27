// =============================================================================
//  Open Grid - DSP Lab graph modules: graph_region (oversampled region of a discovered graph) and equation
//  (a discovered typed-genome primitive). Compiled inside SGEngine.cpp (no project re-save needed).
// =============================================================================
#pragma once
#include "SGGraphUniversal.h"

namespace sg
{
void registerGraphModules (Registry& r)
{
    using sg::discovery::graph::oscillator::modules::RegionNode;
    using sg::discovery::graph::oscillator::modules::EquationNode;
    reg<RegionNode> (r, RegionNode::describe());
    reg<EquationNode> (r, EquationNode::describe());
    using sg::discovery::graph::oscillator::modules::GraphControlNode;
    reg<GraphControlNode> (r, GraphControlNode::describe());
}
}
