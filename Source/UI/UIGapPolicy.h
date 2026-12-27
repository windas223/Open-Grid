#pragma once
#include <algorithm>
#include <array>
namespace sgui::uigap {
constexpr int cols=48, rows=32;
using Mask=std::array<std::array<bool,cols>,rows>;
struct Region { int x=0,y=0,w=0,h=0; int area() const { return w*h; } };
// Largest rectangle of quiet cells. Ignore thin borders and gutters.
inline Region largest(const Mask& quiet)
{
    Region best;
    std::array<int,cols> heights{};
    for(int y=0;y<rows;++y)
        for(int x=0;x<cols;++x){
            heights[x]=quiet[y][x]?heights[x]+1:0;
            int h=heights[x];
            for(int left=x;left>=0 && h>=5;--left){
                h=std::min(h,heights[left]);
                const int w=x-left+1;
                if(w>=9 && h>=5 && w*h>best.area())best={left,y-h+1,w,h};
            }
        }
    return best;
}
inline bool large(Region r){ return r.area()*100>=18*cols*rows; }
// Exclude only tiles whose centre belongs to a known plot. Search again
// across the entire remaining mask so smaller, separate gaps survive.
inline Region outsidePlot(Mask quiet,int width,int height,int left,int top,int right,int bottom)
{
    for(int y=0;y<rows;++y) for(int x=0;x<cols;++x){
        const int px=(2*x+1)*width/(2*cols), py=(2*y+1)*height/(2*rows);
        if(px>=left && px<right && py>=top && py<bottom) quiet[y][x]=false;
    }
    return largest(quiet);
}
// Never shrink controls. Keep the original shelf when it is already full.
inline int shelfInset(int available,int used)
{
    const int spare=available-used;
    return used>0 && spare>=std::max(96,available/5) ? spare/2 : 0;
}
}
