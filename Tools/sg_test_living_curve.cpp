#include "SGCurve.h"
#include <cassert>
#include <iostream>
int main(){
 sg::Curve c; c.pts={{0,0,0},{.25f,.25f,0},{.5f,.5f,0},{.75f,.75f,0},{1,1,0}};
 sg::CurveTable t; t.bake(c); sg::LivingCurve::Frame f;
 for(int i=0;i<=1000;++i) assert(f.read(t,i/1000.f)==t.read(i/1000.f));
 f.active=true; f.offsets[0]={2,0,.25,0}; assert(std::abs(f.read(t,.5f)-.75f)<1e-6);
 for(int k=0;k<4;++k) f.offsets[k]={k+1,k%2?1.:-1.,1.,-1.};
 for(int i=1;i<5;++i) assert(f.point(t,i).x>=f.point(t,i-1).x);
 for(int i=0;i<=1000;++i){auto y=f.read(t,i/1000.f);assert(std::isfinite(y)&&y>=0&&y<=1);}
 assert(sg::LivingCurve::Frame::finite(NAN)==0);
 std::cout<<"Living Curve PASS\n";
}
