#include "SGMelodya.h"
#include <iostream>
int main(){int sr=8000;std::vector<float>x(sr*600);for(int i=0;i<sr;++i)x[i]=x[x.size()-sr+i]=.25*sin(440*sg::melodya::tau*i/sr);int calls=0;double p=0;auto s=sg::melodya::progressive(x,{},sr,[&](auto&,double f){p=f;++calls;},[]{return false;});std::cout<<calls<<" "<<p<<" "<<s.size()<<std::endl;return !(p==1 && s.size()>=2 && s.back().note.end>599.8);}
