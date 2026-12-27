#include "../Source/Core/SGBench.h"
#include <cassert>
#include <iostream>
struct ProbeNode : sg::Node {
    bool raw;
    ProbeNode(const sg::NodeSpec& s,bool r):Node(s),raw(r){}
    void process(const sg::Ctx& c,const float* const* in,float* const* out) override {
        for(int i=0;i<c.n;++i) out[0][i]=out[1][i]=raw?p(0):in[0][i];
    }
};
int main(){
    sg::NodeSpec spec; spec.params={sg::prm("Gain",0,1,0)};
    sg::PortSpec port; port.name="Gain"; port.type=sg::SigType::Mod; port.param=0; spec.ins={port}; spec.outs={sg::pout("Out",sg::SigType::Audio)};
    for(float rate:{44100.f,48000.f,96000.f,192000.f}) for(int block:{16,64,256,1024}) for(bool raw:{false,true}) for(bool off:{false,true}) {
        sg::bench::detail::Rig rig(std::make_unique<ProbeNode>(spec,raw),rate,block);
        rig.rampProbeParam=0; rig.rampFrom=0; rig.rampTo=1; rig.rampOff=off;
        rig.render(block,{});
        const int n=std::max(block, int(rate*.006f));
        rig.render(n,{},[&](int64_t t){if(t==block){rig.rampJump=t;rig.n->setParam(0,1);if(off)rig.n->snapSmoothing();}});
        assert(rig.rampMismatch==0 && rig.rampSamplesChecked==n && rig.rampPortFed);
        assert((rig.reads.raw>0)==raw);
        for(int i=0;i<n;++i){float expected=raw||off?1.f:std::min(1.f,float(i+1)/std::round(rate*.0015f));assert(std::abs(rig.L[i]-expected)<1e-5f);}
    }
    std::cout<<"64 QA ramp path configurations passed\n";
}
