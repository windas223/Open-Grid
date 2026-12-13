#include "../Source/Core/SGProEQ.h"
#include <cassert>
#include <iostream>
int main(){using namespace sg::proeq; int count=0; for(double sr:{44100.,48000.,96000.}) for(int t=0;t<kNumTypes;++t) for(double f:{20.,100.,1000.,10000.,20000.}) for(double q:{.1,.7071,4.,20.}) for(double g:{-24.,0.,24.}) {Coef c[8];int n=design(t,f,g,q,sr,c,8);for(int i=0;i<n;++i){auto a=c[i];assert(std::abs(a.a2)<1 && 1+a.a1+a.a2>0 && 1-a.a1+a.a2>0);assert(std::isfinite(a.b0)&&std::isfinite(a.b1)&&std::isfinite(a.b2));}for(double x:{20.,1000.,10000.,20000.})assert(std::isfinite(magDb(c,n,x,sr)));++count;}std::cout<<count<<" stable configurations\n";}
