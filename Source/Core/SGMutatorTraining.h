#pragma once
#include "SGMutatorNeural.h"
namespace sg::mutator {
inline NeuralRanker::Weights sampleGradient(const NeuralRanker::Weights& w,const NeuralRanker::Sample& s){
 NeuralRanker::Weights g{}; std::array<float,16> h{}; float z=w[416];
 for(size_t j=0;j<16;++j){float a=w[384+j];for(size_t k=0;k<24;++k)a+=w[j*24+k]*s.x[k];h[j]=std::tanh(a);z+=w[400+j]*h[j];}
 float p=1/(1+std::exp(-std::clamp(z,-30.f,30.f))),d=(p-s.y)*p*(1-p);
 for(size_t j=0;j<16;++j){float v=d*w[400+j]*(1-h[j]*h[j]);for(size_t k=0;k<24;++k)g[j*24+k]=v*s.x[k];g[384+j]=v;g[400+j]=d*h[j];}g[416]=d;return g;
}
}
