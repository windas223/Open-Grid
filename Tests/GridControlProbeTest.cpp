#include "../Source/Core/SGEngine.h"
#include "../Source/UI/GridControlProbe.h"
#include <iostream>
int main(){
    int tested=0,failed=0;
    for(const auto& t:sg::Registry::get().all()){
        auto n=t->make(t->spec);
        if(!n)continue;
        for(int p=0;p<n->numParams();++p){
            using namespace sgui::gridcontrol;
            auto r=probe(*n,p,n->spec.params[(size_t)p].isChoice());
            if(r==Probe::fixed)continue;
            ++tested;
            if(r!=Probe::ok){++failed;std::cout<<t->spec.id<<" "<<p<<" "<<int(r)<<"\n";}
        }
    }
    std::cout<<tested<<" parameters, "<<failed<<" failures\n";
    return failed||!tested;
}
