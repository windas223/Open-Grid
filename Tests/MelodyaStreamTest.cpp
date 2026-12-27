#include "SGMelodya.h"
#include <cassert>
#include <iostream>
using namespace sg::melodya;
int main() {
    for(int sr:{8000,44100,48000,96000,192000,384000}){
        assert(validLength(sr*600,sr));
        assert(!validLength(sr*600+1,sr));
    }
    const int sr=44100;
    std::vector<float> x(sr*6);
    for(size_t i=0;i<x.size();++i){
        double t=double(i)/sr;
        if(t<1.6 || t>2.) x[i]=.3*sin(tau*440*t);
        if(t>2.) x[i]+=.2*sin(tau*hz(76)*t);
    }
    double progress=0;int calls=0;
    auto s=progressive(x,{},sr,[&](const Score& notes,double p){
        assert(!notes.empty() && p>progress && p<=1);
        if(!calls) assert(p<.2 && !notes.front().poly);
        ++calls; progress=p;
    },[]{return false;});
    for(auto e:s)std::cout<<e.note.pitch<<" "<<e.note.start<<" "<<e.note.end<<" "<<e.poly<<std::endl;
    assert(calls==4 && progress==1 && s.size()==3 && s[1].poly && s[2].poly);
    int seen=0;
    auto cancelled=progressive(x,{},sr,[&](auto&,double){++seen;},[&]{return seen>0;});
    assert(seen==1 && cancelled.empty());
}
