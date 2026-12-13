#pragma once
#include <array>
#include <vector>
#include <random>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <string>
namespace sg::mutator {
// Small online MLP: graph descriptors -> predicted validation utility.
class NeuralRanker {
public:
    using Features = std::array<float,24>;
    struct Sample { Features x; float y; };
    std::vector<Sample> samples;
    explicit NeuralRanker(unsigned seed=1) { std::mt19937 r(seed); std::uniform_real_distribution<float> d(-.2f,.2f); for(auto& row:w)for(auto& v:row)v=d(r); for(auto& v:out)v=d(r); }
    float predict(const Features& x) const { std::array<float,16> h{}; return forward(x,h); }
    void observe(const Features& x,float y) { if(!std::isfinite(y))return; for(float v:x)if(!std::isfinite(v))return; if(samples.size()>=512)samples.erase(samples.begin()); samples.push_back({x,std::clamp(y,0.f,1.f)}); }
    void train(unsigned epochs=8) { for(unsigned e=0;e<epochs;++e)for(const auto& s:samples){std::array<float,16> h{}; float p=forward(s.x,h), delta=(p-s.y)*p*(1-p); for(size_t j=0;j<h.size();++j){float g=delta*out[j]*(1-h[j]*h[j]);out[j]-=.08f*delta*h[j];for(size_t k=0;k<s.x.size();++k)w[j][k]-=.08f*g*s.x[k];bias[j]-=.08f*g;} ob-=.08f*delta;} }
    using Weights=std::array<float,417>;
    Weights weights() const { Weights a{};size_t i=0;for(auto& row:w)for(float v:row)a[i++]=v;for(float v:bias)a[i++]=v;for(float v:out)a[i++]=v;a[i]=ob;return a; }
    bool setWeights(const Weights& a){for(float v:a)if(!std::isfinite(v)||std::abs(v)>1000)return false;size_t i=0;for(auto& row:w)for(float& v:row)v=a[i++];for(float& v:bias)v=a[i++];for(float& v:out)v=a[i++];ob=a[i];return true;}
private:
    std::array<std::array<float,24>,16> w{}; std::array<float,16> bias{},out{}; float ob=0;
    float forward(const Features& x,std::array<float,16>& h) const {float z=ob;for(size_t j=0;j<h.size();++j){float a=bias[j];for(size_t k=0;k<x.size();++k)a+=w[j][k]*x[k];h[j]=std::tanh(a);z+=out[j]*h[j];}return 1.f/(1.f+std::exp(-std::clamp(z,-30.f,30.f)));}
};
}
