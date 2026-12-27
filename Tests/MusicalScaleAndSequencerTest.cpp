#include "../Source/Core/SGEngine.h"
#include "../Source/Core/SGMusicalScale.h"
#include "../Source/Core/SGSequencer.h"
#include <cassert>
#include <iostream>
using namespace sg;

int main()
{
    using namespace musicalscale;
    const std::array<std::vector<int>,10> expected{{
        {0,1,2,3,4,5,6,7,8,9,10,11},{0,2,4,5,7,9,11},{0,2,3,5,7,8,10},
        {0,2,4,7,9},{0,3,5,7,10},{0,2,3,5,7,9,10},{0,2,4,5,7,9,10},
        {0,2,3,5,7,8,11},{0,2,4,6,7,9,11},{0,2,4,6,8,10}}};
    for(int scale=0;scale<10;++scale)
        for(int root=0;root<12;++root)
            for(int pitch=0;pitch<128;++pitch) {
                const int degree=(pitch-root+12)%12;
                assert(contains(pitch,masks[scale],root)==(std::find(expected[scale].begin(),expected[scale].end(),degree)!=expected[scale].end()));
                const int q=quantizeMidi(pitch,scale,root);
                assert(q>=0&&q<=127&&contains(q,masks[scale],root));
                if(contains(pitch,masks[scale],root)) assert(q==pitch);
            }
    auto quant=Registry::get().create("scale_quant");
    assert(quant); quant->prepare(48000);
    float pitch[128], L[128]{},R[128]{};
    for(int i=0;i<128;++i)pitch[i]=float(i);
    const float* in[]{pitch,pitch}; float* out[]{L,R};
    VoiceInfo vi{}; GlobalInfo gi{}; Ctx ctx;ctx.n=128;ctx.gi=&gi;ctx.vi=&vi;
    for(int scale=0;scale<10;++scale)
        for(int root=0;root<12;++root){
            quant->setParam(0,float(scale)); quant->setParam(1,float(root));
            quant->process(ctx,in,out);
            for(int i=0;i<128;++i){
                const int expected=nearest(i,masks[scale],root,-1000012,1000012,true);
                assert(L[i]==float(expected)&&R[i]==L[i]);
            }
        }
    auto node=Registry::get().create("sequencer");
    auto* seq=dynamic_cast<SequencerNode*>(node.get());assert(seq);
    float run[64],clock[64],reset[64]{}; std::fill_n(run,64,1.f);std::fill_n(clock,64,1.f);
    const float* si[]{run,run,clock,clock,reset,reset};
    float buffers[12][64]{}; float* so[12]; for(int i=0;i<12;++i)so[i]=buffers[i];
    ctx.n=64;ctx.perVoice=false;
    seq->connectedIns.store(2);
    for(int scale=0;scale<10;++scale){
        for(int root=0;root<12;++root){
            for(int note : {0,1,60,61,65,66,70,126,127}){
                SeqPattern pattern;pattern.notes.push_back({0,.25f,note,1.f});
                auto rev=seq->patternRevision();
                seq->setPattern(pattern); assert(seq->patternRevision()==rev+1);
                seq->prepare(48000);
                seq->setParam(SequencerNode::pPlay,4);seq->setParam(SequencerNode::pOutput,2);
                seq->setParam(SequencerNode::pScale,float(scale));seq->setParam(SequencerNode::pRoot,float(root));
                seq->beginBlock(gi); seq->process(ctx,si,so);
                if(buffers[2][63]<=0 || buffers[0][63]!=quantizeMidi(note,scale,root)){
                    std::cerr<<"Sequencer output mismatch scale="<<scale<<" root="<<root<<" note="<<note<<" got="<<buffers[0][63]<<" gate="<<buffers[2][63]<<"\n";return 1;
                }
            }
        }
    }
    MidiBus bus;gi.midiOut=&bus;gi.playing=true;gi.numHeld=1;
    seq->connectedIns.store(0);seq->setParam(SequencerNode::pOutput,0);
    for(int mode=0;mode<5;++mode){
        seq->setParam(SequencerNode::pPlay,float(mode));
        assert(!seq->interceptsHostNotes());
        seq->beginBlock(gi); seq->process(ctx,si,so);
        for(auto& channel:buffers)for(float v:channel)assert(v==0);
        assert(bus.count.load()==0);
    }
    seq->setParam(SequencerNode::pPlay,1);
    seq->connectedIns.store(1);seq->beginBlock(gi);seq->process(ctx,si,so);
    assert(bus.count.load()==1 && bus.ev[0].status==0x90);
    seq->connectedIns.store(0);seq->process(ctx,si,so);
    assert(bus.count.load()==2 && bus.ev[1].status==0x80);
    for(auto& channel:buffers)for(float v:channel)assert(v==0);
    auto step=Registry::get().create("step_seq");assert(step);
    step->prepare(48000);
    step->setParam(0,2);step->setParam(3,1);step->setParam(2,.25f);
    step->setParam(5,.9f);step->setParam(6,-.5f);
    float sc[64]{},sr[64]{},sgate[64];std::fill_n(sgate,64,1.f);
    const float* stepIn[]{sc,sc,sr,sr,sgate,sgate};
    float stepBuf[6][64]{};float* stepOut[6];for(int i=0;i<6;++i)stepOut[i]=stepBuf[i];
    auto process=[&]{step->process(ctx,stepIn,stepOut);};
    for(int mode=0;mode<2;++mode){
        step->setParam(3,float(mode));process();
        for(auto& channel:stepBuf)for(float v:channel)assert(v==0);
    }
    step->connectedIns.store(5);
    process(); assert(stepBuf[2][63]==0.f); // no clock => no gate
    sc[0]=1.f;process(); assert(stepBuf[2][0]==1.f && stepBuf[0][63]>.89f);
    sc[0]=0.f;process();
    sc[0]=1.f;process(); assert(stepBuf[2][0]==1.f && stepBuf[2][63]==0.f && stepBuf[0][63]<-.49f);
    sc[0]=0.f;process();
    step->setParam(4,1000.f);sc[0]=1.f;process();
    assert(stepBuf[0][0]<-.49f && stepBuf[0][63]<.89f); // glide actually slews
    std::fill_n(sgate,64,0.f);process();assert(stepBuf[2][0]==0.f && stepBuf[2][63]==0.f);
    step->connectedIns.store(1);sc[0]=1;process();assert(stepBuf[2][0]==1);
    step->connectedIns.store(0);process();
    for(auto& channel:stepBuf)for(float v:channel)assert(v==0);
    std::cout<<"Step Sequencer external clock, gate duration, glide and Run passed\n";
    std::cout<<"Scale mask, 15,360 Scale Quantize inputs and 1,080 clocked sequencer patterns passed\n";
}
