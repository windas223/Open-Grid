#include "../Source/Core/SGBench.h"
#include <cassert>
#include <iostream>
struct Offset : sg::Node {
    using Node::Node;
    void process(const sg::Ctx& c,const float* const* in,float* const* out) override {
        for(int i=0;i<c.n;++i){out[0][i]=in[0][i];out[1][i]=in[1][i]+.1f;}
    }
};
int main(){
    using namespace sg::bench;
    std::vector<double> p(24001);
    p[7000]=1; p[14000]=.5; p[21000]=.25;
    assert(detail::foldPower(p,7000,48000,48000)==0);
    p[20000]=.125; // fourth harmonic at 28 kHz folds to 20 kHz
    assert(detail::foldPower(p,7000,48000,48000)==.125);
    sg::NodeSpec spec; spec.ins={sg::pin("In",sg::SigType::Audio)};spec.outs={sg::pout("Out",sg::SigType::Audio)};
    Options opt; opt.correctnessOnly=true;
    auto r=run([&]{return std::make_unique<Offset>(spec);},opt);
    bool l=false,right=false;
    for(auto& row:r.results){
        if(row.name=="DC offset L") l=row.verdict==Pass;
        if(row.name=="DC offset R") right=row.verdict==Fail;
    }
    assert(l && right);
    std::cout<<"Fold bins and stereo DC PASS\n";
}
