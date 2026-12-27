#include "../Source/Core/SGEngine.h"
#include "../Source/Core/SGQA2.h"
#include <iostream>
#include <cassert>
int main(){
 using namespace sg;
 for(auto id:{"step_seq","sequencer"}){
    auto err=qa2::sequence(id);
    std::cout<<id<<" "<<(err.empty()?"PASS":err)<<std::endl;
    if(!err.empty())return 1;
 }
 for(bool input:{true,false}){
    auto err=qa2::bins(input);
    std::cout<<(input?"FFT input ":"FFT output ")<<(err.empty()?"PASS":err)<<std::endl;
    if(!err.empty())return 1;
 }
 bench::Report r;
 auto status=[&]{return std::string(qa2::evaluate(r,false,false,false));};
 assert(status()=="INCOMPLETE");
 r.add("Health","Control output","",bench::Pass);
 assert(status()=="INCOMPLETE");
 assert(std::string(qa2::evaluate(r,false,true,false))=="PASS");
 r.add("Distortion","Non-harmonic residual sweep","",bench::Fail);
 assert(status()=="REVIEW");
 r.add("Health","Stability","",bench::Fail);
 assert(status()=="FAIL");
 assert(std::string(qa2::layout(12,0,0,1))=="INCOMPLETE");
 assert(std::string(qa2::layout(12,1,0,1))=="FAIL");
 std::cout<<"QA2 verdicts PASS\n";
}
