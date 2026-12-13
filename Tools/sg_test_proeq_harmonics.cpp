#include "../Source/Core/SGProEQSeparator.h"
#include <cassert>
#include <iostream>
int main(){ sg::proeq::HarmonicSeparator s; s.prepare(); double phase=0; int supported=0; for(int i=0;i<48000;++i){phase+=sg::kTwoPi*(440.+80.*i/48000.)/48000.; float x=.3f*std::sin(phase)+.2f*std::sin(2*phase)+.1f*std::sin(3*phase); auto y=s.push(x,-x); assert(std::isfinite(y.sustainL)); if(i>12000 && i%256==255){int k=int(std::round((440.+80.*i/48000.)*1024/48000.)); if(s.harmonic[k]>0 && s.harmonic[2*k]>0) ++supported;}} std::cout<<supported<<" supported frames\n"; assert(supported>50); }
