#pragma once
#include "SGEngine.h"
#include "SGMutatorNeural.h"
#include <random>
#include <chrono>
#include <array>
#include <unordered_map>

namespace sg::mutator {
struct Options { int category = 0, complexity = 1; float strength = .35f; unsigned seed = 1; bool preservePitch = true; int character = 0; bool macros = true; };
struct Result { bool ok = false; double rms = 0, peak = 0, cpu = 0, score = 0, dc = 0, brightness = 0, stereo = 0, tail = 0; };
inline int port(const std::vector<PortSpec>& ports, SigType type) { for (int i=0;i<(int)ports.size();++i) if(ports[i].type==type) return i; return -1; }
inline bool wire(Patch& p, int a, int b, SigType type) {
    auto* x=p.find(a); auto* y=p.find(b); if(!x||!y) return false;
    return p.connect(a,port(x->node->spec.outs,type),b,port(y->node->spec.ins,type));
}
inline void param(PatchNode* n, const std::string& name, float value) {
    if(!n) return; const auto& ps=n->node->spec.params;
    for(int i=0;i<(int)ps.size();++i) if(ps[i].name==name) n->node->setParam(i,clampf(value,ps[i].minV,ps[i].maxV));
}
inline void vary(Patch& p, const Options& o, std::mt19937& rng) {
    std::uniform_real_distribution<float> u(-1,1);
    for(auto& n:p.nodes) {
        if(n.type=="audio_out" || n.type=="audio_in" || n.node->spec.midiNode || n.parent>=0) continue;
        const auto& s=n.node->spec;
        for(int i=0;i<(int)s.params.size();++i) {
            const auto& q=s.params[i];
            if(n.isLocked(i)||q.isChoice()||q.isInt||q.name.find("Feedback")!=std::string::npos||q.name.find("Gain")!=std::string::npos||q.name.find("Level")!=std::string::npos||q.name.find("Uni ")!=std::string::npos) continue;
            if(o.preservePitch && (i==s.tuneOct||i==s.tuneSemi||i==s.tuneCents||q.unit=="st"||q.unit=="ct"||q.name.find("Ratio")!=std::string::npos)) continue;
            if(q.name=="Mix"||q.name=="Cutoff"||q.name=="Resonance"||q.name=="Attack"||q.name=="Decay"||q.name=="Sustain"||q.name=="Release"||q.name=="Morph"||q.name=="Shape"||q.name=="Position"||q.name=="Drive"||(!o.preservePitch&&(i==s.tuneCents||q.unit=="ct")))
                n.node->setParam(i,q.fromNorm(q.toNorm(n.node->p(i))+u(rng)*o.strength*.22f));
        }
        n.node->snapSmoothing();
    }
}
inline bool eligible(const NodeSpec& s) {
    return !s.hidden && !s.midiNode && !s.breaksCycle && !s.forceGlobal && s.cat!=Category::Plugin &&
        s.id!="sampler" && s.id!="resynth" && s.id!="resynth_x" && s.id!="granular" &&
        s.id.find("script")==std::string::npos && s.id.find("cpp")==std::string::npos && s.id.find("code")==std::string::npos && s.editor!="juce_dsp";
}
inline std::string pick(Category cat,bool source,std::mt19937& rng) {
    std::vector<std::string> ids; for(auto& t:Registry::get().all()) {const auto& s=t->spec;
        if(!eligible(s)||s.cat!=cat||port(s.outs,SigType::Audio)<0) continue;
        if(source ? s.tunePitchPort<0 : port(s.ins,SigType::Audio)<0) continue; ids.push_back(s.id);}
    std::sort(ids.begin(),ids.end()); return ids.empty()?std::string{}:ids[rng()%ids.size()];
}
inline bool insertStage(Patch& p,Category cat,std::mt19937& rng) {
    std::vector<Cable> edges; for(auto c:p.cables){auto* a=p.find(c.srcNode);auto* b=p.find(c.dstNode);
        if(a&&b&&a->parent<0&&b->parent<0&&(p.settings.gridMode==GridMode::AudioFX||(!a->global&&!b->global))&&a->node->spec.outs[c.srcPort].type==SigType::Audio&&b->node->spec.ins[c.dstPort].type==SigType::Audio)edges.push_back(c);}
    if(edges.empty())return false; auto c=edges[rng()%edges.size()]; auto* a=p.find(c.srcNode); auto* b=p.find(c.dstNode);
    auto id=pick(cat,false,rng); if(id.empty())return false; auto* n=p.add(id,(a->x+b->x)*.5f,(a->y+b->y)*.5f+180);if(!n)return false;
    int nid=n->id; if(!p.connect(c.srcNode,c.srcPort,nid,port(n->node->spec.ins,SigType::Audio))||!p.connect(nid,port(n->node->spec.outs,SigType::Audio),c.dstNode,c.dstPort)){p.remove(nid);return false;}p.disconnect(c);return true;
}
inline bool addMotion(Patch& p,std::mt19937& rng) {
    std::vector<std::pair<int,int>> targets; for(auto& n:p.nodes)if(n.parent<0&&!n.global)for(int i=0;i<(int)n.node->spec.ins.size();++i){auto& q=n.node->spec.ins[i];if(q.type!=SigType::Mod||q.param<0||n.isLocked(q.param))continue;
        if(q.name!="Pan"&&q.name!="Mix"&&q.name!="Morph"&&q.name!="Position")continue;
        if(std::none_of(p.cables.begin(),p.cables.end(),[&](const Cable& c){return c.dstNode==n.id&&c.dstPort==i;}))targets.emplace_back(n.id,i);}
    if(targets.empty())return false;auto t=targets[rng()%targets.size()];auto* dst=p.find(t.first);auto* n=p.add("lfo",dst->x,dst->y+240);if(!n)return false;param(n,"Rate",.15f+float(rng()%300)/100.f);param(n,"Depth",.12f);if(!p.connect(n->id,0,t.first,t.second)){p.remove(n->id);return false;}return true;
}
inline void mapMacros(Patch& p) {
    int m=0; for(auto& n:p.nodes)for(int i=0;i<(int)n.node->spec.params.size()&&m<4;++i){auto& q=n.node->spec.params[i];if(n.isLocked(i)||q.isChoice()||q.isInt)continue;if(q.name!="Cutoff"&&q.name!="Morph"&&q.name!="Mix"&&q.name!="Drive")continue;
        float v=q.toNorm(n.node->p(i));p.macroMaps.push_back({m++,n.id,i,std::max(0.f,v-.15f),std::min(1.f,v+.15f)});}
}
// Blend matching module parameters between independently validated parents.
inline void crossover(Patch& p,const Patch& donor,const Options& o,std::mt19937& rng) {
    if(o.strength<=0||p.settings.gridMode!=donor.settings.gridMode)return;
    for(auto& n:p.nodes){if(n.parent>=0||n.node->spec.midiNode||n.type=="audio_out"||n.type=="audio_in")continue;
        std::vector<const PatchNode*> matches;for(auto& d:donor.nodes)if(d.type==n.type&&d.parent<0)matches.push_back(&d);
        if(matches.empty())continue;auto* d=matches[rng()%matches.size()];auto& spec=n.node->spec;
        for(int i=0;i<(int)spec.params.size();++i){auto& q=spec.params[i];if(n.isLocked(i)||q.isChoice()||q.isInt)continue;
            if(q.name!="Cutoff"&&q.name!="Morph"&&q.name!="Mix"&&q.name!="Attack"&&q.name!="Decay"&&q.name!="Release"&&q.name!="Sustain"&&q.name!="Shape")continue;
            float a=q.toNorm(n.node->p(i)),b=q.toNorm(d->node->p(i));n.node->setParam(i,q.fromNorm(std::clamp(a+(b-a)*o.strength,0.f,1.f)));}n.node->snapSmoothing();}
}
// Transfer a contiguous donor audio chain (up to six stages), preserving the recipient graph.
inline bool topologyCrossover(Patch& p,const Patch& donor,std::mt19937& rng) {
    if(p.nodes.size()>36||p.settings.gridMode!=donor.settings.gridMode)return false;
    auto stage=[&](const PatchNode* n){return n&&n->parent<0&&(donor.settings.gridMode==GridMode::AudioFX||!n->global)&&eligible(n->node->spec)&&(n->node->spec.cat==Category::FX||n->node->spec.cat==Category::Filter)&&port(n->node->spec.ins,SigType::Audio)>=0&&port(n->node->spec.outs,SigType::Audio)>=0;};
    std::vector<const PatchNode*> starts;for(auto& n:donor.nodes)if(stage(&n))starts.push_back(&n);if(starts.empty())return false;
    std::vector<const PatchNode*> chain{starts[rng()%starts.size()]};
    while(chain.size()<6 && p.nodes.size()+chain.size()<40){const PatchNode* next=nullptr;for(auto& c:donor.cables)if(c.srcNode==chain.back()->id&&c.srcPort==port(chain.back()->node->spec.outs,SigType::Audio)){auto* n=donor.find(c.dstNode);if(stage(n)&&c.dstPort==port(n->node->spec.ins,SigType::Audio)&&std::find(chain.begin(),chain.end(),n)==chain.end()){next=n;break;}}if(!next)break;chain.push_back(next);}
    std::vector<Cable> edges;for(auto c:p.cables){auto* a=p.find(c.srcNode);auto* b=p.find(c.dstNode);if(a&&b&&a->parent<0&&b->parent<0&&(p.settings.gridMode==GridMode::AudioFX||(!a->global&&!b->global))&&a->node->spec.outs[c.srcPort].type==SigType::Audio&&b->node->spec.ins[c.dstPort].type==SigType::Audio&&b->lockedParams.empty())edges.push_back(c);}
    if(edges.empty())return false;auto edge=edges[rng()%edges.size()];std::vector<int> added;int prev=edge.srcNode,prevPort=edge.srcPort;auto rollback=[&]{for(int id:added)p.remove(id);return false;};
    for(auto* d:chain){auto* n=p.add(d->type,p.find(edge.srcNode)->x+120.f*float(added.size()+1),p.find(edge.srcNode)->y+180);if(!n)return rollback();added.push_back(n->id);for(int i=0;i<n->node->numParams();++i)n->node->setParam(i,d->node->p(i));n->node->snapSmoothing();if(!p.connect(prev,prevPort,n->id,port(n->node->spec.ins,SigType::Audio)))return rollback();prev=n->id;prevPort=port(n->node->spec.outs,SigType::Audio);}
    if(!p.connect(prev,prevPort,edge.dstNode,edge.dstPort))return rollback();p.disconnect(edge);return true;
}
inline void mutateGraph(Patch& p,const Options& o,std::mt19937& rng) {
    vary(p,o,rng); if(o.strength<=0||p.nodes.size()>40)return; int count=1+int(o.strength*2);for(int i=0;i<count;++i)if(float(rng()%100)/100.f<o.strength)insertStage(p,(rng()%2)?Category::FX:Category::Filter,rng);if(o.strength>.4f)addMotion(p,rng);
}
inline bool isEffect(const Options& o) { return o.category >= 4; }
inline bool matchesType(const Patch& p,const Options& o) { return p.settings.gridMode==(isEffect(o)?GridMode::AudioFX:GridMode::Instrument); }
inline std::string effectStage(int category,std::mt19937& rng) {
    const std::vector<std::vector<std::string>> families={{},{"compressor","limiter"},{"distortion","wavefolder"},{"svf","spectral_filter"},{"delay","delay_line"},{"reverb"},{"chorus","flanger","phaser"},{"spectral_filter"},{"ott"}};
    int k=category-4; if(k>0&&k<int(families.size())) { auto& ids=families[k]; return ids[rng()%ids.size()]; }
    return pick(Category::FX,false,rng);
}
inline bool generate(Patch& p,const Options& o,std::mt19937& rng) {
    p.clear(); p.settings=PatchSettings{}; p.settings.voices=o.category==1?1:4; p.panelData.clear();
    auto add=[&](const std::string& id,int x,int y){auto* n=p.add(id,(float)x,(float)y);return n?n->id:-1;};
    bool fx=isEffect(o); if(fx){p.settings.gridMode=GridMode::AudioFX;p.settings.voices=1;}
    auto osc=[&](){auto id=pick(o.character==3&&rng()%2?Category::Spectral:Category::Osc,true,rng);return id.empty()?pick(Category::Osc,true,rng):id;};
    int last=add(fx?"audio_in":osc(),40,100); if(last<0)return false; int x=300;
    if(!fx){if(o.complexity>0){int mix=add("mixer4",x,100);if(mix<0||!p.connect(last,port(p.find(last)->node->spec.outs,SigType::Audio),mix,0))return false;
        int layers=o.complexity+1;for(int i=1;i<layers;++i){int v=add(osc(),40,100+i*240);if(v<0||!p.connect(v,port(p.find(v)->node->spec.outs,SigType::Audio),mix,i))return false;param(p.find(v),"Level",.5f);}param(p.find(mix),"Master",-6.f);last=mix;x+=260;}
        int f=add(pick(Category::Filter,false,rng),x,100);if(f<0||!wire(p,last,f,SigType::Audio))return false;last=f;x+=260;
        int e=add("adsr",x-260,400),a=add("vca",x,100);if(e<0||a<0||!wire(p,last,a,SigType::Audio)||!p.connect(e,0,a,1))return false;
        param(p.find(e),"Attack",o.category==2?350.f:5.f);param(p.find(e),"Release",o.category==2?1200.f:120.f);if(o.category==3){param(p.find(e),"Decay",160);param(p.find(e),"Sustain",.05f);}last=a;x+=260;
    }
    if(o.complexity>0){int pan=add("pan",x,100);if(pan<0||!wire(p,last,pan,SigType::Audio))return false;last=pan;x+=260;addMotion(p,rng);}
    for(int i=0;i<(fx?o.complexity+1:o.complexity);++i){int f=add(fx&&i==0?effectStage(o.category,rng):pick(Category::FX,false,rng),x,100);if(f<0||!wire(p,last,f,SigType::Audio))return false;p.find(f)->global=true;last=f;x+=260;}
    int out=add("audio_out",x,100);if(out<0||!wire(p,last,out,SigType::Audio))return false;p.find(out)->node->setParam(0,fx?0:-12);vary(p,o,rng);if(o.macros)mapMacros(p);return true;
}
inline NeuralRanker::Features describe(const Patch& p,const Options& o) {
    NeuralRanker::Features f{}; f[0]=std::min(1.f,float(p.nodes.size())/40); f[1]=std::min(1.f,float(p.cables.size())/80); f[2]=o.strength; f[3]=o.complexity/2.f;
    f[4+std::clamp(o.category,0,4)]=1; if(isEffect(o)) f[4]=std::clamp(float(o.category-4)/9.f,0.f,1.f); f[9+std::clamp(o.character,0,3)]=1;
    for(const auto& n:p.nodes){const auto& s=n.node->spec; int k=s.cat==Category::Osc?13:s.cat==Category::Spectral?14:s.cat==Category::Filter?15:s.cat==Category::FX?16:17; f[k]+=0.1f;
        for(int i=0;i<(int)s.params.size();++i){const auto& q=s.params[i]; int j=q.name=="Cutoff"?18:q.name=="Attack"?19:q.name=="Release"?20:q.name=="Mix"?21:q.name=="Drive"?22:-1; if(j>=0)f[j]+=.1f*q.toNorm(n.node->p(i));}}
    // Two rounds of directed, typed message passing, pooled independently of node IDs.
    std::vector<std::array<float,4>> h(p.nodes.size()), next(h.size());
    std::unordered_map<int,size_t> ids;
    for(size_t i=0;i<h.size();++i){auto& n=p.nodes[i];ids[n.id]=i;auto c=n.node->spec.cat;h[i]={c==Category::Osc||c==Category::Spectral?1.f:0.f,c==Category::Filter?1.f:0.f,c==Category::FX?1.f:0.f,0.f};}
    for(int round=0;round<2;++round){next=h;std::vector<unsigned> degree(h.size(),1);for(auto& c:p.cables){auto a=ids.find(c.srcNode),b=ids.find(c.dstNode);if(a==ids.end()||b==ids.end()||c.srcPort<0||size_t(c.srcPort)>=p.nodes[a->second].node->spec.outs.size())continue;auto type=p.nodes[a->second].node->spec.outs[c.srcPort].type;auto i=a->second,j=b->second;++degree[j];if(type==SigType::Audio)for(int k=0;k<3;++k)next[j][k]+=h[i][k];else next[j][3]+=1.f+h[i][3];}for(size_t i=0;i<h.size();++i)for(int k=0;k<4;++k)next[i][k]=std::clamp(next[i][k]/degree[i],0.f,1.f);h.swap(next);}
    for(int k=0;k<4;++k){float sum=0;for(auto& a:h)sum+=a[k];f[14+k]=h.empty()?0.f:sum/float(h.size());}
    f[23]=std::min(1.f,float(p.settings.voices)/16); for(auto& v:f)v=std::isfinite(v)?std::clamp(v,0.f,1.f):0.f; return f;
}
inline bool domainWarning(const std::string& w) { return w.find("runs per voice: it gets the voices")!=std::string::npos || w.find("Post-voice signal")!=std::string::npos; }
inline Result validate(Patch& p, const Options& o = {}, const std::atomic<bool>* cancel = nullptr, int note = 60, double rate = 48000) {
    Result r; if(!matchesType(p,o))return r; if(cancel&&cancel->load())return r; for(auto& n:p.nodes)n.node->snapSmoothing();
    Engine e(1); e.patchMemoryBudget=64u*1024u*1024u; e.prepare(rate,128); auto report=e.rebuild(p); if(!report.ok||report.numFeedback>0||report.numLive<2)return r; for(const auto& w:report.warnings)if(domainWarning(w))return r;
    std::array<float,128> l{},rr{},in{},inR{};float* out[]={l.data(),rr.data()};const float* inputs[]={in.data(),inR.data()}; double sum=0, mean[2]{}, diff=0, side=0, tail=0, prev[2]{}; int count=0;
    auto start=std::chrono::steady_clock::now();
    std::mt19937 noise(12345); std::uniform_real_distribution<float> white(-1.f,1.f);
    for(int b=0;b<512;++b){if(cancel&&cancel->load())return r;for(int i=0;i<128;++i){double t=(b*128+i)/rate; float v=0,w=0;if(isEffect(o)&&b<320){if(b<64){v=.2f*std::sin(6.283185307*220*t);w=.2f*std::sin(6.283185307*330*t);}else if(b<128){v=w=(i==0&&b%8==0)?.5f:0.f;}else if(b<192){v=.15f*white(noise);w=.15f*white(noise);}else if(b<256){v=.12f*std::sin(6.283185307*(100*t+400*t*t));w=v;}else{v=.12f*(std::sin(6.283185307*110*t)+std::sin(6.283185307*880*t));w=v;}}in[i]=v;inR[i]=w;} l.fill(0);rr.fill(0);MidiEv ev{0,(uint8_t)(b==0?0x90:0x80),(uint8_t)note,100};e.process(out,2,inputs,2,nullptr,0,128,&ev,(!isEffect(o)&&(b==0||b==320))?1:0);for(int c=0;c<2;++c)for(int i=0;i<128;++i){double v=out[c][i];mean[c]+=v;diff+=(v-prev[c])*(v-prev[c]);prev[c]=v;if(c==0)side+=(v-rr[i])*(v-rr[i]);if(b>=480)tail+=v*v;if(!std::isfinite(v)||std::abs(v)>1.5)return r;r.peak=std::max(r.peak,std::abs(v));sum+=v*v;++count;}}
    r.cpu=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()/(65536.0/rate);r.rms=std::sqrt(sum/count);r.dc=std::max(std::abs(mean[0]),std::abs(mean[1]))/(count/2);r.brightness=std::sqrt(diff/std::max(sum,1e-12));r.stereo=std::sqrt(side/std::max(sum,1e-12));r.tail=std::sqrt(tail/(32*128*2));r.ok=r.rms>0.0001&&r.peak<=1.0&&r.cpu<.8&&r.dc<.03;double target=o.character==1?.12:o.character==2?.65:.3;r.score=1.0/(1.0+std::abs(std::log(std::max(r.rms,1e-9)/.08))+.5*std::abs(r.brightness-target)+.15*r.tail+.25*r.cpu);return r;
}
}
