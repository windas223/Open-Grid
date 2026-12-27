#include "../Source/UI/QAWorkers.h"
#include <cassert>
#include <iostream>
int main(){
    using namespace sgui::qaworkers;
    assert(budget(24,8192,508)==8);
    assert(budget(24,6144,508)==5);
    assert(budget(24,16000,508)==12);
    assert(budget(0,0,508)==1 && budget(24,16000,2)==2);
    for(size_t n : {1u,508u}) for(size_t i=0;i<3*n;++i){
        auto p=phase(i,n,true,false);
        assert(p.analysis==(i<n) && p.timing==(i>=n && i<2*n) && p.structure==(i>=2*n));
        assert(p.end==(i/n+1)*n);
        assert(phase(i%n,n,false,true).structure && phase(i%n,n,false,false).end==n);
    }
    std::cout<<"QA budget and phase boundaries PASS\n";
}
