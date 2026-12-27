#include "../Source/UI/PanelBoundsPolicy.h"
#include <cassert>
#include <string>
#include <vector>
#include <iostream>
int main()
{
    using namespace sgui::panelbounds;
    struct Param { std::string name; };
    assert(!hasControls(std::vector<Param>{{"Unused"}}));
    assert(hasControls(std::vector<Param>{{"Unused"},{"Rate"}}));
    assert(!reachable(864,0,900,600,false,false));
    for (int h : {4028,3468}) {
        assert(reachable(290,h,292,307,false,true));
        assert(!reachable(290,h,292,307,false,false));
        assert(!reachable(300,h,292,307,false,true));
        assert(!reachable(290,h,292,0,false,true));
    }
    std::cout<<"Panel bounds regression PASS\n";
}
