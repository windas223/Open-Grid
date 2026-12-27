// Standalone core test (link with the Open Grid engine and module registry).
#include "../Source/Core/SGPatchMutator.h"
#include "../Source/Core/SGInstrumentModels.h"
#include <cassert>
#include <iostream>
#include <set>

using namespace sg;
using namespace sg::mutator;

static void patternTests()
{
    std::set<std::vector<float>> outputs;
    for(int algorithm=1;algorithm<=patternAlgorithms;++algorithm)
        for(int complexity=0;complexity<3;++complexity)
            for(unsigned seed:{1u,37u,2026u})
            {
                std::mt19937 a(seed),b(seed);
                auto p=makePattern(algorithm,complexity,a);
                auto other=makePattern(algorithm,complexity,b);
                assert(!p.notes.empty() && p.notes.front().start==0 && p.flatten()==other.flatten());
                assert(p.flatten()==SeqPattern::fromFlat(p.flatten()).flatten());
                for(const auto& n:p.notes)
                    assert(n.pitch>=0&&n.pitch<=127&&n.start>=0&&n.len>0&&n.start+n.len<=p.lengthBeats+1e-5f&&n.vel>0&&n.vel<=1&&n.ratchet>=1&&n.ratchet<=4);
                auto variation=varyPattern(p,true,.8f,a);
                for(size_t i=0;i<p.notes.size();++i) assert(p.notes[i].pitch==variation.notes[i].pitch);
                if(complexity==1&&seed==37)outputs.insert(p.flatten());
            }
    assert(outputs.size()==patternAlgorithms);
}

static void modelTests()
{
    for(double sampleRate:{44100.,48000.,96000.})
        for(double hz:{32.,440.,4186.,sampleRate*.47})
        {
            for(int profile=0;profile<int(instrument::brassNames.size());++profile) {
                instrument::BrassVoice v;double peak=0,energy=0;
                for(int i=0;i<8192;++i) {
                    const double x=v.tick(hz,sampleRate,i<6144,.85,.7,.5,.5,profile,24);
                    assert(std::isfinite(x)&&std::abs(x)<=1.00001);
                    peak=std::max(peak,std::abs(x));energy+=x*x;
                }
                assert(peak>1e-4&&energy>1e-7);
            }
            for(int profile=0;profile<int(instrument::acousticNames.size());++profile) {
                instrument::AcousticVoice v;double peak=0,energy=0;
                for(int i=0;i<8192;++i) {
                    const double x=v.tick(hz,sampleRate,i<6144,.85,.7,.5,.5,1.3,profile,24);
                    assert(std::isfinite(x)&&std::abs(x)<=1.00001);
                    peak=std::max(peak,std::abs(x));energy+=x*x;
                }
                assert(peak>1e-4&&energy>1e-7);
            }
            assert(instrument::partialGain(sampleRate*.5,sampleRate)==0);
        }
}

static void graphTests()
{
    int passed=0;
    for(int category:{Brass,Acoustic,ArpSeq})
    {
        const int count=category==ArpSeq?patternAlgorithms:profileCount(category);
        for(int algorithm=1;algorithm<=count;++algorithm) for(int complexity=0;complexity<3;++complexity)
        {
            Options o; o.category=category;o.algorithm=algorithm;o.complexity=complexity;
            std::mt19937 rng(2026+algorithm);
            Patch graph;assert(generate(graph,o,rng)&&matchesType(graph,o));
            if(category==ArpSeq) {
                bool found=false;
                for(auto& n:graph.nodes) if(n.type=="sequencer"){
                    auto* seq=dynamic_cast<SequencerNode*>(n.node.get());
                    assert(seq&&seq->pi(SequencerNode::pOutput)==0&&seq->pi(SequencerNode::pPlay)==(algorithm==3?3:2));
                    assert(!seq->getPattern().notes.empty());found=true;
                }
                assert(found);
            }
            const auto first=validate(graph,o,nullptr,60,48000);
            // Generate a second independent graph with the same seed, as the UI
            // worker does via serialization before its second-rate check.
            std::mt19937 secondRng(2026+algorithm);
            Patch second;assert(generate(second,o,secondRng));
            const auto next=validate(second,o,nullptr,72,44100);
            std::cout<<familyName(category)<<" "<<algorithm<<" complexity "<<complexity<<" RMS "<<first.rms<<"/"<<next.rms
                     <<" peak "<<first.peak<<"/"<<next.peak<<" CPU "<<first.cpu<<"/"<<next.cpu
                     <<" accepted "<<first.ok<<"/"<<next.ok<<std::endl;
            assert(first.ok&&next.ok);
            assert(prepareFamilyVariation(second,o,secondRng));
            ++passed;
        }
    }
    std::cout<<passed<<" family configurations validated at two sample rates\n";
}

static void keyGateTests()
{
    Options o; o.category=ArpSeq; o.algorithm=3; o.complexity=0;
    std::mt19937 rng(37); Patch p; assert(generate(p,o,rng));
    Engine e(1); e.patchMemoryBudget=64u*1024u*1024u; e.prepare(48000,128);
    assert(e.rebuild(p).ok);
    std::array<float,128> l{},r{},in{};float* out[]={l.data(),r.data()};const float* inputs[]={in.data(),in.data()};
    auto render=[&](const MidiEv* ev,int n){l.fill(0);r.fill(0);e.process(out,2,inputs,2,nullptr,0,128,ev,n);
        float peak=0;for(float x:l)peak=std::max(peak,std::abs(x));return peak;};
    for(int i=0;i<20;++i)assert(render(nullptr,0)<1.e-6f);
    MidiEv on{0,0x90,60,100},off{0,0x80,60,0};
    float peak=render(&on,1);
    for(int i=0;i<100;++i)peak=std::max(peak,render(nullptr,0));
    assert(peak>1.e-4f);
    render(&off,1);
    for(int i=0;i<350;++i)render(nullptr,0);
    assert(render(nullptr,0)<1.e-5f);
    std::atomic<bool> cancel{true};assert(!validate(p,o,&cancel).ok);
}

int main()
{
    assert(!isEffectCategory(Brass)&&!isEffectCategory(Acoustic)&&!isEffectCategory(ArpSeq));
    for(int i=4;i<=13;++i)assert(isEffectCategory(i));
    patternTests();modelTests();graphTests();keyGateTests();
    std::cout<<"Instrument algorithm tests passed\n";
}
