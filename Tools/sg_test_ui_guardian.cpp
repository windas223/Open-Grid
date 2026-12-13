#include "../Source/Core/SGUiLab.h"
#include <cassert>
#include <iostream>
int main(){using namespace sg::uilab; for(int p=0;p<3;++p){Genome g;g.palette=p;assert(guardian(g));} Genome g;g.palette=99;assert(!guardian(g));g={};g.style=4;assert(!guardian(g));g={};g.gap=1;assert(!guardian(g));for(int n:{1,64,256}){auto r=research(n,42,128);assert(r.score>0&&guardian(r.genome));assert(r.tested==r.accepted+r.rejected);}std::atomic<bool> stop{true};assert(research(1,42,-1,&stop).tested==0);std::cout<<"Guardian PASS\n";}
