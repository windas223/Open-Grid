#include "../Source/UI/QAWorkers.h"
#include <cassert>
#include <iostream>
#include <random>
struct Result { bool ready=false; };
int main(){
    using namespace sgui::qaworkers;
    std::mt19937 rng(412);
    for(size_t n : {1u,412u,508u,541u}) {
        std::vector<size_t> ids(n);
        std::iota(ids.begin(),ids.end(),0);
        for(size_t stage=0; stage<3; ++stage) {
            size_t cursor=stage*n;
            std::vector<int> seen(n);
            while(cursor<(stage+1)*n) {
                size_t base=cursor;
                const auto count=phase(cursor,n,true,false).end-base;
                const auto original=ids;
                PendingOrder pending;
                pending.reset(count);
                std::vector<Result> results(count);
                std::vector<size_t> order(count);
                std::iota(order.begin(),order.end(),0);
                std::shuffle(order.begin(),order.end(),rng);
                if(count>412) std::swap(order.back(),*std::find(order.begin(),order.end(),411u));
                for(auto slot:order) {
                    assert(pending.take(base,cursor,ids,results)==count);
                    results[slot].ready=true;
                    auto chosen=pending.take(base,cursor,ids,results);
                    assert(chosen==slot);
                    auto id=ids.at(cursor%n);
                    assert(id==original.at(base%n+slot));
                    assert(++seen.at(id)==1);
                    ++cursor;
                    // Recreate a session at a checkpoint with out-of-order results.
                    if(cursor==stage*n+412) break;
                }
            }
            for(int visits:seen) assert(visits==1);
        }
    }
    std::cout<<"Out-of-order completion, delayed slot 412, resume and phase boundaries PASS\n";
}
