#pragma once
#include "SGBench.h"
#include "SGSequencer.h"

namespace sg::qa2 {
inline const char* layout(int measured,int failed,int warnings,int missing)
{
    return failed ? "FAIL" : missing || !measured ? "INCOMPLETE" : warnings ? "WARN" : "PASS";
}
inline bool uncertain(const std::string& name)
{
    return name.rfind("Non-harmonic residual",0)==0 || name.rfind("DC offset ",0)==0;
}
inline const char* evaluate(const bench::Report& r, bool timing, bool functional, bool slow)
{
    bool review=false, warning=slow, evidence=false, control=false;
    for(const auto& item:r.results)
    {
        if(item.verdict==bench::Info) continue;
        evidence=true;
        control |= item.name=="Control output";
        if(item.verdict==bench::Fail && !timing && uncertain(item.name)) review=true;
        else if(item.verdict==bench::Fail) return "FAIL";
        else if(item.verdict==bench::Warn) warning=true;
    }
    if(review) return "REVIEW";
    if(!evidence || (!timing && control && !functional)) return "INCOMPLETE";
    return warning ? "WARN" : "PASS";
}

// A fresh node for every run. No host state, audio device or live graph.
inline std::string sequence(const std::string& id)
{
    const bool step=id=="step_seq";
    auto node=Registry::get().create(id);
    if(!node || node->spec.ins.size()<3 || node->spec.outs.size()!=(step?3u:6u)) return "port contract";
    auto* seq=dynamic_cast<SequencerNode*>(node.get());
    if(!step && !seq) return "factory";
    GlobalInfo g{}; MidiBus bus; g.midiOut=&bus; g.playing=true; g.bpm=120; g.numHeld=1;
    Ctx c{}; c.gi=&g; c.n=64; c.perVoice=false; c.sr=48000;
    float zeros[64]{}, pulse[64]{1}, high[64], data[12][64]{};
    std::fill_n(high,64,1.f);
    float* out[12]; for(int i=0;i<12;++i) out[i]=data[i];
    if(seq){
        SeqPattern pattern; pattern.notes.push_back({0,.25f,60,1.f});
        seq->setPattern(pattern); seq->setParam(SequencerNode::pOutput,0);
    }else{
        node->setParam(0,2); node->setParam(5,.75f); node->setParam(6,-.5f);
    }
    node->prepare(c.sr);
    const int clock=step?0:1, run=step?2:0, reset=step?1:2;
    auto render=[&](unsigned mask,bool edge,bool enabled,bool restart=false){
        const float* in[6]{};
        for(int ch=0;ch<2;++ch){
            in[2*clock+ch]=edge?pulse:zeros;
            in[2*run+ch]=enabled?high:zeros;
            in[2*reset+ch]=restart?pulse:zeros;
        }
        node->connectedIns.store(mask);
        node->beginBlock(g); node->process(c,in,out);
        for(int j=0;j<(step?6:12);++j) for(float v:data[j]) if(!std::isfinite(v))return false;
        return true;
    };
    auto silent=[&]{
        for(int j=0;j<(step?6:12);++j) for(float v:data[j]) if(v!=0.f)return false;
        return true;
    };
    for(int mode=0;mode<(step?2:5);++mode){
        node->setParam(step?3:(int)SequencerNode::pPlay,(float)mode);
        if(!render(0,false,true)||!silent()||bus.count.load()||node->interceptsHostNotes()) return "disconnected";
    }
    const unsigned wires=(1u<<clock)|(1u<<run);
    if(!render(wires,false,true)||!silent())return "before clock";
    if(!render(wires,true,true)||data[2][0]!=1.f||data[0][0]!=(step?.75f:60.f))return "first step";
    if(seq && (bus.count.load()!=1||bus.ev[0].status!=0x90))return "note on";
    if(step && (!render(wires,true,true)||data[0][0]!=-.5f))return "advance";
    if(!render(wires|(1u<<reset),false,true,true)||!silent())return "reset";
    if(!render(wires,true,true)||data[2][0]!=1.f||data[0][0]!=(step?.75f:60.f))return "restart";
    if(!render(wires,false,false)||!silent())return "Run low";
    if(!render(1u<<clock,true,false)||data[2][0]!=1.f)return "clock only";
    if(!render(0,false,false)||!silent())return "disconnect";
    if(seq && (bus.count.load()!=6||bus.ev[5].status!=0x80||bus.ev[5].d1!=60))return "note off";
    return {};
}

inline std::string bins(bool input)
{
    auto node=Registry::get().create(input?"fft_bins_in":"fft_bins_out");
    if(!node || (input ? node->spec.ins.size()!=6 || node->spec.outs.size()!=6 : node->spec.ins.size()!=2))
        return "FFT port contract";
    node->prepare(48000);
    float source[4][3]={{1,3,7},{2,6,9},{0,4,0},{0,8,2}}, dest[4][3]={};
    const float* src[4]; float* dst[4];
    for(int j=0;j<4;++j){src[j]=source[j];dst[j]=dest[j];}
    GlobalInfo g{};
    g.specIn=src; g.specOut=dst; g.specBins=3; g.specNumIn=g.specNumOut=1;
    g.blockOffset=1; g.specBinHz=50;
    Ctx c{}; c.gi=&g; c.n=2; c.perVoice=false;
    float x[12][2]={}, y[12][2]={};
    const float* in[12]; float* out[12];
    for(int j=0;j<12;++j){in[j]=x[j];out[j]=y[j];}
    if(!input){
        for(int j=0;j<4;++j) for(int k=0;k<2;++k)x[j][k]=source[j][k+1];
        node->process(c,in,nullptr);
        for(int j=0;j<4;++j) for(int k=1;k<=2;++k)
            if(dest[j][k]!=source[j][k])return "stereo complex reconstruction";
        node->setParam(1,1);
        x[0][0]=5; x[2][0]=1.57079633f;
        node->process(c,in,nullptr);
        if(!(std::abs(dest[0][1]-3)<1e-5 && std::abs(dest[2][1]-9)<1e-5))return "polar accumulation";
        return {};
    }
    auto run=[&](unsigned mask){node->connectedIns.store(mask);node->process(c,in,out);};
    run(0);
    for(int j=0;j<4;++j) for(int k=0;k<2;++k)
        if(y[j][k]!=source[j][k+1])return "stereo source";
    if(y[4][0]!=5 || y[5][0]!=10)return "magnitude";
    x[0][0]=12; x[2][0]=5; run(3);
    if(y[4][0]!=13)return "complex override";
    x[4][0]=7; x[6][0]=1.57079633f; run(15);
    if(!(std::abs(y[0][0])<1e-5 && std::abs(y[2][0]-7)<1e-5))return "polar override";
    x[8][0]=-1; x[9][0]=99; run(16);
    if(y[0][0]!=1 || y[1][0]!=9)return "bin clamp";
    x[10][0]=99; run(48);
    if(y[0][0]!=7 || y[10][0]!=100)return "Hz override";
    return {};
}
}
