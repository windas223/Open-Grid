#include "../Source/Core/SGModulesOsc.cpp"
#include "../Source/Core/SGBench.h"
#include <iostream>
int main(){
    using namespace sg;
    NodeSpec spec;
    spec.id="true_black_box";
    spec.params={prm("Evolution",0,1,.2f),prm("Freedom",0,1,.5f),prm("Complexity",0,1,.5f),prm("Memory",0,1,.5f),prm("Volume",0,1,.063f),prm("A",-1,1,0),prm("B",-1,1,0),prm("Continuity",0,1,.5f),choice("Mode",{"Evolve","Freeze"},1)};
    spec.ins={pin("Pitch",SigType::Pitch,-1,InMode::Add,DefSrc::NotePitch),pin("A",SigType::Mod,5),pin("B",SigType::Mod,6),pin("Memory",SigType::Mod,3),pin("Freedom",SigType::Mod,1),pin("Volume",SigType::Mod,4)};
    spec.outs={pout("Out",SigType::Audio),pout("CV",SigType::Mod),pout("Gain",SigType::Mod)};
    auto start=std::chrono::steady_clock::now();
    for(int pass=0;pass<4;++pass){
        auto node=std::make_unique<TrueBlackBoxNode>(spec);
        auto* ptr=node.get();
        bench::detail::Rig rig(std::move(node),48000.f);
        rig.measure=true;
        rig.noteOn(60);
        ptr->beginBlock(rig.gi);
        rig.render(24000,{});
        uint32_t seed=123;
        ptr->publish(blackbox::mutate(ptr->read(),seed,.2));
        ptr->beginBlock(rig.gi);
        rig.render(24000,{});
        if(rig.invalid || bench::detail::peak(rig.L)==0) return 1;
        if(!pass) for(auto* channel:{&rig.L,&rig.R}) std::cout.write((char*)channel->data(),channel->size()*sizeof(float));
    }
    std::cerr<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<" seconds\n";
}
