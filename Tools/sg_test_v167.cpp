#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
#include <chrono>
#include <functional>
using namespace sg;
static const float sr=48000; static int fails=0;
static void check(bool ok,const char* w){ std::printf("  [%s] %s\n",ok?"ok":"FAIL",w); if(!ok)++fails; }
static void fft(std::vector<std::complex<double>>& a){ size_t n=a.size(); for(size_t i=1,j=0;i<n;++i){size_t b=n>>1;for(;j&b;b>>=1)j^=b;j^=b;if(i<j)std::swap(a[i],a[j]);} for(size_t len=2;len<=n;len<<=1){double ang=-2*M_PI/len; std::complex<double> wl(cos(ang),sin(ang)); for(size_t i=0;i<n;i+=len){std::complex<double> w(1);for(size_t k=0;k<len/2;++k){auto u=a[i+k],v=a[i+k+len/2]*w;a[i+k]=u+v;a[i+k+len/2]=u-v;w*=wl;}}}}
struct R { std::vector<float> l, r; double secs; };
static int idx(Node* n,const char* nm){ for(int i=0;i<n->numParams();++i) if(n->spec.params[i].name==nm) return i; return -1; }
R render(const char* type, std::vector<std::pair<const char*,float>> set, int blocks=400, int note=57){
 Engine e; e.prepare(sr,256); Patch p; int s=p.add(type,0,0)->id; int o=p.add("audio_out",200,0)->id; p.connect(s,0,o,0); p.find(s)->global=false;
 Node* n=p.find(s)->node.get(); for(auto& kv:set){ int i=idx(n,kv.first); if(i<0) std::printf("no param %s\n",kv.first); else n->setParam(i,kv.second);} 
 e.rebuild(p); R r; std::vector<float> l(256),rr(256),z(256,0); float* oo[2]{l.data(),rr.data()}; const float* in[2]{z.data(),z.data()};
 auto t0=std::chrono::steady_clock::now();
 for(int b=0;b<blocks;++b){ MidiEv on{0,0x90,(uint8_t)note,100}; e.process(oo,2,in,2,in,2,256,b==0?&on:nullptr,b==0?1:0); r.l.insert(r.l.end(),l.begin(),l.end()); r.r.insert(r.r.end(),rr.begin(),rr.end()); }
 r.secs=std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count(); return r; }
double rms(const std::vector<float>& y){ double s=0; for(size_t i=y.size()/2;i<y.size();++i) s+=y[i]*y[i]; return std::sqrt(s/(y.size()/2)); }
double corrLR(const R& r){ double ab=0,aa=0,bb=0; for(size_t i=r.l.size()/2;i<r.l.size();++i){ab+=r.l[i]*r.r[i];aa+=r.l[i]*r.l[i];bb+=r.r[i]*r.r[i];} return ab/std::sqrt(aa*bb+1e-20); }
// number of distinct spectral peaks within +-60 cents of f (fundamental)
int peaksNear(const std::vector<float>& y,double f){ int N=65536; std::vector<std::complex<double>> a(N); for(int i=0;i<N;++i){double x=2*M_PI*i/N; a[i]=y[y.size()-N+i]*(0.35875-0.48829*cos(x)+0.14128*cos(2*x)-0.01168*cos(3*x));} fft(a);
 int lo=(int)(f*pow(2,-0.8/12)*N/sr), hi=(int)(f*pow(2,0.8/12)*N/sr); double mx=0; for(int k=lo;k<=hi;++k) mx=std::max(mx,std::abs(a[k])); int c=0; for(int k=lo+1;k<hi;++k){ double v=std::abs(a[k]); if(v>std::abs(a[k-1])&&v>=std::abs(a[k+1])&&v>mx*0.05) ++c;} return c; }
// render: slave type, master type, connection port name, master tune
std::vector<float> renderMod(const char* slave,const char* master,const char* port,float mtune,float stune,int note, float amt=1.0f){
 Engine e; e.prepare(sr,256); Patch p; int s=p.add(slave,0,0)->id; int o=p.add("audio_out",200,0)->id; p.connect(s,0,o,0);
 if(master){ int m=p.add(master,-200,0)->id; p.find(m)->node->setParam(0,mtune); int pi=-1; auto& sp=p.find(s)->node->spec; for(int i=0;i<(int)sp.ins.size();++i) if(sp.ins[i].name==port) pi=i; p.connect(m,0,s,pi); p.find(s)->node->setInAmount(pi,amt);} 
 p.find(s)->node->setParam(0,stune);
 e.rebuild(p); std::vector<float> y,l(256),r(256),z(256,0); float* oo[2]{l.data(),r.data()}; const float* in[2]{z.data(),z.data()};
 for(int b=0;b<200;++b){ MidiEv on{0,0x90,(uint8_t)note,100}; e.process(oo,2,in,2,in,2,256,b==0?&on:nullptr,b==0?1:0); y.insert(y.end(),l.begin(),l.end()); } return y; }
// energy (dB re total) not within +-2 bins of multiples of f
double inharm(const std::vector<float>& y,double f){ int N=32768; std::vector<std::complex<double>> a(N); for(int i=0;i<N;++i) {double x=2*M_PI*i/N; a[i]=y[y.size()-N+i]*(0.35875-0.48829*cos(x)+0.14128*cos(2*x)-0.01168*cos(3*x));} fft(a); double tot=0,off=0; for(int k=1;k<N/2;++k){ double fr=k*sr/N; if(fr>20000) break; double e=std::norm(a[k]); tot+=e; double h=fr/f; double d=std::abs(h-std::round(h))*f/(sr/N); if(d>6) off+=e;} return 10*log10(off/tot+1e-20);}
double specdiff(const std::vector<float>& a,const std::vector<float>& b){ int N=16384; std::vector<std::complex<double>> x(N),y(N); for(int i=0;i<N;++i){double w=0.5-0.5*cos(2*M_PI*i/N); x[i]=a[a.size()-N+i]*w; y[i]=b[b.size()-N+i]*w;} fft(x); fft(y); double d=0,t=0; for(int k=1;k<N/2;++k){ d+=std::norm(std::abs(x[k])-std::abs(y[k])); t+=std::norm(x[k]);} return 10*log10(d/t+1e-20);}
int main(){
 double f=220;
 std::printf("[unison]\n");
 auto one=render("saw",{}); auto oneB=render("saw",{{"Uni Voices",1}});
 double d=0; for(size_t i=0;i<one.l.size();++i) d=std::max(d,(double)std::abs(one.l[i]-oneB.l[i]));
 check(d==0.0,"Uni Voices 1: identical to the plain oscillator");
 auto u7=render("saw",{{"Uni Voices",7},{"Uni Detune",100}},400,81); one=render("saw",{},400,81); f=880;
 std::printf("  saw x7, 100 ct at A5: %d peaks around the fundamental, level %.3f (1 voice %.3f), L/R corr %.2f, CPU %.2f%%\n", peaksNear(u7.l,f), rms(u7.l), rms(one.l), corrLR(u7), u7.secs/(400*256/sr)*100);
 check(peaksNear(u7.l,f)>=5,"7 detuned voices are there");
 check(std::abs(20*log10(rms(u7.l)/rms(one.l)))<6,"level stays close to one voice (power-normalised)");
 check(corrLR(u7)<0.8,"stereo spread");
 auto u7m=render("saw",{{"Uni Voices",7},{"Uni Detune",40},{"Uni Spread",0}});
 check(corrLR(u7m)>0.999,"Spread 0 = mono");
 for(const char* t : {"sine","pulse","triangle","supersaw","fm_op","phase_dist","wavetable","spectral_osc","additive","fm3","complex_osc","macro_osc","karplus","vector_synth","modal","crossmod"}){
   auto a=render(t,{}), b=render(t,{{"Uni Voices",5},{"Uni Detune",60}});
   bool fin=true; for(float x:b.l) fin&=std::isfinite(x);
   std::printf("  %-13s 1 voice rms %.3f, 5 voices rms %.3f, corr %.2f, %s\n", t, rms(a.l), rms(b.l), corrLR(b), fin?"finite":"NOT FINITE");
   char m[96]; std::snprintf(m,96,"%s: unison plays (finite, audible)",t); check(fin && rms(b.l)>0.2*rms(a.l) && rms(a.l)>1e-4, m);
 }
 f=220; auto dr=render("saw",{{"Uni Drift",1}},800);
 check(peaksNear(dr.l,f)>=1 && rms(dr.l)>0.1,"Drift alone (1 voice) plays");
 
 std::printf("\n[pitch / sync / PW from oscillators]\n");
 { double f48=440*pow(2,(48-69)/12.0);
   auto dry=renderMod("saw",nullptr,"",0,0,48), pm=renderMod("saw","sine","Pitch",0,0,48), lfo=renderMod("saw","lfo","Pitch",0,0,48);
   double lv=0; for(size_t i=lfo.size()/2;i<lfo.size();++i) lv+=lfo[i]*lfo[i]; lv=std::sqrt(lv/(lfo.size()/2));
   std::printf("  osc -> Pitch: spectrum change %.1f dB; LFO -> Pitch: level %.3f (the note stays)\n", specdiff(dry,pm), lv);
   check(specdiff(dry,pm)>-3 && lv>0.3,"pitch modulation keeps the note and is clearly audible");
   struct C { const char* s; const char* m; double lim; } cs[]={{"saw","saw",-38},{"pulse","sine",-45},{"sine","saw",-48},{"triangle","saw",-45},{"supersaw","saw",-37},{"fm_op","saw",-42}};
   for(auto& c:cs){ auto a=renderMod(c.s,nullptr,"",0,9.3f,48), b=renderMod(c.s,c.m,"Sync",0,9.3f,48); double ih=inharm(b,f48);
     std::printf("  %s -> %s.Sync: locked to the master, inharmonic (aliasing) %.1f dB, change %.1f dB\n", c.m,c.s,ih,specdiff(a,b));
     char m[96]; std::snprintf(m,96,"hard sync on %s works and is band-limited (< %.0f dB)",c.s,c.lim); check(ih<c.lim && specdiff(a,b)>-6,m); }
   auto pd=renderMod("pulse",nullptr,"",0,0,48), pw=renderMod("pulse","sine","Width",-12,0,48);
   std::printf("  sine -> pulse.Width: change %.1f dB\n", specdiff(pd,pw)); check(specdiff(pd,pw)>-6,"PW modulation from an oscillator is audible");
 }
 std::printf("\n[new modules]\n");
 auto run=[&](const char* type, std::vector<std::pair<const char*,float>> set, std::function<float(int,int)> inFn, int nIns, int samples, std::vector<int> conn={}){
   Node* n=nullptr; auto node=Registry::get().create(type); n=node.get(); n->prepare(sr); n->setVoiceReserve(1);
   for(auto& kv:set){ int i=idx(n,kv.first); if(i<0) std::printf("no param %s\n",kv.first); else n->setParam(i,kv.second);} n->snapSmoothing();
   uint64_t m=0; for(int c:conn) m|=(uint64_t)1<<c; n->connectedIns.store(m);
   const int nI=(int)n->spec.ins.size(), nO=(int)n->spec.outs.size(); std::vector<std::vector<float>> ib(nI*2,std::vector<float>(64)), ob(nO*2,std::vector<float>(64)); std::vector<const float*> ip(nI*2); std::vector<float*> op(nO*2);
   for(int k=0;k<nI*2;++k) ip[k]=ib[k].data(); for(int k=0;k<nO*2;++k) op[k]=ob[k].data();
   std::vector<std::vector<float>> res(nO); GlobalInfo gi; gi.sampleRate=sr; VoiceInfo vi; vi.active=vi.gate=true;
   for(int pos=0;pos<samples;pos+=64){ n->updateSmoothing(1.0f); n->beginBlock(gi);
     for(int k=0;k<nI;++k){ const auto& ps=n->spec.ins[k]; for(int i=0;i<64;++i){ float v=inFn(k,pos+i); if(std::isnan(v)) v=ps.param>=0?n->p(ps.param):0.0f; ib[k*2][i]=ib[k*2+1][i]=v; } }
     Ctx c; c.n=64; c.sr=sr; c.voice=0; c.vi=&vi; c.gi=&gi; c.perVoice=false; n->process(c,ip.data(),op.data());
     for(int o=0;o<nO;++o) res[o].insert(res[o].end(),ob[o*2].begin(),ob[o*2].end()); }
   return res; };
 const float NA=std::nanf("");
 { auto r=run("z_delay",{},[&](int,int t){return (float)t;},1,256); check(r[0][10]==9.0f && r[0][0]==0.0f,"Unit Delay: exactly one sample"); }
 { auto r=run("delay_line",{{"Time",10}},[&](int k,int t){return k==0? (t==100?1.0f:0.0f) : NA;},2,2048); int pk=0; for(int i=0;i<2048;++i) if(std::abs(r[0][i])>std::abs(r[0][pk])) pk=i;
   std::printf("  Delay Line 10 ms: impulse at %d (want %d)\n",pk,100+480); check(pk==580,"Delay Line: sample-exact delay time"); }
 { auto r=run("integrator",{{"Gain",1}},[&](int k,int){return k==0?1.0f:0.0f;},2,48000); std::printf("  Integrator: 1 for 1 s -> %.4f\n",r[0][47999]); check(std::abs(r[0][47999]-1.0f)<1e-3,"Integrator: 1 per second"); }
 { auto r=run("differentiator",{{"Gain",1}},[&](int,int t){return t*0.001f;},1,256); check(std::abs(r[0][100]-48.0f)<0.01f,"Differentiator: slope per second"); }
 { auto r=run("edge_detect",{{"Mode",0},{"Pulse",1}},[&](int,int t){return std::sin(2*M_PI*t/4800.0);},1,9600); int e=0; for(int i=1;i<9600;++i) e+=r[0][i]>0&&r[0][i-1]<=0; check(e==2,"Edge Detect: one trigger per rising crossing"); }
 { auto r=run("schmitt",{{"High",0.5f},{"Low",-0.5f}},[&](int,int t){return (float)(std::sin(2*M_PI*t/4800.0)+0.3*std::sin(2*M_PI*t/23.0));},1,9600); int e=0; for(int i=1;i<9600;++i) e+=r[0][i]!=r[0][i-1]; check(e==4,"Schmitt Trigger: no chatter on a noisy signal"); }
 { auto r=run("compare",{{"Mode",4}},[&](int k,int){return k==0?0.5f:0.5004f;},2,64); check(r[0][0]==1.0f,"Compare: equal within tolerance"); }
 { auto r=run("math_fn",{{"Function",0}},[&](int,int){return 2.0f;},1,64); auto r2=run("math_fn",{{"Function",4}},[&](int,int){return -1.0f;},1,64);
   check(std::abs(r[0][0]-1.41421f)<1e-4 && std::isfinite(r2[0][0]),"Math Fn: sqrt, safe log of negatives"); }
 { auto r=run("wrap_fold",{{"Mode",1}},[&](int k,int){return k==0?1.5f:NA;},3,64); auto w=run("wrap_fold",{{"Mode",0}},[&](int k,int){return k==0?1.5f:NA;},3,64);
   check(std::abs(r[0][0]-0.5f)<1e-5 && std::abs(w[0][0]+0.5f)<1e-5,"Wrap / Fold: 1.5 folds to 0.5, wraps to -0.5"); }
 { auto lp=run("biquad",{{"Type",0},{"Freq",1000},{"Q",0.7071f}},[&](int k,int t){return k==0?(float)std::sin(2*M_PI*1000*t/sr):NA;},4,48000);
   double s=0; for(int i=24000;i<48000;++i) s+=lp[0][i]*lp[0][i]; const double db=20*log10(std::sqrt(s/24000)/0.70711);
   std::printf("  Biquad LP at its cutoff: %.2f dB\n",db); check(std::abs(db+3.01)<0.05,"Biquad: -3 dB at the cutoff (Butterworth Q)"); }
 { // Switch: 3 connected inputs (In 1, In 2, In 5), Select steps over the connected ones
   auto r=run("switch",{{"Select",2},{"Fade",0}},[&](int k,int){return k==0?NA:(float)(k-1);},34,128,{2,3,6});
   check(std::abs(r[0][100]-2.0f)<1e-6,"Switch: Select 2 = the 2nd connected input");
   auto s3=run("switch",{{"Select",3},{"Fade",0}},[&](int k,int){return k==0?NA:(float)(k-1);},34,128,{2,3,6});
   check(std::abs(s3[0][100]-5.0f)<1e-6,"Switch: Select 3 = the 3rd connected input (In 5), unconnected ones are skipped");
   auto nx=run("switch",{{"Select",1},{"Fade",5}},[&](int k,int t){return k==0?NA: k==1?((t/2400)%2?1.0f:0.0f):(float)(k-1);},34,9600,{2,3,6});
   float jump=0; for(int i=1;i<9600;++i) jump=std::max(jump,std::abs(nx[0][i]-nx[0][i-1]));
   check(nx[0][3000]==2.0f && nx[0][7900]==5.0f && jump<0.05f,"Switch: Next steps through the inputs with a click-free crossfade"); }
 { auto r=run("xfade",{{"Position",0.5f}},[&](int k,int){return k==0?NA:(float)k;},33,64,{1,2,3});
   check(std::abs(r[0][10]-2.0f)<1e-5,"XFade: middle position = the middle input of three");
   auto q=run("xfade",{{"Position",0.25f}},[&](int k,int){return k==0?NA:(k==1?1.0f:0.0f);},33,64,{1,2,3});
   check(std::abs(q[0][10]-0.70711f)<1e-4,"XFade: equal power between neighbours"); }
 { auto r=run("router",{{"Select",3},{"Fade",0}},[&](int k,int){return k==0?1.0f:NA;},2,256); check(r[2][200]==1.0f && r[0][200]==0.0f,"Router: input on output 3 only"); }
 { auto r=run("glide",{{"Glide",100}},[&](int,int t){return t<4800?48.0f:60.0f;},1,48000);
   int t99=-1; for(int i=4800;i<48000;++i) if(r[0][i]>59.88f){t99=i-4800;break;}
   std::printf("  Glide 100 ms: 99 %% of the way after %.1f ms\n",t99/48.0); check(std::abs(t99/48.0-100.0)<2.0 && r[0][0]==48.0f,"Glide: one knob = the glide time, no slide on the first note"); }
 { auto r=run("arith",{{"Op",4}},[&](int k,int){return k==0?-1.0f:3.0f;},2,64); auto q=run("arith",{{"Op",3}},[&](int k,int){return k==0?1.0f:0.0f;},2,64);
   check(std::abs(r[0][5]-2.0f)<1e-6 && q[0][5]==0.0f,"Arithmetic: -1 mod 3 = 2, division by zero is safe"); }
 { // Memory: write a ramp once (gate on), then read it back with a phase
   auto r=run("memory",{{"Size",16},{"Position",0},{"Interp",0}},[&](int k,int t){ if(k==0) return (float)(t%16)*0.1f; if(k==1) return t<16?1.0f:0.0f; if(k==2) return (float)(t%16); if(k==3) return (float)((t+5)%16); return 0.0f; },5,256);
   check(std::abs(r[0][100]-(float)((100+5)%16)*0.1f)<1e-6,"Memory: written values read back by index");
   auto c=run("memory",{{"Size",16},{"Position",0},{"Interp",1}},[&](int k,int t){ if(k==0) return (float)(t%16); if(k==1) return t<16?1.0f:0.0f; if(k==2) return (float)(t%16); if(k==3) return 2.5f; return 0.0f; },5,64);
   check(std::abs(c[0][40]-2.5f)<1e-6,"Memory: linear interpolation between entries"); }
 { auto r=run("timer",{{"Length",100},{"Mode",0}},[&](int,int t){return (t>=480&&t<500)?1.0f:0.0f;},1,48000);
   check(std::abs(r[0][480+2400]-0.05f)<1e-4 && std::abs(r[1][480+2400]-0.5f)<1e-3 && r[2][480+2400]==1.0f && r[2][480+6000]==0.0f,"Timer: seconds since trigger, ramp, gate for Length"); }
 { // the banks are big: Switch 62, XFade 63 inputs
   auto ns=Registry::get().create("switch"); auto nx=Registry::get().create("xfade");
   check(ns->spec.ins.size()==64 && nx->spec.ins.size()==64,"Switch / XFade: input banks grow up to the engine's 64 ports (62 / 63 inputs)");
   auto r=run("switch",{{"Select",40},{"Fade",0}},[&](int k,int){return k<2?NA:(float)(k-1);},64,128,[]{std::vector<int> v; for(int k=2;k<64;++k) v.push_back(k); return v;}());
   check(std::abs(r[0][100]-40.0f)<1e-6,"Switch: Select 40 of 62 connected inputs"); }
 std::printf("\n[unison detune on many oscillators]\n");
 for(const char* t : {"sine","pulse","triangle","fm_op","wavetable","phase_dist"}){
   auto b=render(t,{{"Uni Voices",5},{"Uni Detune",80},{"Uni Mode",0}},400,57); int pk=peaksNear(b.l,220.0);
   std::printf("  %-11s 5 voices, 80 ct: %d peaks around 220 Hz\n",t,pk); char m[80]; std::snprintf(m,80,"%s: unison voices are really detuned",t); check(pk>=4,m); }
 std::printf(fails?"\n%d FAILED\n":"\nALL PASS\n",fails); return fails; }
