#include "../Source/Core/SGRandomize.h"
#include <cassert>
#include <iostream>
int main(){
 sg::NodeSpec s; s.params={sg::prm("Level",0,1,.8f),sg::prm("Cutoff",20,22000,1000),sg::prmInt("Voices",1,32,8),sg::choice("Mode",{"A","B","C"}),sg::prm("Resonance",0,1,.5f)};
 std::vector<float> cur{.8f,1000,8,0,.5f}; sg::rnd::Options o; o.locked={1,0,0,0,1};
 for(unsigned seed=1;seed<=1000;++seed){o.seed=seed; auto a=sg::rnd::randomize(s,cur,o); assert(a==sg::rnd::randomize(s,cur,o)); assert(a[0]==cur[0]&&a[4]==cur[4]); for(size_t i=0;i<a.size();++i){assert(std::isfinite(a[i]));assert(a[i]>=s.params[i].minV&&a[i]<=s.params[i].maxV);if(s.params[i].isInt||s.params[i].isChoice())assert(a[i]==std::round(a[i]));}}
 o.amount=0;assert(sg::rnd::randomize(s,cur,o)==cur);o.amount=1;o.locked.assign(cur.size(),1);assert(sg::rnd::randomize(s,cur,o)==cur);std::cout<<"1000 seeds: range, lock, discrete and determinism tests passed\n";
}
