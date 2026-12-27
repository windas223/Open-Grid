#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace sg::blackbox {
inline double bound(double x,double a,double b){return std::isfinite(x)?std::clamp(x,a,b):0.;}
struct DNA { std::array<float,48> w{}; };
inline uint32_t random(uint32_t& s){s^=s<<13;s^=s>>17;s^=s<<5;return s;}
inline DNA mutate(DNA d,uint32_t& s,double amount){for(auto& w:d.w)if(random(s)%4==0)w=(float)bound(w+amount*(double(int(random(s)%2001)-1000)/1000),-1,1);return d;}
inline DNA initial(){DNA d;uint32_t s=1234567;for(auto& w:d.w)w=float(int(random(s)%2001)-1000)/1000;return d;}
struct Network {std::array<double,8> h{};double phase=0;
 double tick(const DNA& d,double hz,double sr,double a,double b,double memory,double freedom,int complexity){phase+=hz/sr;phase-=std::floor(phase);double x=std::sin(phase*6.283185307179586),y=std::cos(phase*6.283185307179586);auto old=h;double sum=0;for(int j=0;j<complexity;++j){int k=j*6;if(d.w[k+4]<-.8){h[j]=0;continue;}int link=(j+1+int(std::abs(d.w[k+3])*7))%complexity;double self=d.w[k+5]>.2?old[link]*d.w[k+5]*freedom:0;double z=x*d.w[k]+y*d.w[k+1]+a*d.w[k+2]+b*d.w[k+3]+old[j]*d.w[k+4]*memory+self;h[j]=std::tanh(z);sum+=h[j];}return .5*sum/complexity;}
};
inline bool validate(const DNA& d){Network n;double e=0;for(int i=0;i<2048;++i){double x=n.tick(d,220,48000,0,0,.8,1,8);if(!std::isfinite(x)||std::abs(x)>.51)return false;e+=x*x;}return e>0.01;}
struct Guardian {std::array<double,4> hp{},lp{},prev{};double fast=0,slow=0,gain=0,last=0,dcX=0,dcY=0,previous=0,hf=0;int hold=0;bool fault=false;
 double tick(double x,double sr,double volume,double voices){if(!std::isfinite(x)){x=0;hold=int(sr*.1);fault=true;}double dc=x-dcX+std::exp(-6.283185307179586*20/sr)*dcY;dcX=x;dcY=dc;x=dc;double a=1-std::exp(-6.283185307179586*30/sr),b=1-std::exp(-6.283185307179586*std::min(16000.,sr*.32)/sr);for(int j=0;j<4;++j){hp[j]+=a*(x-hp[j]);x-=hp[j];lp[j]+=b*(x-lp[j]);x=lp[j];}x*=bound(volume,0,1)/std::max(1.,voices);double delta=x-previous;previous=x;hf+=(delta*delta-hf)*std::min(1.,2000/sr);double e=x*x;fast+=(e-fast)*std::min(1.,1000/sr);slow+=(e-slow)*std::min(1.,10/sr);if((fast>0.025 && fast>8*(slow+1e-5)) || hf>0.04){hold=int(sr*.1);fault=true;}double target=std::min({1.,.125/std::sqrt(slow+1e-12),.20/(std::abs(x)+1e-12)});if(hold>0){--hold;target=0;}gain=target<gain?target:gain+(target-gain)*std::min(1.,20/sr);last=bound(x*gain,-.20,.20);return last;}
};
}
