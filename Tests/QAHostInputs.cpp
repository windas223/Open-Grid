#include "../Source/Core/SGBench.h"
// Standalone test translation unit. Do not separately link SGModulesBasic.cpp.
#include "../Source/Core/SGModulesBasic.cpp"
#include <iostream>
struct NumericOutput : sg::Node {
    using Node::Node;
    bool broken = false;
    void process(const sg::Ctx& c,const float* const*,float* const* out) override {
        for(int ch=0;ch<2;++ch) std::fill_n(out[ch],c.n,broken ? INFINITY : 48000.f);
    }
};
int main() {
    sg::NodeSpec numeric;
    numeric.outs={sg::pout("Rate",sg::SigType::Mod)};
    for(bool broken : {false,true}) {
        sg::bench::Options opt; opt.correctnessOnly=true;
        auto rep=sg::bench::run([&]{auto n=std::make_unique<NumericOutput>(numeric); n->broken=broken;return n;},opt);
        if((rep.fails>0)!=broken) return 4;
    }
    for (auto id : {"audio_in", "sidechain_in"}) {
        sg::NodeSpec spec;
        spec.id=id;
        spec.outs={sg::pout("Out",sg::SigType::Audio)};
        spec.params={sg::prm("Gain",-60,12,0,"dB")};
        auto factory=[&] { return std::make_unique<sg::AudioInNode>(spec); };
        for(int block : {16,64,256,1024,2048}) {
            sg::bench::detail::Rig rig(factory(),48000.f,block);
            auto signal=[](int64_t t){return float(t%101)*.005f;};
            rig.render(4099,signal);
            for(size_t i=0;i<rig.L.size();++i)
                if(rig.L[i]!=signal(i) || rig.R[i]!=signal(i)) return 1;
            rig.render(71,{});
            for(float v:rig.L) if(v!=0.f) return 2;
        }
        sg::bench::Options opt; opt.qa=true;
        auto rep=sg::bench::run(factory,opt);
        if(rep.generator || rep.fails) {std::cerr<<rep.text();return 3;}
        std::cout<<id<<" PASS\n";
    }
}
