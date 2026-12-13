#include "SGBeyondPhysics.h"
#include <cassert>
#include <cstdio>
int main(){using namespace sg::beyond; Matter m; assert(std::abs(mode(m,0).ratio-1)<1e-12); m.lock=false;m.mass=4;assert(std::abs(mode(m,0).ratio-.5)<1e-12);m.lock=true; for(double sr:{44100.,48000.,96000.}){Voice v;double e=0;for(int i=0;i<12000;++i){m.shape=5.*i/12000.;m.coupling=.8;auto y=v.tick(m,220,sr,0,0,32,true);for(double x:y){if(!std::isfinite(x)||std::abs(x)>1)return 1;e+=x*x;}}if(e<1)return 2;} Voice v;double early=0,late=0;for(int i=0;i<96000;++i){auto y=v.tick(m,220,48000,0,0,16,false);if(i<4800)early+=y[0]*y[0];if(i>91200)late+=y[0]*y[0];}if(!(early>late*10))return 3;puts("Beyond Physics: finite output, geometry sweep, pitch ratio and strike decay PASS");}
