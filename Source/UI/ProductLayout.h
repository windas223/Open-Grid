#pragma once
#include <algorithm>
#include <cmath>

namespace sgui::productlayout
{
// Bump when the Builder and product renderer contract changes.
inline constexpr const char* rendererRevision = "OG_PRODUCT_RENDERER_014_R6_STRUCTURE";
constexpr float masterMinDb = -60.0f;
constexpr float masterMaxDb = 0.0f;
inline float clampMasterDb(float db) noexcept
{
    return std::isfinite(db) ? std::clamp(db, masterMinDb, masterMaxDb) : masterMinDb;
}
constexpr int toolbarHeight = 40;
constexpr int instrumentHeaderHeight = 64;
constexpr int masterKnobSize = 56;
constexpr int pageHeight = 32;
// Reserve only the control panel's actual height; the graph gets the rest.
inline int graphHeight(int available, int controls, int gap = 8) noexcept
{
    return std::max(0, available - std::min(std::max(0, controls), std::max(0, available / 2)) - gap);
}
// A panel gets exactly the content height it needs (capped to preserve a useful graph).
// The same calculation must be used for painting, hit-testing and child bounds.
inline int fittedPanelHeight(int available, int ideal, int percent = 50) noexcept
{
    available = std::max(0, available);
    return std::min(std::max(0, ideal), int((long long)available * std::clamp(percent, 0, 100) / 100));
}
struct GraphPanelSplit { int graph, gap, panel; };
inline GraphPanelSplit splitGraphPanel(int available, int ideal, int gap = 10, int percent = 50) noexcept
{
    available = std::max(0, available);
    const int panel = fittedPanelHeight(available, ideal, percent);
    const int between = panel > 0 ? std::min(std::max(0, gap), available-panel) : 0;
    return {available-panel-between, between, panel};
}
inline bool canRestoreProductState(bool standalone, bool identityMatches) noexcept
{
    return !standalone || identityMatches;
}

// Include the complete design, even controls that extend past the saved canvas.
struct Extent
{
    int left = 0, top = 0, right = 1, bottom = 1;
    int savedW, savedH;
    Extent(int w, int h) : right(std::max(1,w)), bottom(std::max(1,h)), savedW(right), savedH(bottom) {}
    void include(int x, int y, int w, int h)
    {
        if(w<=0 || h<=0) return;
        left=std::min(left,x<0?x-16:0);
        top=std::min(top,y<0?y-16:0);
        if(x+w>savedW) right=std::max(right,x+w+16);
        if(y+h>savedH) bottom=std::max(bottom,y+h+16);
    }
    int width() const { return right-left; }
    int height() const { return bottom-top; }
};
struct Size
{
    int w,h;
    bool operator==(const Size& b) const { return w==b.w && h==b.h; }
};
inline Size designSize(int w,int h,int pages,bool /*instrument*/)
{
    return {std::max(560,w),std::max(1,h)+toolbarHeight+(pages>1?pageHeight:0)+instrumentHeaderHeight};
}
inline double fitScale(Size logical,Size available,double cap=4.0)
{
    return std::max(0.0,std::min({cap,double(available.w)/std::max(1,logical.w),double(available.h)/std::max(1,logical.h)}));
}
inline Size scaledSize(Size logical,double scale)
{
    return {std::max(1,int(std::floor(logical.w*scale))),std::max(1,int(std::floor(logical.h*scale)))};
}
}
