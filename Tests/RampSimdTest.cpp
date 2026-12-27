#include "SGRampSimd.h"
#include <cassert>
#include <iostream>
#include <vector>
int main(){int cases=0; for(double rate:{44100.,48000.,96000.,192000.,384000.}) for(int n:{1,3,4,7,8,15,16,63,64,127,1024}) for(double stride:{.25,1.,2.}) for(bool bypass:{false,true}) {
 sg::ParameterRamp r; r.snap(-2); r.advance(3,rate,n,bypass); std::vector<float>a(n+2,999),b(a),c(a); sg::ramp::scalar(r,a.data()+1,n,1,stride); sg::ramp::detect(false)(r,b.data()+1,n,1,stride); sg::ramp::fill(r,c.data()+1,n,1,stride); for(int i=0;i<n+2;++i){assert(std::abs(a[i]-b[i])<1e-6);assert(std::abs(a[i]-c[i])<1e-6);} if(bypass)assert(c[1]==3); ++cases;
 } std::cout<<cases<<" scalar/dispatch cases passed; AVX2="<<(sg::qascan::detect(false)!=sg::qascan::scalar)<<" AVX512="<<(sg::qascan::detect()!=sg::qascan::detect(false))<<'\n';}
