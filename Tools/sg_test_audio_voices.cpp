#include "SGEngine.h"
#include <cmath>
#include <cstdio>
using namespace sg;
int main(){
 for(int count: {1,4,8}) {
  Engine e; e.prepare(48000,256); Patch p; p.settings.voices=count; p.settings.gridMode=GridMode::AudioFX; p.settings.audioVoices=true; p.settings.multiThreaded=false;
  auto* a=p.add("audio_in",0,0); auto* f=p.add("svf",100,0); auto* o=p.add("audio_out",200,0);
  if(!a||!f||!o) return 2; f->global=false; p.connect(a->id,0,f->id,0); p.connect(f->id,0,o->id,0);
  auto rep=e.rebuild(p); if(rep.domains.at(f->id)!=Domain::Voice) return 3;
  float l[256],r[256],x[256],y[256]; float* out[]={l,r}; const float* in[]={x,y}; double energy=0;
  for(int b=0;b<30;++b){for(int i=0;i<256;++i){x[i]=.1f*std::sin((b*256+i)*.04f); y[i]=.05f*std::sin((b*256+i)*.06f);} e.process(out,2,in,2,nullptr,0,256,nullptr,0); for(float v:l){if(!std::isfinite(v))return 4;energy+=v*v;}}
  if(energy<.001||e.stats.activeVoices.load()!=count)return 5; std::printf("%d voices: %f\n",count,energy);
 } return 0;
}
