#pragma once
#include "SGPolyTranscribe.h"

namespace sg::melodya {
struct Event {
    transcribe::Note note;
    double shift = 0, gain = 1, cents = 0;
    bool poly = false;
};
using Score = std::vector<Event>;
constexpr double tau = 6.283185307179586;
inline double hz(double key) { return 440 * std::exp2((key-69)/12); }

inline Score analyse(const std::vector<float>& left, const std::vector<float>& right, double sr)
{
    auto x = left;
    if (right.size()==x.size()) {
        double a=0,b=0;
        for(size_t i=0;i<x.size();++i) {
            a+=std::abs(left[i]+right[i]); b+=std::abs(left[i]-right[i]);
        }
        if(a>b*.15) for(size_t i=0;i<x.size();++i) x[i]=(left[i]+right[i])*.5f;
    }
    auto result=transcribe::transcribe(x,sr);
    Score score;
    for(auto n:result.notes) score.push_back({n,0,1,result.tuningCents});
    std::sort(score.begin(),score.end(),[](auto& a,auto& b){return a.note.start<b.note.start;});
    for(size_t i=0;i<score.size();++i) {
        auto& e=score[i];
        for(size_t j=i+1;j<score.size() && score[j].note.start<e.note.end-.025;++j)
            e.poly=score[j].poly=true;
        // Estimate local tuning from phase advance between overlapping windows.
        const int centre=int((e.note.start+e.note.end)*.5*sr);
        int half=int(sr*std::min(.06,(e.note.end-e.note.start)*.32));
        int hop=std::max(1,int(.008*sr));
        if(half<2 || centre-half<0 || centre+half+hop>=int(x.size())) continue;
        std::complex<double> p{},q{};
        double w=tau*hz(e.note.pitch)/sr;
        for(int k=-half;k<=half;++k) {
            auto c=std::polar(.5+.5*std::cos(k*tau/(2*half)),-w*k);
            p+=double(x[centre+k])*c; q+=double(x[centre+k+hop])*c;
        }
        if(std::abs(p)>half*.001) {
            double ratio=1+std::arg(q*std::conj(p)*std::polar(1.,-w*hop))/(w*hop);
            if(ratio>0 && std::abs(std::log2(ratio))<.04) e.cents=1200*std::log2(ratio);
        }
    }
    return score;
}

constexpr double maxSeconds=600.0;
inline bool validLength(size_t samples,double sr) {
    return sr>=8000 && sr<=384000 && samples>0 && samples<=sr*maxSeconds;
}

// Commit only the centre of each block. Context on both sides lets a held
// note continue through a seam without a new attack.
template<class Publish, class Cancel>
inline Score progressive(const std::vector<float>& l,const std::vector<float>& r,
                         double sr,Publish publish,Cancel cancelled) {
    Score result;
    if(!validLength(l.size(),sr)) return result;
    std::array<int,128> last;
    last.fill(-1);
    const size_t pad=size_t(.32*sr);
    for(size_t start=0;start<l.size();) {
        if(cancelled()) return {};
        const auto end=std::min(l.size(),start+size_t(sr*(start==0?.75:2.)));
        const auto lo=start>pad?start-pad:0,hi=std::min(l.size(),end+pad);
        auto slice=[&](const std::vector<float>& channel) {
            return channel.size()>=hi?std::vector<float>(channel.begin()+lo,channel.begin()+hi):std::vector<float>{};
        };
        auto part=analyse(slice(l),slice(r),sr);
        if(cancelled()) return {};
        for(auto event:part) {
            auto& n=event.note;
            n.start+=lo/sr; n.end+=lo/sr;
            if(n.end<=start/sr || n.start>=end/sr) continue;
            int& idx=last[n.pitch];
            if(idx>=0 && n.start<start/sr-.012 && result[idx].note.end>=start/sr-.012) {
                auto& prev=result[idx];
                prev.note.end=std::min(end/sr,n.end);
                prev.poly|=event.poly;
                continue;
            }
            n.start=std::max(n.start,start/sr);
            n.end=std::min(n.end,end/sr);
            if(n.end<=n.start) continue;
            idx=int(result.size());
            result.push_back(event);
        }
        start=end;
        publish(result,double(end)/l.size());
    }
    return result;
}

// Complex demodulation with a triangular low-pass. Replace only selected partials.
inline std::vector<float> render(const std::vector<float>& x,double sr,const Score& score)
{
    auto y=x;
    for(const auto& e:score) {
        if(e.shift==0 && e.gain==1) continue;
        int a=std::max(0,int(e.note.start*sr)), b=std::min(int(x.size()),int(e.note.end*sr));
        if(b<=a) continue;
        double f=hz(e.note.pitch+e.cents/100), ratio=std::exp2(e.shift/12);
        for(int h=1;h<=32 && f*h<sr*.48;++h) {
            double freq=h*f, width=std::min(.65*f,std::max(18.,freq*.033));
            bool shared=false;
            if(e.poly) for(const auto& other:score) {
                if(&other==&e || other.note.end<=e.note.start || other.note.start>=e.note.end) continue;
                double of=hz(other.note.pitch+other.cents/100);
                if(std::abs(freq-of*std::round(freq/of))<width*.8) { shared=true; break; }
            }
            if(shared) continue;
            const int r=std::max(2,int(sr/width));
            using C=std::complex<double>;
            std::vector<C> ring(r), sums(r);
            C sum{}, smooth{}, phase{1,0}, target{1,0};
            const C lag=std::polar(1.,-tau*freq*r/sr);
            const C step=std::polar(1.,tau*freq/sr), dest=std::polar(1.,tau*freq*ratio/sr);
            const double level=freq*ratio<sr*.48?e.gain:0.;
            for(int i=0;i<b-a+r-1;++i) {
                const int k=i%r;
                C z=i<b-a?double(x[a+i])*std::conj(phase):C{};
                phase*=step;
                sum+=z-ring[k]; ring[k]=z;
                smooth+=sum-sums[k]; sums[k]=sum;
                int t=i-r+1;
                if(t<0) continue;
                double fade=std::min({1.,t/(sr*.012),(b-a-1-t)/(sr*.012)});
                C orig=phase*lag;
                y[a+t]+=float((2.*fade/(double(r)*r))*std::real(smooth*(level*target-orig)));
                target*=dest;
            }
        }
    }
    return y;
}
}
