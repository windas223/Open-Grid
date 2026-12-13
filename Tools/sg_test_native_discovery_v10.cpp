#include "../Source/Core/SGNativeDiscoveryV10.h"
#include <iostream>
int main(){using namespace sg::nativeDiscovery; for(auto k:{Kind::oscillator,Kind::filter,Kind::effect}){Candidate c{k,.5,.3}; if(score(c)<0 || source(c,"Test").empty()) return 1; std::cout<<name(k)<<" "<<score(c)<<"\n";} }
