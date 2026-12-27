// Portable smoke test: independent process per registered native module.
// Does not certify correctness, UI operation, or audio quality.
#include "../Source/Core/SGBench.h"
#include <iostream>
#include <set>
int main(int argc,char** argv)
{
    using namespace sg;
    auto& registry=Registry::get();
    if(argc==1) {
        for(const auto& t:registry.all()) std::cout<<t->spec.id<<"\n";
        return 0;
    }
    const auto* t=registry.find(argv[1]);
    if(!t) return 2;
    const auto& s=t->spec;
    auto n=registry.create(s.id);
    if(!n || n->numParams()!=int(s.params.size())) return 3;
    int bad=0;
    for(int p=0;p<n->numParams();++p){
        const auto& spec=s.params[size_t(p)];
        if(!std::isfinite(spec.minV)||!std::isfinite(spec.maxV)||!std::isfinite(spec.defV)||spec.maxV<spec.minV||spec.defV<spec.minV||spec.defV>spec.maxV||
           (spec.isChoice() && (spec.minV!=0||spec.maxV!=float(spec.choices.size()-1)))) {
            std::cout<<"BAD_SPEC "<<p<<" "<<spec.name<<" "<<spec.minV<<" "<<spec.maxV<<" "<<spec.defV<<"\n"; ++bad;
        }
        for(float x:{0.f,.5f,1.f}){
            const auto v=spec.fromNorm(x); n->setParam(p,v);
            if(!std::isfinite(v)||!std::isfinite(n->p(p))||std::abs(v-n->p(p))>1.e-5f*(1.f+std::abs(v))) {
                std::cout<<"BAD_PARAM "<<p<<" "<<spec.name<<" "<<v<<" "<<n->p(p)<<"\n"; ++bad;
            }
        }
        n->setParam(p,spec.defV);
    }
    for(const auto& port:s.ins) if(port.param>=n->numParams() || port.param< -1){std::cout<<"BAD_PORT "<<port.name<<"\n";++bad;}
    // Context-dependent nodes need dedicated fixture, not arbitrary synthetic input.
    if(s.cat==Category::Plugin||s.cat==Category::FFT||s.midiNode||s.isAudioOut||s.id=="cpp_code"||s.id=="script"||
       s.id=="group"||s.id=="group_in"||s.id=="group_out"||s.id=="table_rec"||s.id=="table_read"||s.id=="feedback") {
        std::cout<<"SKIP_CONTEXT "<<s.id<<"\n"; return bad?1:0;
    }
    if(n->safetyMemoryBytes(1,48000)>256u*1024u*1024u){std::cout<<"SKIP_MEMORY "<<s.id<<"\n";return bad?1:0;}
    n->reserveVoices(1);
    bench::detail::Rig rig(std::move(n),48000,64);
    rig.gi.numActiveVoices=1;
    rig.noteOn(60); rig.scanOnly=true; rig.capture=false;
    double maxPeak=0;
    for(int block=0;block<64;++block){
        rig.render(64,[](int64_t i){return .2f*std::sin(float(i)*.041f)+.1f*std::sin(float(i)*.101f);});
        for(float value:rig.outBuf) if(std::isfinite(value)) maxPeak=std::max(maxPeak,double(std::abs(value)));
    }
    if(!s.outs.empty() && maxPeak<=1e-8) {
        // A second fixture supplies real signal types to otherwise unconnected ports.
        // Leave parameter-linked inputs at their actual knob default.
        auto& node=*rig.n;
        auto& gi=rig.gi;
        for(int block=0;block<128;++block) {
            const int pos=block*64;
            gi.sampleCounter=pos; gi.ppq=double(pos)/24000.0; gi.blockSize=64;
            gi.heldNotes[0]=60; gi.numHeld=1; gi.lastKey=60;
            node.blockStart(1.f,gi);
            for(size_t p=0;p<s.ins.size();++p){
                const auto& port=s.ins[p];
                for(int i=0;i<64;++i) {
                    const int t=pos+i; float v=0;
                    if(port.autoMod) v=0;
                    else if(port.def==DefSrc::NotePitch) v=60;
                    else if(port.def==DefSrc::NoteGate) v=1;
                    else if(port.def==DefSrc::Velocity) v=.8f;
                    else if(port.param>=0) v=node.p(port.param);
                    else if(port.type==SigType::Audio) v=.25f*std::sin(float(t)*.05f);
                    else if(port.type==SigType::Phase) v=float(t%256)/256.f;
                    else if(port.type==SigType::Pitch) v=60+2.f*std::sin(float(t)*.001f);
                    else if(port.type==SigType::Mod) v=.3f+.2f*std::sin(float(t)*.013f);
                    else if(port.name=="Reset"||port.name=="Clear") v=0;
                    else if(port.name=="Run"||port.name=="Enable") v=1;
                    else v=t%256<64?1.f:0.f;
                    rig.inBuf[(2*p)*64+i]=v; rig.inBuf[(2*p+1)*64+i]=v;
                }
            }
            std::fill(rig.outBuf.begin(),rig.outBuf.end(),0.f);
            Ctx c; c.n=64;c.sr=48000;c.voice=0;c.vi=&rig.vi;c.gi=&gi;c.perVoice=!s.forceGlobal;
            node.process(c,rig.ip.data(),rig.op.data());
            for(float value:rig.outBuf) {
                if(!std::isfinite(value)) ++rig.invalid;
                else maxPeak=std::max(maxPeak,double(std::abs(value)));
            }
        }
        if(maxPeak<=1e-8) std::cout<<"SILENT_NEEDS_FIXTURE "<<s.id<<"\n";
        else std::cout<<"ACTIVE_WITH_INPUT_FIXTURE "<<s.id<<"\n";
    }
    if(rig.invalid){std::cout<<"NONFINITE "<<rig.invalid<<"\n";++bad;}
    std::cout<<(bad?"FAIL ":"PASS ")<<s.id<<" params="<<s.params.size()<<"\n";
    return bad?1:0;
}
