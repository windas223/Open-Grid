#include "SGPolyTranscribe.h"
#include <cstdio>
#include <random>
#include <fstream>
using namespace sg::transcribe;
struct GT { int p; double s, e; };
static void synth (std::vector<float>& x, double sr, const GT& n, float amp, int timbre, std::mt19937& rng) {
  const double f0 = 440.0 * std::pow (2.0, (n.p - 69) / 12.0);
  const long a = (long)(n.s*sr), b = std::min ((long)x.size(), (long)((n.e+0.15)*sr));
  std::uniform_real_distribution<float> U(0,1); float ph[16]; for (auto& q: ph) q = U(rng)*6.283f;
  const double B = timbre==0 ? 0.0004 : 0.0;   // piano inharmonicity
  for (int h = 1; h <= 15; ++h) {
    const double fh = f0*h*std::sqrt(1+B*h*h); if (fh > sr*0.45) break;
    float ah = timbre==0 ? 1.0f/h : timbre==1 ? (h%2? 1.0f/h : 0.15f/h) : 1.0f/(h*h);
    for (long i = a; i < b; ++i) { const double t = (i-a)/sr; double env = std::exp(-t*(timbre==0? 1.5+0.3*h : 0.3));
      if (i > (long)(n.e*sr)) env *= std::exp(-(i-(long)(n.e*sr))/sr*30.0);
      env *= std::min(1.0, t/0.005);
      x[i] += (float)(amp*ah*env*std::sin(6.283185*fh*t+ph[h])); } }
}
int main (int argc, char** argv) {
  const double sr = 44100; std::mt19937 rng (argc>1?atoi(argv[1]):1);
  int tp=0, fp=0, fn=0;
  for (int timbre = 0; timbre < 3; ++timbre) {
    std::vector<float> x ((size_t)(sr*20), 0.0f); std::vector<GT> gt;
    std::uniform_int_distribution<int> P(36, 84); std::uniform_real_distribution<float> A(0.15f,0.4f);
    double t = 0.2;
    while (t < 18.5) { int k = 1 + rng()%4; std::vector<int> used; double dur = 0.25 + (rng()%100)/100.0;
      for (int j = 0; j < k; ++j) { int p; do p = P(rng); while (std::find(used.begin(),used.end(),p)!=used.end()); used.push_back(p);
        GT g { p, t, t+dur }; gt.push_back(g); synth (x, sr, g, A(rng), timbre, rng); }
      t += dur + 0.05 + (rng()%30)/100.0; }
    float mx=0; for(float v:x) mx=std::max(mx,std::abs(v)); for(auto& v:x) v*=0.9f/mx;
    auto R = transcribe (x, sr);
    std::vector<char> used (R.notes.size(), 0); int ltp=0;
    for (auto& g : gt) { bool hit=false; for (size_t i=0;i<R.notes.size();++i) if(!used[i] && R.notes[i].pitch==g.p && std::abs(R.notes[i].start-g.s)<0.05){used[i]=1;hit=true;break;} ltp += hit; }
    const int lfp = (int)R.notes.size()-ltp, lfn = (int)gt.size()-ltp;
    printf("timbre %d: %zu notes, detected %zu, P %.3f R %.3f F1 %.3f (tuning %.1f ct)\n", timbre, gt.size(), R.notes.size(), ltp/(double)std::max(1,ltp+lfp), ltp/(double)gt.size(), 2.0*ltp/(2.0*ltp+lfp+lfn), R.tuningCents);
    tp+=ltp; fp+=lfp; fn+=lfn;
  }
  printf("OVERALL note F1 (onset 50 ms, exact pitch): %.3f  P %.3f R %.3f\n", 2.0*tp/(2.0*tp+fp+fn), tp/(double)(tp+fp), tp/(double)(tp+fn));
}
