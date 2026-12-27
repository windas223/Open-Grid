// =============================================================================
//  Open Grid - Matrix 10 registration (DSP in SGMatrix10.h). Compiled inside SGEngine.cpp.
// =============================================================================
#pragma once
#include "SGMatrix10.h"

namespace sg
{
void registerMatrix10Modules (Registry& r)
{
    reg<Matrix10Node> (r, m10::matrix10Spec());
}
} // namespace sg
