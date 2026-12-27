#include "../Source/Core/SGBench.h"
#include "../Source/Core/SGModulesBasic.cpp"
#include <iostream>
using namespace sg;
struct Fixture : Node {
    using Node::Node;
    unsigned seed=1;
    int pos=0;
    float history[8]{};
    void process(const Ctx& c,const float* const* in,float* const* out) override {
        for(int i=0;i<c.n;++i){
            float v=0;
            if(spec.id=="noise") {
                seed=seed*1664525u+1013904223u;
                v=float(seed>>8)/16777216.f-.5f;
            } else if(spec.id=="step") v=in[0][i]*dbToGain(p(0));
            else {
                v=history[pos]+(spec.id=="echo"?.25f:0.f)*in[0][i];
                history[pos]=in[0][i];pos=(pos+1)%8;
            }
            out[0][i]=out[1][i]=v;
        }
    }
};
int main(){
    int bad=0;
    for(std::string id:{"gain","step","noise","echo","delay"}){
        NodeSpec s; s.id=id; s.outs={pout("Out",SigType::Audio)};
        if(id!="noise") s.ins={pin("In",SigType::Audio)};
        if(id=="gain"||id=="step"){
            s.ins.push_back(pin("Gain",SigType::Mod,0));
            s.params={prm("Gain",-60,24,0,"dB"),choice("Units",{"dB","Linear"})};
        }
        bench::Options opt; opt.correctnessOnly=true;
        auto rep=bench::run([&]()->std::unique_ptr<Node>{
            if(id=="gain") return std::make_unique<GainNode>(s);
            return std::make_unique<Fixture>(s);
        },opt);
        bool found=false;
        for(auto& row:rep.results) {
            if ((id=="noise" && (row.name=="Pitch applicability" || row.name=="Non-harmonic residual across the keyboard"))
                || ((id=="step"||id=="gain") && row.name=="Knob changes (zipper)")
                || ((id=="delay"||id=="echo") && row.name=="Latency")) {
                found=true;
                std::cout<<id<<" "<<row.value<<" verdict="<<row.verdict<<"\n";
                if(row.verdict!=(id=="noise"?bench::Info:id=="step"||id=="delay"?bench::Warn:bench::Pass)) ++bad;
            }
        }
        if(!found) ++bad;
    }
    return bad;
}
