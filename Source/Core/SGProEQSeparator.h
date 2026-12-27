#pragma once
#include "SGCore.h"
namespace sg::proeq {
// Streaming complementary stereo STFT separator. Fixed N-sample latency.
// Shared stereo mask preserves interchannel phase; inverse FFT is unnormalised.
// Experimental core, not yet connected to the EQ latency/graph contract.
struct HarmonicSeparator {
    static constexpr int N=1024,H=256,R=2*N;
    struct SpectralBand { float freq=1000,q=1,range=0,threshold=-24,ratio=2; int channel=0,target=0; };
    std::array<SpectralBand,30> spectralBands{}; int spectralCount=0;
    std::array<float,R> correctionL{},correctionR{};
    std::array<std::complex<float>,N> ca{},cb{};
    std::array<float,N/2+1> gainL{},gainR{};
    struct Sample { float transientL, transientR, sustainL, sustainR; };
    std::array<float,N> l{},r{},window{};
    std::array<float,R> ol{},orr{};
    std::array<float,N/2+1> slow{},mask{};
    std::array<std::complex<float>,N> a{},b{};
    std::array<std::complex<float>,N/2+1> prevA{},prevB{},olderA{},olderB{};
    std::array<float,N/2+1> magnitude{}, harmonic{}, trackedBin{}, trackedAge{}, nextBin{}, nextAge{};
    static constexpr int Short=256;
    std::array<std::complex<float>,Short> shortL{},shortR{};
    std::array<float,Short/2+1> shortPrev{},shortNovelty{};
    const FFT* fft=nullptr; const FFT* shortFFT=nullptr;
    unsigned pos=0; int frames=0;
    void prepare() { *this=HarmonicSeparator{}; fft=&FFT::get(N); shortFFT=&FFT::get(Short); for(int i=0;i<N;++i) window[i]=std::sqrt(0.5f-0.5f*std::cos(kTwoPi*i/N)); }
    Sample push(float x,float y,float sensitivity=6.f,float releaseMs=60.f,float sampleRate=48000.f) noexcept {
        const unsigned p=pos; const int j=p%N, o=p%R;
        const float dl=l[j],dr=r[j], sl=ol[o],sr=orr[o];
        const float cl=correctionL[o],cr=correctionR[o]; correctionL[o]=correctionR[o]=0;
        ol[o]=orr[o]=0; l[j]=x;r[j]=y; ++pos;
        // Short analysis is staggered from the synthesis hop to spread FFT cost.
        if(pos%H==H/2) {
            for(int i=0;i<Short;++i) {
                const int k=(pos+N-Short+i)%N;
                const float w=.5f-.5f*std::cos(kTwoPi*i/Short);
                shortL[i]={l[k]*w,0}; shortR[i]={r[k]*w,0};
            }
            shortFFT->perform(shortL.data(),false); shortFFT->perform(shortR.data(),false);
            for(int k=0;k<=Short/2;++k) {
                const float m=std::sqrt(std::norm(shortL[k])+std::norm(shortR[k]));
                shortNovelty[k]=std::clamp((m-shortPrev[k])/(m+1e-6f),0.f,1.f);
                shortPrev[k]=m;
            }
        }
        if(pos%H==0) {
            const float recovery=1.f-std::exp(-1000.f*H/(std::max(5.f,releaseMs)*sampleRate));
            const float threshold=std::pow(10.f,(6.f-sensitivity)/20.f);
            for(int i=0;i<N;++i){int k=(pos+i)%N;a[i]={l[k]*window[i],0};b[i]={r[k]*window[i],0};}
            fft->perform(a.data(),false);fft->perform(b.data(),false);
            // Track spectral peaks with parabolic interpolation and persistent harmonic support.
            for(int k=0;k<=N/2;++k) magnitude[k]=std::sqrt(std::norm(a[k])+std::norm(b[k]));
            harmonic.fill(0.f); nextBin.fill(0.f); nextAge.fill(0.f);
            // Associate moving peaks across adjacent bins, with bounded search.
            for(int k=1;k<N/2;++k){
                const float m=magnitude[k];
                if(m<1e-5f || m<magnitude[k-1] || m<=magnitude[k+1]) continue;
                const float den=magnitude[k-1]-2*m+magnitude[k+1];
                const float bin=k+(std::abs(den)>1e-9f?std::clamp(.5f*(magnitude[k-1]-magnitude[k+1])/den,-.5f,.5f):0.f);
                float best=1.6f, age=0.f;
                for(int binIndex=std::max(1,k-2);binIndex<=std::min(N/2-1,k+2);++binIndex){
                    const float d=std::abs(trackedBin[binIndex]-bin);
                    if(trackedAge[binIndex]>0 && d<best){best=d;age=trackedAge[binIndex];}
                }
                nextBin[k]=bin; nextAge[k]=std::min(8.f,age+1.f);
            }
            trackedBin=nextBin; trackedAge=nextAge;
            // Support the entire harmonic family, not only its fundamental.
            for(int k=1;k<N/2;++k){
                if(trackedAge[k]<2.f) continue;
                const float bin=trackedBin[k], m=magnitude[k];
                std::array<int,16> family{}; family[0]=k; int count=1;
                for(int h=2;h<=16 && h*bin<N/2-2;++h){
                    const int center=int(std::round(h*bin)); int match=-1; float best=1.25f;
                    for(int binIndex=std::max(1,center-1);binIndex<=std::min(N/2-1,center+1);++binIndex){
                        const float d=std::abs(trackedBin[binIndex]-h*bin);
                        if(trackedAge[binIndex]>=2.f && magnitude[binIndex]>.015f*m && d<best){best=d;match=binIndex;}
                    }
                    if(match>=0) family[count++]=match;
                }
                if(count<2) continue;
                const float confidence=std::min(1.f,(count-1)*.25f)*std::min(1.f,trackedAge[k]/4.f);
                for(int i=0;i<count;++i) for(int binIndex=std::max(0,family[i]-1);binIndex<=std::min(N/2,family[i]+1);++binIndex)
                    harmonic[binIndex]=std::max(harmonic[binIndex],confidence);
            }
            for(int k=0;k<=N/2;++k){
                float m=std::sqrt(std::norm(a[k])+std::norm(b[k]));
                auto error=[](auto z,auto p1,auto p2){auto pred=p1*p1*std::conj(p2)/(std::norm(p2)+1e-12f);return std::abs(z-pred);};
                float e=error(a[k],prevA[k],olderA[k])+error(b[k],prevB[k],olderB[k]);
                float novelty=std::clamp((m-slow[k])/(m+1e-6f),0.f,1.f);
                float incoherence=std::clamp(e/(std::abs(a[k])+std::abs(b[k])+1e-6f),0.f,1.f);
                const float bin=float(k)*Short/N;
                const int lo=int(bin), hi=std::min(lo+1,Short/2);
                const float fast=shortNovelty[lo]+(bin-lo)*(shortNovelty[hi]-shortNovelty[lo]);
                float target=frames<2?0.f:1.f-std::clamp(std::max({novelty,incoherence*.8f*(1.f-.35f*harmonic[k]),fast*.65f})*threshold,0.f,1.f);
                mask[k]+=(target-mask[k])*(target<mask[k]?.8f:recovery);
                slow[k]+=(m-slow[k])*.2f;
                olderA[k]=prevA[k];olderB[k]=prevB[k];prevA[k]=a[k];prevB[k]=b[k];
                if(spectralCount>0) {
                    auto left=a[k],right=b[k];
                    const float hz=std::max(1.f,k*sampleRate/N);
                    for(int binIndex=0;binIndex<spectralCount;++binIndex) {
                        const auto& band=spectralBands[binIndex];
                        const float bandOffset=band.q*(hz/band.freq-band.freq/hz);
                        const float weight=1.f/(1.f+bandOffset*bandOffset);
                        if(weight<.001f) continue;
                        auto u=left,v=right;
                        if(band.channel==1||band.channel==2){u=(left+right)*.5f;v=(left-right)*.5f;}
                        const float level=20.f*std::log10(std::max(1e-9f,(band.channel==1||band.channel==3?std::abs(u):band.channel==2||band.channel==4?std::abs(v):std::max(std::abs(u),std::abs(v)))*4.f/N));
                        const float amount=std::min(std::abs(band.range),std::max(0.f,level-band.threshold)*(1.f-1.f/std::max(1.f,band.ratio)));
                        const float targetWeight=band.target==1?1.f-mask[k]:band.target==2?mask[k]:1.f;
                        const float g=std::pow(10.f,std::copysign(amount,band.range)*weight*targetWeight/20.f);
                        if(band.channel==0||band.channel==1||band.channel==3)u*=g;
                        if(band.channel==0||band.channel==2||band.channel==4)v*=g;
                        if(band.channel==1||band.channel==2){left=u+v;right=u-v;}else{left=u;right=v;}
                    }
                    ca[k]=left-a[k];cb[k]=right-b[k];
                    if(k>0&&k<N/2){ca[N-k]=std::conj(ca[k]);cb[N-k]=std::conj(cb[k]);}
                }
                a[k]*=mask[k];b[k]*=mask[k];if(k>0&&k<N/2){a[N-k]=std::conj(a[k]);b[N-k]=std::conj(b[k]);}
            }
            if(spectralCount>0){fft->perform(ca.data(),true);fft->perform(cb.data(),true);for(int i=0;i<N;++i){int k=(pos+i)%R;float w=window[i]/(2.f*N);correctionL[k]+=ca[i].real()*w;correctionR[k]+=cb[i].real()*w;}}
            fft->perform(a.data(),true);fft->perform(b.data(),true);
            for(int i=0;i<N;++i){int k=(pos+i)%R;float w=window[i]/(2.f*N);ol[k]+=a[i].real()*w;orr[k]+=b[i].real()*w;}
            if(frames<3)++frames;
        }
        return {dl-sl+cl,dr-sr+cr,sl,sr};
    }
};
}
