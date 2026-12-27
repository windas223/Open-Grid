#include "../Source/UI/ModuleControlPolicy.h"
#include <cassert>
#include <iostream>

int main()
{
    using namespace sg;
    using namespace sgui::modulecontrols;
    NodeSpec svf;
    svf.id = "svf"; svf.cat = Category::Filter;
    svf.ins = { pin("In", SigType::Audio), pin("FM",SigType::Audio) };
    svf.params = { prm("Cutoff",0,100,60), choice("Mode",{"LP","HP"}),
                   prm("FM Amt",0,6,0), choice("FM Mode",{"Linear","Exponential"}),
                   choice("Character",{"Analog","Clean"}), choice("Quality",{"Normal","HQ"}), prm("Unused",0,1,0) };
    assert(externalFmPort(svf)==1);
    std::vector<Cable> cables{{1,0,42,0},{1,0,99,1}};
    assert(!fmConnected(svf,42,cables));
    for (int stage=0; stage<3; ++stage)
    {
        if (stage==1) cables.push_back({1,0,42,1});
        if (stage==2) cables.pop_back();
        const bool connected=fmConnected(svf,42,cables);
        assert(connected==(stage==1));
        assert(visible(svf,0,connected) && visible(svf,1,connected));
        assert(visible(svf,2,connected)==connected);
        assert(visible(svf,3,connected)==connected);
        assert(!visible(svf,4,connected) && !visible(svf,5,connected) && !visible(svf,6,connected));
        assert(!visible(svf,-1,connected) && !visible(svf,9,connected));
    }
    // Never hide filter quality or character globally; those actually change DSP.
    auto ladder=svf; ladder.id="ladder";
    assert(visible(ladder,4,false) && visible(ladder,5,false));
    // Don't infer dependencies in modules with oscillator/internal FM or nonzero input defaults.
    auto osc=svf; osc.id="osc"; osc.cat=Category::Osc;
    assert(externalFmPort(osc)<0 && visible(osc,2,false) && visible(osc,3,false));
    auto other=ladder; other.ins[1].defValue=1.f;
    assert(externalFmPort(other)<0 && visible(other,2,false));
    other=ladder; other.ins[1].param=2;
    assert(externalFmPort(other)<0 && visible(other,2,false));
    other=ladder; other.ins.pop_back();
    assert(externalFmPort(other)<0 && visible(other,2,false));
    std::cout << "Module Control Policy: disconnected/connected/re-disconnected, SVF, unrelated controls, internal FM: PASS\n";
}
