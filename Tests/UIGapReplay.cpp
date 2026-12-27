// Feed width height, detected x y w h, plot x y w h. Only the recorded
// rectangle can be reconstructed from old logs, not the full pixel mask.
#include "../Source/UI/UIGapPolicy.h"
#include <iostream>
using namespace sgui::uigap;
int main(){
    int w,h,x,y,a,b,l,t,c,d,known=0,unknown=0,stillLarge=0;
    while(std::cin>>w>>h>>x>>y>>a>>b>>l>>t>>c>>d){
        if(!c||!d){++unknown;continue;}
        ++known;
        Mask m{};
        for(int j=0;j<rows;++j)for(int i=0;i<cols;++i){
            int px=(2*i+1)*w/(2*cols),py=(2*j+1)*h/(2*rows);
            m[j][i]=px>=x&&px<x+a&&py>=y&&py<y+b;
        }
        if(large(outsidePlot(m,w,h,l,t,l+c,t+d)))++stillLarge;
    }
    std::cout<<known<<" known plots, "<<unknown<<" missing, "<<stillLarge<<" recorded rectangles still large outside plots\n";
    return known==0;
}
