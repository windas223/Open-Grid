#include "SGParameterRamp.h"
#include <cassert>
#include <iostream>
int main(){for(double sr:{44100.,48000.,96000.,192000.,384000.}) for(int block:{1,8,16,32,64,128,256,1024}) {
 sg::ParameterRamp r; r.snap(0); int duration=int(std::round(sr*.0015));
 for(int off=0;off<duration+block;off+=block){r.advance(1,sr,block);for(int i=0;i<block;++i)assert(std::abs(r.at(i)-std::min(1.,double(off+i)/duration))<1e-10);}
 r.snap(0);r.advance(1,sr,1);double v=r.current;r.advance(-1,sr,block);assert(r.at(0)==v);r.advance(3,sr,block,true);assert(r.at(0)==3&&r.current==3);
 } std::cout<<"40 rate/block combinations passed; retrigger and discrete passed\n";}
