#include "SGTrueBlackBox.h"
#include <cassert>
#include <limits>
#include <iostream>
int main(){using namespace sg::blackbox;auto d=initial();assert(validate(d));uint32_t seed=123;for(double sr:{44100.,48000.,96000.,192000.}){Network n;Guardian g;for(int i=0;i<20000;++i){if(i%1000==0)d=mutate(d,seed,.5);double x=n.tick(d,440,sr,1,-1,1,1,8);if(i==100)x=std::numeric_limits<double>::infinity();double y=g.tick(x,sr,1,1);assert(std::isfinite(y)&&std::abs(y)<=.20);}assert(g.fault);}std::cout<<"True Black Box bounded output test passed\n";}
