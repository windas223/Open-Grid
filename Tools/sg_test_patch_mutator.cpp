#include "SGPatchMutator.h"
#include <iostream>
int main(){
    sg::mutator::Options o; int accepted=0, layered=0;
    for(int cat=0;cat<5;++cat){o.category=cat;for(unsigned seed=1;seed<=5;++seed){std::mt19937 rng(seed);sg::Patch p;if(!sg::mutator::generate(p,o,rng))continue;
        if(cat!=4) for(auto& n:p.nodes) if(n.type=="mixer4") ++layered;
        for(auto c:p.cables){auto* a=p.find(c.srcNode);auto* b=p.find(c.dstNode);if(!a||!b||a->node->spec.outs[c.srcPort].type!=b->node->spec.ins[c.dstPort].type)return 2;}
        auto count=p.nodes.size();auto zero=o;zero.strength=0;sg::mutator::mutateGraph(p,zero,rng);if(p.nodes.size()!=count)return 3;
        std::atomic<bool> cancel{true};if(sg::mutator::validate(p,o,&cancel).ok)return 4;
        auto r=sg::mutator::validate(p,o);if(r.ok)++accepted;}}
    std::cout<<"Accepted candidates: "<<accepted<<" / 25; layered: "<<layered<<"\n";return accepted>0&&layered>0?0:1;
}
