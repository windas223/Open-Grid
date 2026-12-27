#include "../Source/UI/UIGapPolicy.h"
#include <cassert>
#include <iostream>
using namespace sgui::uigap;
int main(){
    Mask m{};
    assert(!large(largest(m)));
    for(auto& row:m) row.fill(true);
    assert(largest(m).area()==cols*rows);
    for(int y=0;y<rows;y++)for(int x=0;x<cols;x++)
        m[y][x]=x>=7 && x<43 && y>=11 && y<19;
    auto r=largest(m);
    assert(large(r)&&r.x==7&&r.y==11&&r.w==36&&r.h==8);
    for(int x=0;x<cols;x++)m[14][x]=false;
    assert(!large(largest(m)));
    assert(shelfInset(900,600)==150 && shelfInset(900,850)==0);
    for(int width:{900,1280,1920})for(int used=1;used<=width;++used){
        int offset=shelfInset(width,used);
        assert(offset>=0 && offset+used<=width);
    }
    for(auto& row:m) row.fill(true);
    assert(outsidePlot(m,480,320,0,0,480,320).area()==0);
    assert(outsidePlot(m,480,320,0,0,0,0).area()==cols*rows);
    for(auto& row:m) row[30]=false;
    auto outside=outsidePlot(m,480,320,0,0,300,320);
    assert(large(outside) && outside.x==31 && outside.w==17);
    std::cout<<"UI gap policy PASS\n";
}
