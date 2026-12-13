#include "SGGenerative.h"
#include <cassert>
int main(){using namespace sg::gen; for(int n=1;n<=64;++n)for(int h=0;h<=n;++h){int count=0;for(int i=0;i<n;++i)count+=pulse(i,h,n);assert(count==h);} for(int i=-100;i<100;++i){assert(occurs(4,0,i)==(i%4==0));assert(unit(i)>=0&&unit(i)<1);assert(unit(i)==unit(i));} assert(curve(0,2,-1)==0);assert(curve(.5,2,-1)==2);assert(curve(1,2,-1)==-1);}
