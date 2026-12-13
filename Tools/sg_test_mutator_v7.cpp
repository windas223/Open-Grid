#include "SGPatchMutator.h"
#include <iostream>
int main(){using namespace sg; using namespace sg::mutator; std::mt19937 rng(7); Options a,b;b.category=5;Patch p,q;p.settings.gridMode=GridMode::Instrument;q.settings.gridMode=GridMode::AudioFX;if(!matchesType(p,a)||matchesType(p,b)||!matchesType(q,b)||matchesType(q,a))return 1;if(topologyCrossover(p,q,rng))return 2;if(validate(p,b).ok||validate(q,a).ok)return 3;for(int k=5;k<=12;++k){auto id=effectStage(k,rng);if(id.empty())return 4;}std::cout<<"Type isolation and FX family selection PASS\n";}
