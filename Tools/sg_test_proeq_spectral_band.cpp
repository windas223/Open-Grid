#include "../Source/Core/SGProEQSeparator.h"
#include <cassert>
#include <iostream>
int main(){using namespace sg::proeq; HarmonicSeparator s;s.prepare();s.spectralCount=1;s.spectralBands[0]={1500,5,-18,-40,20,0,0};double a=0,b=0;for(int i=0;i<48000;++i){float x=.4f*std::sin(sg::kTwoPi*1500*i/48000)+.4f*std::sin(sg::kTwoPi*6000*i/48000);auto y=s.push(x,x);float z=y.transientL+y.sustainL;assert(std::isfinite(z));if(i>=24000){a+=z*std::sin(sg::kTwoPi*1500*(i-1024)/48000);b+=z*std::sin(sg::kTwoPi*6000*(i-1024)/48000);}}std::cout<<a/4800<<" "<<b/4800<<"\n";assert(std::abs(a/4800)<.5&&std::abs(b/4800)>.85);}
