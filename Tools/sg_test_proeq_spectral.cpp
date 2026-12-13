#include "../Source/Core/SGProEQ.h"
#include <cassert>
int main(){ sg::proeq::SpectralEvidence s; s.prepare(); for(int i=0;i<1024;++i)s.push(0,0); assert(s.at(1000,1,48000)==0); for(int i=0;i<512;++i){float x=std::sin(sg::kTwoPi*1000*i/48000);s.push(x,-x);} float onset=s.at(1000,1,48000); assert(onset>0.1f && onset<=1); for(int i=512;i<8192;++i){float x=std::sin(sg::kTwoPi*1000*i/48000);s.push(x,-x);} assert(s.at(1000,1,48000)<onset); }
