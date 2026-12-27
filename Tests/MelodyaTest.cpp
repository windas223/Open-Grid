#include "SGMelodya.h"
#include <cassert>
#include <iostream>
using namespace sg::melodya;
int main(){
 for(int sr:{44100,48000,96000}){
 std::vector<float>x(sr);
 assert(analyse(x,{},sr).empty());
 for(int i=0;i<sr;++i)x[i]=.4*sin(tau*445*i/sr);
 auto mono=analyse(x,{},sr);
 assert(mono.size()==1 && !mono.front().poly && std::abs(mono.front().cents-19.56)<1);
 mono.front().shift=-mono.front().cents/100;
 auto tuned=render(x,sr,mono);
 std::complex<double> corrected{};
 for(int i=sr/4;i<3*sr/4;++i)corrected+=double(tuned[i])*std::polar(1.,tau*440*i/sr);
 assert(std::abs(corrected)*4/sr>.38);
 for(int i=0;i<sr;++i)x[i]=.3*sin(tau*440*i/sr)+.2*sin(tau*hz(76)*i/sr);
 auto s=analyse(x,{},sr);
 assert(render(x,sr,s)==x);
 bool found=false;
 for(auto& e:s)if(e.note.pitch==69){assert(e.poly);e.shift=2;found=true;}
 assert(found);
 auto y=render(x,sr,s);
 auto amp=[&](double f){std::complex<double>z{};for(int i=sr/4;i<3*sr/4;++i)z+=double(y[i])*std::polar(1.,tau*f*i/sr);return abs(z)*4/sr;};
 std::cout<<sr<<" "<<amp(440)<<" "<<amp(hz(71))<<" "<<amp(hz(76))<<std::endl;
 assert(amp(440)<.03 && amp(hz(71))>.27 && std::abs(amp(hz(76))-.2)<.01);
 }}
