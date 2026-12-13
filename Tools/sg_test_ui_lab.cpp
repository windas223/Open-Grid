#include "../Source/Core/SGUiLab.h"
#include <cassert>
#include <iostream>
int main(){for(int n:{1,8,32,128,256}){auto g=sg::uilab::evolve(n,42,128);for(int w:{320,640,960,1440})assert(sg::uilab::valid(sg::uilab::layout(g,n,w,560),w,560,n));}auto r=sg::uilab::research(64,42,128); assert(r.tested==128 && r.score>0); std::atomic<bool> stop{true}; assert(sg::uilab::research(64,42,128,&stop).tested==0); std::cout<<"UI Lab geometry PASS\n";}
