#pragma once
#include "SGSequencer.h"
#include <random>
#include <limits>
namespace sg::musical {
inline int pc(int p) { return (p%12+12)%12; }
inline bool allowed(int p,int root,unsigned mask) { return (mask & (1u<<pc(p-root)))!=0; }
inline bool consonant(int a,int b) { int d=pc(a-b); return d!=1&&d!=6&&d!=11; }
inline bool generate(SeqPattern& result, float length, int root, unsigned mask, bool chords, unsigned seed, float grid) {
 if(!std::isfinite(length)||length<=0||length>4096||!std::isfinite(grid)||grid<=0) return false;
 root=pc(root); if(mask==0xfff) mask=0xab5;
 std::mt19937 rng(seed); using Tri=std::array<int,3>; std::vector<Tri> tri;
 for(int d=0;d<12;++d) for(int third:{3,4}) if(allowed(root+d,root,mask)&&allowed(root+d+third,root,mask)&&allowed(root+d+7,root,mask)) tri.push_back({root+d,root+d+third,root+d+7});
 if(tri.empty()) return false;
 auto tonic=std::find_if(tri.begin(),tri.end(),[&](auto t){return pc(t[0]-root)==0;});
 if(tonic==tri.end()) return false;
 SeqPattern out; out.lengthBeats=length; Tri prev{60+root,64+root,67+root}; int last=72+root; std::vector<int> motif;
 const int bars=(int)std::ceil(length/4); const float pulse=std::clamp(grid,0.25f,1.f);
 auto add=[&](float start,float len,int pitch,float vel){SeqNote n; n.start=start;n.len=std::min(len,length-start);n.pitch=pitch;n.vel=vel;if(n.len>0)out.notes.push_back(n);};
 for(int bar=0;bar<bars;++bar){float start=bar*4.f,end=std::min(length,start+4); Tri target=*tonic;
 if(bar!=0&&bar!=bars-1){int desired=(bar%4==3?7:bar%4==2?5:9); double best=1e9; for(auto t:tri){int d=pc(t[0]-root); double score=(d==desired?0:d==0?4:2)+(rng()%100)*.035; if(pc(t[0]-prev[0])==0)score+=2; if(score<best){best=score;target=t;}}}
 Tri voiced=prev; int best=9999; for(int a=48;a<=72;++a)for(int b=a+3;b<=76;++b)for(int c=b+3;c<=79;++c){if(c-a>16)break; unsigned bits=(1u<<pc(a))|(1u<<pc(b))|(1u<<pc(c)); unsigned want=(1u<<pc(target[0]))|(1u<<pc(target[1]))|(1u<<pc(target[2])); if(bits!=want)continue; int cost=std::abs(a-prev[0])+std::abs(b-prev[1])+std::abs(c-prev[2]); if(cost<best){best=cost;voiced={a,b,c};}}
 prev=voiced;
 if(chords){for(int p:voiced)add(start,(end-start)*.96f,p,.68f);continue;}
 int idx=0; for(float pos=start;pos<end-1e-5f;pos+=pulse,++idx){bool strong=idx==0||std::abs(std::fmod(pos-start,1.f))<1e-4f; if(!strong&&rng()%5==0)continue; int chosen=-1; double scoreBest=1e9; for(int p=60+root;p<=84+root;++p){if(!allowed(p,root,mask)||!consonant(p,last)||std::abs(p-last)>7)continue; bool chordTone=false;for(int q:target)chordTone|=pc(p)==pc(q); if(strong&&!chordTone)continue; if(bar==bars-1&&pos+pulse>=end&&pc(p-root)!=0)continue; double score=std::abs(p-last)*.8+(p==last?2:0)+(chordTone?0:2)+(rng()%100)*.035; if(bar>0&&!motif.empty())score+=.4*std::abs((p-last)-motif[idx%motif.size()]); if(score<scoreBest){scoreBest=score;chosen=p;}}
 if(chosen<0)continue; if(bar==0)motif.push_back(chosen-last); add(pos,pulse*.88f,chosen,strong?.85f:.67f);last=chosen; }
 }
 if(out.notes.empty())return false;out.sortNotes();result=std::move(out);return true;
}
}
