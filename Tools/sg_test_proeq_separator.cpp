#include "../Source/Core/SGProEQSeparator.h"
#include <cassert>
#include <iostream>
int main(){sg::proeq::HarmonicSeparator s;s.prepare();float history[1024]{};double err=0,energy=0,stable=0;for(int i=0;i<48000;++i){float x=.5f*std::sin(sg::kTwoPi*1000*i/48000);float d=history[i%1024];history[i%1024]=x;auto y=s.push(x,-x);assert(std::isfinite(y.sustainL));err=std::max(err,double(std::abs(y.transientL+y.sustainL-d)));assert(std::abs(y.sustainL+y.sustainR)<1e-6);if(i>24000){energy+=d*d;stable+=y.sustainL*y.sustainL;}}std::cout<<err<<" "<<stable/energy<<"\n";assert(err<1e-6&&stable/energy>.5);}
