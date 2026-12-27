#pragma once
#include <vector>
#include <algorithm>
#include <random>
#include <cmath>
#include <array>
#include <atomic>
#include <cstdint>
namespace sg::uilab {
struct Genome { int columns=4, gap=12, height=112, style=0, palette=0; };
// Restricted design grammar: no generated imagery, animation or arbitrary code.
struct Palette { uint32_t bg, accent, text; };
inline constexpr std::array<Palette,3> palettes{{{0xff15181e,0xff5ee8d2,0xffe9edf3},{0xff18202b,0xff8cbcff,0xffedf2fa},{0xff24201d,0xffe3bd83,0xfff5eee5}}};
inline double luminance(uint32_t c) { auto f=[](double v){v/=255.;return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4);}; return .2126*f((c>>16)&255)+.7152*f((c>>8)&255)+.0722*f(c&255); }
inline double contrast(uint32_t a,uint32_t b){double x=luminance(a),y=luminance(b);return (std::max(x,y)+.05)/(std::min(x,y)+.05);}
inline bool guardian(Genome g){if(g.columns<1||g.columns>8||g.gap<10||g.gap>24||g.height<100||g.height>140||g.style<0||g.style>2||g.palette<0||g.palette>=int(palettes.size()))return false; auto p=palettes[g.palette];return contrast(p.text,p.bg)>=7&&contrast(p.accent,p.bg)>=4.5;}
struct Rect { int x,y,w,h,page; };
struct Layout { std::vector<Rect> cells; int pages=1; double score=0; };
inline Layout layout(Genome g,int n,int w,int h) {
 Layout l; if(n<0||n>4096||w<320||h<200) return l;
 int gap=std::clamp(g.gap,8,24), cols=std::clamp(g.columns,1,std::max(1,(w-gap)/(140+gap))), ch=std::clamp(g.height,80,140);
 int cw=(w-gap*(cols+1))/cols, rows=std::max(1,(h-48-gap)/(ch+gap)), cap=cols*rows;
 for(int i=0;i<n;++i){int k=i%cap; l.cells.push_back({gap+(k%cols)*(cw+gap),48+gap+(k/cols)*(ch+gap),cw,ch,i/cap+1});}
 l.pages=std::max(1,(n+cap-1)/cap); l.score=100.0/l.pages + std::min(cw,240)*.08 + ch*.06-gap*.1; return l;
}
inline bool valid(const Layout& l,int w,int h,int n){ if((int)l.cells.size()!=n)return false; for(size_t i=0;i<l.cells.size();++i){auto a=l.cells[i]; if(a.x<0||a.y<0||a.w<100||a.h<70||a.x+a.w>w||a.y+a.h>h)return false; for(size_t j=0;j<i;++j){auto b=l.cells[j]; if(a.page==b.page&&a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h)return false;}} return true; }
inline Genome evolve(int n,unsigned seed,int rounds=256){std::mt19937 rng(seed); Genome best; double score=-1; for(int i=0;i<rounds;++i){Genome g=best; if(i%4==0)g={1+int(rng()%8),8+int(rng()%17),80+int(rng()%61),int(rng()%4),int(rng()%3)}; else {switch(rng()%5){case 0:g.columns=1+int(rng()%8);break;case 1:g.gap=8+int(rng()%17);break;case 2:g.height=80+int(rng()%61);break;case 3:g.style=int(rng()%4);break;default:g.palette=int(rng()%3);}} double s=0; bool ok=true; for(auto w:{320,640,960,1440}){auto l=layout(g,n,w,560);ok &= valid(l,w,560,n);s+=l.score;} if(ok&&s>score){best=g;score=s;}}return best;}
struct Research { Genome genome; double score=-1; int tested=0, accepted=0, rejected=0; };
inline Research research(int n,unsigned seed,int rounds,const std::atomic<bool>* stop=nullptr) {
 std::mt19937 rng(seed); Research r; std::array<Genome,8> archive{}; std::array<double,8> scores; scores.fill(-1);
 for(int i=0;(rounds<0 || i<rounds) && !(stop && stop->load());++i){
  Genome g=archive[rng()%archive.size()]; if(i%5==0) g={1+int(rng()%8),10+int(rng()%15),100+int(rng()%41),int(rng()%3),int(rng()%3)};
  else {switch(rng()%5){case 0:g.columns=1+int(rng()%8);break;case 1:g.gap=10+int(rng()%15);break;case 2:g.height=100+int(rng()%41);break;case 3:g.style=int(rng()%3);break;default:g.palette=int(rng()%3);}}
  ++r.tested; if(!guardian(g)){++r.rejected;continue;} double score=0; bool ok=true; for(int w:{320,480,640,960,1440}) for(int h:{360,560,800}) {auto l=layout(g,n,w,h); if(!valid(l,w,h,n)){ok=false;break;} score+=l.score;}
  if(!ok){++r.rejected;continue;} ++r.accepted; auto bin=(size_t)std::clamp(g.columns-1,0,7); if(score>scores[bin]){scores[bin]=score;archive[bin]=g;} if(score>r.score){r.score=score;r.genome=g;}
 } return r;
}
}
