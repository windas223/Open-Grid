#pragma once
#include "SGNode.h"
namespace sg {
// Global stereo effect sequencer. Pattern publication follows the existing RTObject contract.
class ChronoflowNode final : public Node {
public:
    static constexpr int steps=128;
    enum P { Mix, Length, Rate, Swing, Clock, Seed, Smooth, Feedback, Drive, Tone };
    struct Cell { float amount=0, probability=1; };
    struct Runtime { float amount=0; std::atomic<int> head{-1}; };
    struct Lane { std::vector<Cell> cells=std::vector<Cell>(16); int direction=0; std::shared_ptr<Runtime> rt=std::make_shared<Runtime>(); };
    using Pattern=std::vector<Lane>;
    static const char* laneName(int i) { static const char* names[]={"Gate","Drive","Filter","Echo","Repeat","Reverse","Orbit","Crush"}; return i<8?names[i]:"Select FX"; }
    explicit ChronoflowNode(const NodeSpec& s):Node(s) { ui.resize(8); rack.resize(8); publish(); }
    struct LaneProcessor {
        std::unique_ptr<Node> node;
        std::vector<float> inputs, outputs;
        std::vector<const float*> ip;
        std::vector<float*> op;
        int audioIn=0, audioOut=0;
        explicit LaneProcessor(std::unique_ptr<Node> n):node(std::move(n)) {
            auto& sp=node->spec;
            inputs.resize(sp.ins.size()*2); outputs.resize(sp.outs.size()*2);
            for(size_t i=0;i<inputs.size();++i) ip.push_back(&inputs[i]);
            for(size_t i=0;i<outputs.size();++i) op.push_back(&outputs[i]);
            for(size_t i=0;i<sp.ins.size();++i) if(sp.ins[i].type==SigType::Audio){audioIn=(int)i;break;}
            for(size_t i=0;i<sp.outs.size();++i) if(sp.outs[i].type==SigType::Audio){audioOut=(int)i;break;}
            node->connectedIns.store(uint64_t(1)<<audioIn);
        }
        void prepare(float rate){node->prepare(rate);node->snapSmoothing();}
        void tick(const Ctx& c,float* x,float amount){
            auto saved=tlsMod; tlsMod.active=false;
            auto& sp=node->spec;
            for(size_t j=0;j<sp.ins.size();++j){auto& p=sp.ins[j];float v=p.param>=0?node->p(p.param):p.defValue;
                if(p.def==DefSrc::NotePitch)v=60;else if(p.def==DefSrc::NoteGate)v=1;else if(p.def==DefSrc::Velocity)v=1;
                inputs[j*2]=inputs[j*2+1]=v;}
            inputs[audioIn*2]=x[0];inputs[audioIn*2+1]=x[1];
            std::fill(outputs.begin(),outputs.end(),0.f);
            node->process(c,ip.data(),op.data()); tlsMod=saved;
            for(int ch=0;ch<2;++ch){float y=outputs[audioOut*2+ch];if(std::isfinite(y))x[ch]+=amount*(y-x[ch]);}
        }
    };
    using Rack=std::vector<std::shared_ptr<LaneProcessor>>;
    struct Snapshot { Pattern pattern; Rack rack; };
    static bool compatible(const NodeSpec& s){
        if(s.hidden||s.midiNode||s.breaksCycle||s.isSink||s.id=="chronoflow"||s.ins.size()>64||!s.editor.empty())return false;
        if(s.cat!=Category::FX&&s.cat!=Category::Filter&&s.cat!=Category::Shaper&&s.cat!=Category::Mix&&s.cat!=Category::Math)return false;
        int a=0,b=0;for(auto& p:s.ins)a+=p.type==SigType::Audio;for(auto& p:s.outs)b+=p.type==SigType::Audio;
        return a==1&&b==1;
    }
    std::shared_ptr<LaneProcessor> laneProcessor(int l) const {return rack[l];}
    bool selectProcessor(int l,const std::string& id){
        if(l<0||l>=laneCount())return false;
        if(id.empty())rack[l].reset();else{
            auto* t=Registry::get().find(id);if(!t||!compatible(t->spec))return false;
            auto n=Registry::get().create(id);if(!n)return false;
            auto r=std::make_shared<LaneProcessor>(std::move(n));r->prepare(sr);rack[l]=std::move(r);
        } publish();return true;
    }
    const Pattern& pattern() const { return ui; }
    int laneCount() const { return (int)ui.size(); }
    int laneSteps(int l) const { return (int)ui[l].cells.size(); }
    int direction(int l) const { return ui[l].direction; }
    void addLane(){ ui.emplace_back(); ui.back().cells.resize(std::clamp(pi(Length),1,steps)); rack.emplace_back(); publish(); }
    void setSteps(int l,int n){if(l>=0&&l<laneCount()){ui[l].cells.resize(std::clamp(n,1,steps));publish();}}
    void setDirection(int l,int d){if(l>=0&&l<laneCount()){ui[l].direction=std::clamp(d,0,3);publish();}}
    void setCell(int l,int k,Cell c){if(l<0||l>=laneCount()||k<0||k>=laneSteps(l))return;ui[l].cells[k]={clampf(c.amount,0,1),clampf(c.probability,0,1)};publish();}
    void setPattern(Pattern a){if(a.size()!=ui.size())return;ui=std::move(a);publish();}
    void saveExtra(ExtraData& d) const override {
        auto& meta=d.arrays["cf_layout"];meta.clear();
        for(int l=0;l<laneCount();++l){meta.push_back((float)laneSteps(l));meta.push_back((float)direction(l));auto key="cf_lane_"+std::to_string(l);auto& cells=d.arrays[key+"_cells"];cells.clear();for(auto c:ui[l].cells){cells.push_back(c.amount);cells.push_back(c.probability);}if(auto r=rack[l]){d.strings[key]=r->node->spec.id;auto& v=d.arrays[key];v.clear();for(int j=0;j<r->node->numParams();++j)v.push_back(r->node->p(j));}}
    }
    void loadExtra(const ExtraData& d) override {
        auto meta=d.arrays.find("cf_layout");bool modern=meta!=d.arrays.end()&&meta->second.size()>=2;ui=Pattern(modern?meta->second.size()/2:8);rack=Rack(ui.size());auto old=d.arrays.find("chronoflow");
        auto bounded=[](float x,int lo,int hi,int fallback){return std::isfinite(x)?(int)std::clamp(x,(float)lo,(float)hi):fallback;};
        for(int l=0;l<laneCount();++l){auto key="cf_lane_"+std::to_string(l);ui[l].cells.resize(modern?bounded(meta->second[2*l],1,steps,16):std::clamp(pi(Length),1,32));ui[l].direction=modern?bounded(meta->second[2*l+1],0,3,0):0;auto v=d.arrays.find(key+"_cells");for(int k=0;k<laneSteps(l);++k){const auto* a=modern?(v==d.arrays.end()?nullptr:&v->second):(old==d.arrays.end()?nullptr:&old->second);size_t i=2*(modern?k:l*32+k);if(a&&i+1<a->size()){float x=(*a)[i],q=(*a)[i+1];ui[l].cells[k]={std::isfinite(x)?clampf(x,0,1):0,std::isfinite(q)?clampf(q,0,1):1};}}auto id=d.strings.find(key);if(id!=d.strings.end())selectProcessor(l,id->second);auto savedParams=d.arrays.find(key);if(rack[l]&&savedParams!=d.arrays.end())for(int j=0;j<rack[l]->node->numParams()&&j<(int)savedParams->second.size();++j)if(std::isfinite(savedParams->second[j]))rack[l]->node->setParam(j,savedParams->second[j]);}publish();
    }
    void prepare(float s) override { Node::prepare(s); for(auto& r:rack)if(r)r->prepare(s); for(auto& b:history)b.assign((size_t)std::max(16.0f,s*4),0); pos=0; filled=0; freeBeat=0; for(auto& l:ui){l.rt->amount=0;l.rt->head.store(-1);} lp.fill(0); previous.fill(0); mix=0; }
    void beginBlock(const GlobalInfo& g) override { active=pub.acquire(); if(active)for(auto& r:active->rack)if(r)r->node->blockStart(1.f,g); }
    void collectGarbage() override { pub.collect(); for(auto& r:rack)if(r)r->node->collectGarbage(); }
    int playhead(int l=0) const {return l>=0&&l<laneCount()?ui[l].rt->head.load(std::memory_order_relaxed):-1;}
    void process(const Ctx& c,const float* const* in,float* const* out) override {
        if(history[0].empty()||!active||!c.gi){for(int ch=0;ch<2;++ch)std::copy_n(in[ch],c.n,out[ch]);return;}
        const auto& g=*c.gi; const bool run=pi(Clock)==1||g.playing;
        const double bpm=std::isfinite(g.bpm)?std::clamp(g.bpm,20.0,400.0):120.;
        static constexpr double rates[]={1.,.5,.25,.125,1./3.,1./6.};
        const double grid=rates[std::clamp(pi(Rate),0,5)], inc=bpm/(60.*c.sr);
        const int size=(int)history[0].size();
        const float slew=1-std::exp(-1.f/(c.sr*.001f*std::max(1.f,p(Smooth))));
        const float filter=1-std::exp(-6.2831853f*std::min(p(Tone),c.sr*.4f)/c.sr);
        const float swing=p(Swing)*.45f;
        for(int i=0;i<c.n;++i){
            double beat=pi(Clock)==1?freeBeat:(std::isfinite(g.ppq)?g.ppq:0.)+inc*i;
            double u=std::clamp(beat/grid,-1.e12,1.e12), pair=std::floor(u*.5), local=u-pair*2.;
            int odd=local>=1.+swing; int64_t tick=(int64_t)pair*2+odd;
            float phase=(float)(odd?(local-1.-swing)/(1.-swing):local/(1.+swing));
            if(run&&pi(Clock)==1)freeBeat+=inc;
            for(size_t l=0;l<active->pattern.size();++l){auto& lane=active->pattern[l];int n=(int)lane.cells.size();auto mod=[](int64_t x,int m){return (int)((x%m+m)%m);};uint32_t h=(uint32_t)tick*747796405u+(uint32_t)(l+1)*2891336453u+(uint32_t)pi(Seed);h^=h>>16;h*=2246822519u;h^=h>>13;int k=mod(tick,n);if(lane.direction==1)k=n-1-k;else if(lane.direction==2&&n>1){int q=mod(tick,2*n-2);k=q<n?q:2*n-2-q;}else if(lane.direction==3)k=(int)(h%(uint32_t)n);h^=0x9e3779b9u;h*=2246822519u;h^=h>>13;auto cell=lane.cells[k];float target=run&&((h>>8)*(1.f/16777216.f)<cell.probability)?cell.amount:0;lane.rt->amount+=slew*(target-lane.rt->amount);lane.rt->head.store(run?k:-1,std::memory_order_relaxed);}
            mix+=slew*((run?clampf(p(Mix)+in[2][i],0,1):0)-mix);
            const int span=std::clamp((int)(grid/inc),2,size-2), delay=std::clamp(span*2,1,size-1);
            float dry[2]={in[0][i],in[1][i]}, wet[2];
            auto builtin=[&](int l){return l>=(int)active->pattern.size()||active->rack[l]?0.f:active->pattern[l].rt->amount;};
            for(int ch=0;ch<2;++ch){auto& b=history[ch]; auto read=[&](int d){return d<=filled?b[(pos+size-std::clamp(d,1,size-1))%size]:0.f;};
                float x=dry[ch]; x*=1-builtin(0)*(.5f+.5f*std::cos(6.2831853f*phase));
                // Two-point integrated tanh antiderivative (ADAA) with continuous dry/wet blend.
                float z=x*(1+p(Drive)*builtin(1)), old=previous[ch]; previous[ch]=z;
                auto integral=[](float v){float a=std::abs(v);return a+std::log1p(std::exp(-2*a))-.69314718056f;};
                float shaped=std::abs(z-old)>1.e-3f?(integral(z)-integral(old))/(z-old):std::tanh(.5f*(z+old)); x+=builtin(1)*(shaped-x);
                lp[ch]+=filter*(x-lp[ch]); x+=builtin(2)*(lp[ch]-x);
                float echo=read(delay); x+=builtin(3)*echo*.65f;
                int sub=std::max(2,span/4), offset=std::clamp((int)(phase*span),0,span-1);
                float rep=read(std::clamp(span+offset-offset%sub,1,size-1));
                float rev=read(std::clamp(2*offset+1,1,size-1));
                float edge=std::min(1.f,std::min(phase,1-phase)*32.f); x+=builtin(4)*edge*(rep-x); x+=builtin(5)*edge*(rev-x);
                float levels=std::exp2(12.f-9.f*builtin(7)); float quant=std::round(x*levels)/levels; x+=builtin(7)*(quant-x);
                b[pos]=std::clamp(dry[ch]+echo*p(Feedback)*builtin(3),-8.f,8.f); wet[ch]=x;
            }
            float cross=builtin(6)*(.5f+.5f*std::sin(6.2831853f*phase));
            float routed[2]={wet[0]+cross*(wet[1]-wet[0]),wet[1]+cross*(wet[0]-wet[1])};
            {Ctx sub=c;sub.n=1;sub.voice=0;sub.perVoice=false;for(size_t l=0;l<active->rack.size();++l)if(auto& r=active->rack[l])r->tick(sub,routed,active->pattern[l].rt->amount);}
            for(int ch=0;ch<2;++ch)out[ch][i]=dry[ch]+mix*(routed[ch]-dry[ch]);
            pos=(pos+1)%size; filled=std::min(filled+1,size-1);
        }
    }
private:
    void publish(){pub.publish(std::make_unique<Snapshot>(Snapshot{ui,rack}));}
    Rack rack; Pattern ui; RTObject<Snapshot> pub; const Snapshot* active=nullptr;
    std::array<std::vector<float>,2> history; std::array<float,2> lp{},previous{};
    int pos=0,filled=0; double freeBeat=0; float mix=0;
};
}
