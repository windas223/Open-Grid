#include "../Source/Core/SGEngine.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
int main()
{
    auto& registry = sg::Registry::get();
    int count = 0;
    for (const auto& t : registry.all())
        if (t->spec.cat == sg::Category::FFT)
        {
            ++count;
            std::cout << t->spec.id << " " << t->spec.ins.size() << " in " << t->spec.outs.size() << " out\n";
        }
    auto n = registry.create("fft_bins_in"), sink = registry.create("fft_bins_out");
    assert(n && sink && n->spec.ins.size()==6 && n->spec.outs.size()==6);
    float source[4][3]={{1,3,7},{2,6,9},{0,4,0},{0,8,2}}, dest[4][3]={};
    const float* src[4]; float* dst[4];
    for(int j=0;j<4;++j){src[j]=source[j];dst[j]=dest[j];}
    sg::GlobalInfo g{};
    g.specIn=src; g.specOut=dst; g.specBins=3; g.specNumIn=g.specNumOut=1;
    g.blockOffset=1; g.specBinHz=50;
    sg::Ctx c{}; c.gi=&g; c.n=2;
    float x[12][2]={}, y[12][2]={};
    const float* in[12]; float* out[12];
    for(int j=0;j<12;++j){in[j]=x[j];out[j]=y[j];}
    auto run=[&](unsigned mask){n->connectedIns.store(mask);n->process(c,in,out);};
    run(0);
    sink->process(c,out,nullptr);
    for(int j=0;j<4;++j) for(int k=1;k<=2;++k) assert(dest[j][k]==source[j][k]);
    assert(y[4][0]==5 && y[5][0]==10);
    x[0][0]=12; x[2][0]=5; run(3);
    assert(y[4][0]==13 && y[1][0]==0);
    x[4][0]=7; x[6][0]=1.57079633f; run(15);
    assert(std::abs(y[0][0])<1e-5 && std::abs(y[2][0]-7)<1e-5);
    x[8][0]=-1; x[9][0]=99; run(16);
    assert(y[0][0]==1 && y[1][0]==9);
    x[10][0]=99; x[11][0]=std::numeric_limits<float>::quiet_NaN(); run(48);
    assert(y[0][0]==7 && y[1][0]==6 && y[10][0]==100);
    c.gi=nullptr; run(0); for(auto& channel:y) for(float v:channel) assert(v==0);
    std::cout << count << " FFT specs, FFT Bins stereo tests PASS\n";
}
