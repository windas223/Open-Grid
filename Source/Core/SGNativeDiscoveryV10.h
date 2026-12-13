#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <random>
#include <limits>
#include <sstream>
#include <locale>
namespace sg::nativeDiscovery {
enum class Kind { oscillator, filter, effect };
struct Candidate { Kind kind; double a,b; };
inline const char* name(Kind k) { return k==Kind::oscillator?"Oscillator":k==Kind::filter?"Filter":"Effect"; }
// Fixed, bounded grammar: no user text, pointers, heap, host calls or unbounded loops.
inline std::string body(Kind k) {
 if(k==Kind::oscillator) return R"(double hz=std::clamp(x,0.0,0.45*sr); phase+=hz/sr; phase-=std::floor(phase); double y=0; for(int h=1;h<=8;++h){ double f=h*hz/sr; double fade=std::clamp((0.48-f)/0.08,0.0,1.0); y+=fade*std::pow(a,h-1)*std::sin(6.283185307179586*h*phase+b*m*(h-1))/8.0; } return y*level;)";
 if(k==Kind::filter) return R"(double fc=std::clamp(1200.0*std::exp2(4*m),20.0,0.4*sr); double g=1-std::exp(-6.283185307179586*fc/sr); s1+=g*(x-s1); s2+=g*(s1-s2); return level*((1-a)*s1+a*s2+b*(x-s1));)";
 return R"(double g=1-std::exp(-6.283185307179586*1800/sr); s1+=g*(x-s1); double d=1+8*a*m; double wet=std::tanh(d*(x-b*s1))/d; return level*((1-a)*x+a*wet);)";
}
struct State { double phase=0,s1=0,s2=0; };
inline double sample(Candidate c, State& s,double x,double m,double level,double sr) {
 auto& phase=s.phase; auto& s1=s.s1; auto& s2=s.s2; const double a=c.a,b=c.b;
 if(c.kind==Kind::oscillator){ double hz=std::clamp(x,0.0,0.45*sr); phase+=hz/sr; phase-=std::floor(phase); double y=0; for(int h=1;h<=8;++h){ double f=h*hz/sr; double fade=std::clamp((0.48-f)/0.08,0.0,1.0); y+=fade*std::pow(a,h-1)*std::sin(6.283185307179586*h*phase+b*m*(h-1))/8.0; } return y*level; }
 if(c.kind==Kind::filter){ double fc=std::clamp(1200.0*std::exp2(4*m),20.0,0.4*sr); double g=1-std::exp(-6.283185307179586*fc/sr); s1+=g*(x-s1); s2+=g*(s1-s2); return level*((1-a)*s1+a*s2+b*(x-s1)); }
 double g=1-std::exp(-6.283185307179586*1800/sr); s1+=g*(x-s1); double d=1+8*a*m; double wet=std::tanh(d*(x-b*s1))/d; return level*((1-a)*x+a*wet);
}
inline double score(Candidate c) {
 double energy=0,contrast=0; int count=0;
 for(double sr:{44100.,48000.,96000.}) for(double m:{0.,0.5,1.}) { State s; for(int i=0;i<2048;++i){ double x=c.kind==Kind::oscillator? (i<1024?220.:1760.):(i==0?1.:0.7*std::sin(i*0.17)); double y=sample(c,s,x,m,1,sr); if(!std::isfinite(y)||std::abs(y)>2) return -1; energy+=y*y; contrast+=std::abs(y-(c.kind==Kind::oscillator?0:x)); ++count; }}
 if(energy/count<1e-6) return -1; return std::min(energy/count,0.15)+0.15*contrast/count;
}
inline std::string number(double x){std::ostringstream s;s.imbue(std::locale::classic());s.precision(17);s<<x;return s.str();}
inline std::string source(Candidate c,const std::string& title){
 const bool osc=c.kind==Kind::oscillator;
 return "SG_NAME (\""+title+"\")\nSG_CATEGORY (\"Discovered Modules\")\nSG_HELP (\"Bounded native DSP discovery; reference tested, native binary not certified.\")\n"+std::string(osc?"SG_INPUT (pitch, Pitch)\n":"SG_INPUT (audio, In)\n")+"SG_INPUT (mod, ShapeCV)\nSG_OUTPUT (audio, Out)\nSG_PARAM (Shape, 0, 1, 0.5)\nSG_PARAM (Level, 0, 1, 0.7)\nSG_UI (knob, Shape, \"Shape\", \"Audio-rate ShapeCV modulation\")\nSG_UI (knob, Level, \"Level\")\nstruct Voice { double phase=0,s1=0,s2=0; };\nstatic double tick(Voice& v,double x,double m,double level,double sr){ auto& phase=v.phase; auto& s1=v.s1; auto& s2=v.s2; const double a="+number(c.a)+", b="+number(c.b)+"; "+body(c.kind)+" }\nvoid process(Voice& v,const Context& ctx,const Inputs& in,Outputs& out,const Params& p,int n){ const double sr=std::clamp(ctx.sampleRate,8000.0,384000.0); for(int i=0;i<n;++i){ double x="+(osc?"mtof(in.Pitch[i])":"in.In[i]")+"; if(!std::isfinite(x)) x=0; double m=double(p.Shape)+in.ShapeCV[i]; if(!std::isfinite(m)) m=0.5; double level=std::isfinite(p.Level)?std::clamp(double(p.Level),0.0,1.0):0.0; double y=tick(v,std::clamp(x,"+(osc?"0.0,200000.0":"-1.0,1.0")+"),std::clamp(m,0.0,1.0),level,sr); if(!std::isfinite(y)){v=Voice{};y=0;} out.Out[i]=float(std::clamp(y,-1.0,1.0)); }}\n";
}
}
