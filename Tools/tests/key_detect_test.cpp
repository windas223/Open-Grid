// Standalone check of Source/Core/SGKeyDetect.h (no JUCE):  g++ -std=c++20 -O2 -I Source/Core Tools/tests/key_detect_test.cpp
#include "SGKeyDetect.h"
#include <cstdio>
#include <random>
using namespace sg;
static void tone(std::vector<float>& x,int s0,int n,float sr,float hz,float amp){
  for(int i=0;i<n && s0+i<(int)x.size();++i){float t=i/sr,env=std::exp(-3*t);
    for(int h=1;h<=6;++h) x[s0+i]+=amp*env/h*std::sin(6.2831853f*hz*h*t);} }
static float midi(int m,float a4=440){return a4*std::pow(2.f,(m-69)/12.f);}
int run(const char* name,std::vector<int> chordRoots,std::vector<int> thirds,float a4,int expectKey){
  float sr=48000; int beat=24000; std::vector<float> x(beat*chordRoots.size()*2,0); std::vector<double> on;
  std::mt19937 rng(1); std::normal_distribution<float> nd(0,0.002f);
  int k=0;
  for(size_t c=0;c<chordRoots.size()*2;++c){int r=chordRoots[c%chordRoots.size()];
    // diatonic triads: quality decided by test
    int third = thirds[c%thirds.size()];
    on.push_back(c*beat); tone(x,c*beat,beat,sr,midi(r,a4),0.3f);tone(x,c*beat,beat,sr,midi(r+third,a4),0.25f);tone(x,c*beat,beat,sr,midi(r+7,a4),0.25f);
    tone(x,c*beat,beat,sr,midi(r-12,a4),0.3f); }
  for(auto&v:x) v+=nd(rng);
  auto R=keydetect::analyse(x.data(),(int)x.size(),sr,on);
  printf("%-28s key=%-7s conf=%.2f tune=%+.1fct  notes:",name,keydetect::keyName(R.key).c_str(),R.confidence,R.tuningCents);
  for(size_t i=0;i<R.segNote.size()&&i<8;++i) printf(" %s",keydetect::pitchName(R.segNote[i]));
  printf("  %s\n",R.key==expectKey?"OK":"FAIL"); return R.key==expectKey;}
int main(){int ok=0,n=0;
  ok+=run("C major I-IV-V-I",{60,65,67,60},{4,4,4,4},440,0);++n;
  ok+=run("A minor i-iv-v-i",{57,62,64,57},{3,3,3,3},440,21);++n;
  ok+=run("G major I-vi-IV-V",{55,64,60,62},{4,3,4,4},440,7);++n;
  ok+=run("E minor i-VI-III-VII @432Hz",{52,60,55,62},{3,4,4,4},432,16);++n;
  ok+=run("F# major @446Hz",{66,71,73,66},{4,4,4,4},446,6);++n;
  ok+=run("D minor i-iv-V-i (harmonic)",{50,55,57,50},{3,3,4,3},440,14);++n;
  ok+=run("Bb major I-V-vi-IV",{58,65,67,63},{4,4,3,4},440,10);++n;
  ok+=run("C minor i-VI-VII-i",{48,56,58,48},{3,4,4,3},440,12);++n;
  printf("%d/%d\n",ok,n);}
