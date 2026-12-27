#include "../Source/Core/SGBench.h"
#include <iostream>
struct Probe final : sg::Node {
    using Node::Node;
    bool inject = false;
    void process(const sg::Ctx& c,const float* const* in,float* const* out) override {
        for(int ch=0;ch<2;++ch) std::copy_n(in[ch],c.n,out[ch]);
        if(inject && c.sr==192000.f) out[1][0]=INFINITY;
    }
};
int main(){
    sg::NodeSpec spec;
    spec.ins.resize(1); spec.ins[0].type=sg::SigType::Audio; spec.outs=spec.ins;
    for(int mode=0;mode<8;++mode){
        sg::bench::Options opt; opt.qa=mode!=3; opt.correctnessOnly=mode!=0 && mode!=4; opt.timingOnly=mode==4; opt.adaptiveQA=mode>=5; if(mode==7) opt.correctnessOnly=false;
        auto report=sg::bench::run([&]{
            auto node=std::make_unique<Probe>(spec); node->inject=mode==2 || mode==6; return node;
        },opt);
        if(mode==3 && report.wave.empty()) return 2;
        if(mode==4 && !report.wave.empty()) return 3;
        int blocks=0, extended=0, checks=0, failures=0, cpu=0;
        for(auto& row:report.results){
            if(row.group=="Silent QA"){++checks;
                int n=std::stoi(row.value);
                blocks+=n;
                extended+=(row.value.find("(extended)")!=std::string::npos);
                if(n<100 && row.value.find("P99")!=std::string::npos) return 5;
                failures+=row.verdict==sg::bench::Fail;}
            if(row.name=="CPU" || row.name.find("Denormals")==0) ++cpu;
        }
        std::cout<<mode<<" checks="<<checks<<" failed="<<failures<<" timing="<<cpu<<"\n";
        if(mode==5 && (blocks!=4*(256+256+128+32+16) || extended)) return 6;
        if(mode==6 && (blocks!=3*(256+256+128+32+16)+5*256 || extended!=3)) return 7;
        if(mode<5 && blocks!=checks*256) return 8;
        if(checks!=(mode==3?0:20) || failures!=((mode==2||mode==6)?5:0) || (cpu>0)!=(!opt.correctnessOnly)) return 1;
    }
}
