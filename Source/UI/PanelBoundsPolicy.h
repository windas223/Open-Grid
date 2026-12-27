#pragma once

namespace sgui::panelbounds
{
inline bool reachable(int width, int height, int visibleWidth, int visibleHeight,
                      bool horizontal, bool vertical)
{
    return width > 0 && height > 0 && visibleWidth > 0 && visibleHeight > 0
        && (horizontal || width <= visibleWidth)
        && (vertical || height <= visibleHeight);
}
template <typename Params>
bool hasControls(const Params& params)
{
    for (const auto& param : params)
        if (param.name != "Unused") return true;
    return false;
}
}
