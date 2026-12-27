// =============================================================================
//  Open Grid - v61 Pro EQ: 8 band parametric / dynamic EQ with per-band Stereo / Mid / Side / Left / Right
//  processing, band listen (solo) and a pre / post spectrum analyser feed.
//
//  Band (8 params each, band b starts at b * kPerBand):
//    On, Type, Freq, Gain, Q, Channel, Dyn Range, Dyn Threshold
//  Globals after the bands: Listen (Off, 1..8), Analyzer (Off, Pre, Post, Pre + Post), Attack, Release, Output, Auto Gain
//
//  Filters: analog-mapped biquads (the cut types cascade two stages = 24 dB/oct), coefficients recomputed every 16 samples from
//  smoothed values, so sweeps and dynamic gain stay zipper-free.  Dynamic bands: a band-pass detector at the band's own
//  frequency on the band's own channel; above Dyn Threshold the gain moves toward Gain + Dyn Range (2:1 feel).
//  Plain C++ (no JUCE): the UI includes this header for bandResponseDb() so the drawn curve is the processed one.
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGAnalogFilters.h"
#include "SGProEQSeparator.h"
#include <cmath>
#include <atomic>
#include <algorithm>

namespace sg
{
namespace proeq
{
    enum Type { Bell, LowShelf, HighShelf, LowCut, HighCut, Notch, BandPass, Tilt, kNumTypes };
    enum Chan { Stereo, Mid, Side, Left, Right };
    enum { pOn, pType, pFreq, pGain, pQ, pChan, pDynRange, pDynThr, kPerBand };
    constexpr int kLegacyBands = 8, kBands = 30;
    enum { pListen = kLegacyBands * kPerBand, pAnalyzer, pAttack, pRelease, pOutput, pAutoGain,
           pTarget0,                                   // v62: 8 x "Bn Target" (All, Transient, Sustain) appended after the globals
           pTSSens = pTarget0 + kLegacyBands, pTSRelease, pDetector0, pRatio0 = pDetector0 + kLegacyBands, pSlope0 = pRatio0 + kLegacyBands, pDrive = pSlope0 + kLegacyBands, pExtra, pSpectral0 = pExtra + (kBands-kLegacyBands)*12, kNumParams = pSpectral0+kBands };
    constexpr int bandBase(int b) { return b < kLegacyBands ? b*kPerBand : pExtra+(b-kLegacyBands)*12; }
    constexpr int targetParam(int b) { return b < kLegacyBands ? pTarget0+b : bandBase(b)+8; }
    constexpr int detectorParam(int b) { return b < kLegacyBands ? pDetector0+b : bandBase(b)+9; }
    constexpr int ratioParam(int b) { return b < kLegacyBands ? pRatio0+b : bandBase(b)+10; }
    constexpr int slopeParam(int b) { return b < kLegacyBands ? pSlope0+b : bandBase(b)+11; }
    constexpr int spectralParam(int b){return pSpectral0+b;}
    enum Target { TargetAll, TargetTransient, TargetSustain };

    struct Coef { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

    // Causal analog pole/zero mapping. No RBJ fallback. Finite-order approximation,
    // not an exact reproduction of the continuous-time response at Nyquist.
    inline int design (int type, double f, double gainDb, double q, double sr, Coef* st, int cutStages = 2)
    {
        using C = std::complex<double>;
        constexpr double pi = 3.14159265358979323846;
        sr=std::max(8000.,sr); f=std::clamp(f,10.,sr*.49); q=std::clamp(q,.05,100.);
        const double w=2*pi*f/sr, A=std::pow(10.,std::clamp(gainDb,-60.,60.)/40.);
        const bool cut=type==LowCut || type==HighCut;
        const int n=cut?std::clamp(cutStages,1,8):1;
        auto roots=[w](double d,double k){const C r=std::sqrt(C(d*d*.25-k,0)); return std::array<C,2>{std::exp(w*(-d*.5+r)),std::exp(w*(-d*.5-r))};};
        for(int i=0;i<n;++i){
            double d=1/q,k=1, zd=d,zk=1, target=1;
            C ref(1); std::array<C,2> zeros{};
            if(cut){ const double sq=1/(2*std::cos(pi*(2*i+1)/(4*n))); d=1/(sq*(i==n-1?std::clamp(q/.7071,.5,4.):1.)); }
            switch(type){
                case Bell: d=1/(q*A); zd=A/q; zeros=roots(zd,1); break;
                case LowShelf: k=1/A; d=std::sqrt(k)/q; zk=A; zd=std::sqrt(zk)/q; zeros=roots(zd,zk); target=A*A; break;
                case HighShelf: case Tilt: { const double qs=type==Tilt?.5:q; k=A; d=std::sqrt(k)/qs; zk=1/A; zd=std::sqrt(zk)/qs; zeros=roots(zd,zk); target=type==Tilt?1/A:1.; break; }
                case LowCut: zeros={C(1),C(1)}; ref=C(-1); target=1/std::abs(C(1-std::pow(w/pi,2),-d*w/pi)); break;
                case HighCut: zeros={C(-1),C(-1)}; break;
                case Notch: zeros={std::exp(C(0,w)),std::exp(C(0,-w))}; break;
                case BandPass: zeros={C(1),C(-1)}; ref=std::exp(C(0,-w)); break;
                default: st[i]=Coef{}; continue;
            }
            if(!cut && (type==Bell || type==LowShelf || type==HighShelf || type==Tilt) && std::abs(gainDb)<1e-10){st[i]=Coef{};continue;}
            const auto poles=roots(d,k); Coef c;
            c.a1=-(poles[0]+poles[1]).real(); c.a2=(poles[0]*poles[1]).real();
            c.b0=1; c.b1=-(zeros[0]+zeros[1]).real(); c.b2=(zeros[0]*zeros[1]).real();
            const double scale=target*std::abs(1.+c.a1*ref+c.a2*ref*ref)/std::max(1e-30,std::abs(1.+c.b1*ref+c.b2*ref*ref));
            c.b0*=scale;c.b1*=scale;c.b2*=scale;st[i]=c;
        }
        return n;
    }

    inline double magDb (const Coef* st, int n, double f, double sr)
    {
        const double w = 2.0 * 3.14159265358979 * f / sr;
        double m = 1.0;
        for (int s = 0; s < n; ++s)
        {
            const auto& c = st[s];
            const double cr = std::cos (w), ci = -std::sin (w), c2r = std::cos (2 * w), c2i = -std::sin (2 * w);
            const double nr = c.b0 + c.b1 * cr + c.b2 * c2r, ni = c.b1 * ci + c.b2 * c2i;
            const double dr = 1 + c.a1 * cr + c.a2 * c2r, di = c.a1 * ci + c.a2 * c2i;
            m *= std::sqrt ((nr * nr + ni * ni) / std::max (1e-30, dr * dr + di * di));
        }
        return 20.0 * std::log10 (std::max (1e-9, m));
    }

    inline double bandResponseDb (int type, double f0, double gainDb, double q, double f, double sr)
    {
        Coef st[2]; const int n = design (type, f0, gainDb, q, sr, st);
        return magDb (st, n, f, sr);
    }

    // Shared causal spectral onset evidence. No audio delay or inverse FFT.
    // This is a detector, not a spectral source separator.
    struct SpectralEvidence
    {
        static constexpr int N=512, H=256;
        std::array<float,N> l{}, r{}, window{};
        std::array<std::complex<float>,N> a{}, b{};
        std::array<float,N/2+1> previous{}, flux{};
        int write=0, count=0;
        const FFT* fft=nullptr;
        void prepare() { fft=&FFT::get(N); for(int i=0;i<N;++i) window[i]=0.5f-0.5f*std::cos(kTwoPi*i/N); }
        void push(float x,float y) noexcept {
            l[write]=x; r[write]=y; write=(write+1)%N;
            if(++count<H) return; count=0;
            for(int i=0;i<N;++i) { int j=(write+i)%N; a[i]={l[j]*window[i],0}; b[i]={r[j]*window[i],0}; }
            fft->perform(a.data(),false); fft->perform(b.data(),false);
            for(int k=0;k<=N/2;++k) { float m=std::sqrt(std::norm(a[k])+std::norm(b[k]));
                float rise=std::max(0.f,m-previous[k])/(m+0.001f);
                flux[k]=std::max(rise,flux[k]*0.65f); previous[k]=m; }
        }
        float at(float hz,float q,float sr) const noexcept {
            float k=hz*N/sr, width=std::max(1.f,k/std::max(0.5f,q)*0.5f);
            int lo=std::clamp(int(k-width),1,N/2), hi=std::clamp(int(k+width),lo,N/2);
            float sum=0, weight=0; for(int i=lo;i<=hi;++i) { sum+=flux[i]*previous[i]; weight+=previous[i]; }
            return sum/(weight+0.001f);
        }
    };

    struct BQ
    {
        double z1 = 0, z2 = 0;
        inline double run (const Coef& c, double x) noexcept
        {
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
        void reset() { z1 = z2 = 0; }
    };
}

struct ProEQNode : Node
{
    using Node::Node;
    static constexpr int kB = proeq::kBands, kSub = 16;
    struct Band
    {
        proeq::Coef st[8];
        int nSt = 1;
        proeq::BQ f[2][8], sustainF[2][8];          // [channel lane][stage]
        proeq::BQ det, detR, scDet, scDetR;              // detector band-pass
        proeq::Coef detC;
        float fS = 1000, gS = 0, qS = 1, env = 0, dyn = 0, onS = 0;
        proeq::BQ tdet; proeq::Coef tdetC;          // v62 transient / sustain detector (band-limited around the band)
        double tFast = 0, tSlow = 0; float tw = 0, wS = 1;
        int lastType = -1, lastChan = -1, lastSlope = -1;
    };
    struct VoiceState { va::DriveStage drive; proeq::HarmonicSeparator separator; bool separated=false; Band bands[kB]; proeq::BQ lis[2][2]; float outS = 1.0f, listenMix = 0.0f; int lastListen = 0; };
    std::vector<VoiceState> voices;
    FloatRing pre { 1 << 14 }, post { 1 << 14 }, sidechain { 1 << 14 };
    std::array<float, proeq::kNumParams> comparison[2] {};
    bool comparisonReady[2] {};
    int comparisonActive = 0;
    std::atomic<float> dynGainDb[kB] {};
    std::atomic<float> bandLevel[kB] {};
    std::atomic<float> bandTransient[kB] {};          // v62: live transient weight 0..1 per band (UI)

    void prepare (float s) override
    {
        Node::prepare (s);
        voices.assign (kMaxVoices, VoiceState {});
        for(auto& v:voices) v.separator.prepare();
    }
    float latencySamples() const override { for(int b=0;b<kB;++b) if(bandParam(b,proeq::pOn)>.5f && (pi(proeq::targetParam(b))!=proeq::TargetAll || pi(proeq::spectralParam(b))!=0)) return proeq::HarmonicSeparator::N; return 0; }
    const FloatRing* displayRing() const override { return &post; }
    const FloatRing* displayRingN (int i) const override { return i == 0 ? &post : i == 1 ? &pre : i == 2 ? &sidechain : nullptr; }
    float bandParam (int b, int k) const { return p (proeq::bandBase(b) + k); }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        using namespace proeq;
        auto& state = voices[(size_t)c.voice];
        auto& bands = state.bands; auto& lis = state.lis; auto& outS = state.outS;
        const float fsr = c.sr;
        const va::DriveSet drive (p (pDrive), fsr);           // oversampled: no aliasing
        const float att = std::exp (-1.0f / (std::max (0.1f, p (pAttack)) * 0.001f * fsr));
        const float rel = std::exp (-1.0f / (std::max (1.0f, p (pRelease)) * 0.001f * fsr));
              // ~12 ms parameter glide
        const int listen = pi (pListen);
        const int ana = pi (pAnalyzer);
        float outT = dbToGain (p (pOutput));
        if (pi (pAutoGain) == 1)
        {   // auto gain: compensate the average static boost / cut of the active bell / shelf bands (rough loudness match)
            double sum = 0;
            for (int b = 0; b < kB; ++b)
                if (bandParam (b, pOn) > 0.5f)
                {
                    const int t = (int) bandParam (b, pType);
                    if (t == Bell) sum += bandParam (b, pGain) * std::min (1.0f, 0.35f / std::max (0.1f, bandParam (b, pQ)));
                    else if (t == LowShelf || t == HighShelf) sum += bandParam (b, pGain) * 0.4;
                }
            outT *= dbToGain ((float) -std::clamp (sum, -12.0, 12.0));
        }
        float buf[2][kMaxBlock];
        float monoPre[kMaxBlock], monoPost[kMaxBlock];
        for (int i = 0; i < c.n; ++i)
        {
            const va::D2 driven = drive.tick (state.drive, va::D2 (in[0][i], in[1][i]));
            buf[0][i] = (float) driven.l(); buf[1][i] = (float) driven.r();
            monoPre[i] = 0.5f * (in[0][i] + in[1][i]);
        }
        bool spectralActive=false;
        for(int b=0;b<kB;++b) if(bandParam(b,pOn)>0.5f && (pi(targetParam(b))!=TargetAll || pi(spectralParam(b))!=0)) { spectralActive=true; break; }
        float sustain[2][kMaxBlock]{};
        if(state.separated!=spectralActive) {
            state.separator.prepare(); state.separated=spectralActive;
            for(auto& band:bands) { for(auto& lane:band.f) for(auto& f:lane) f.reset(); for(auto& lane:band.sustainF) for(auto& f:lane) f.reset(); }
        }
        state.separator.spectralCount=0;
        for(int b=0;b<kB;++b) if(bandParam(b,pOn)>.5f && pi(spectralParam(b))!=0) {
            auto& sb=state.separator.spectralBands[state.separator.spectralCount++];
            sb={bandParam(b,pFreq),bandParam(b,pQ),bandParam(b,pDynRange),bandParam(b,pDynThr),p(ratioParam(b)),pi(bandBase(b)+pChan),pi(targetParam(b))};
        }
        if(spectralActive) for(int i=0;i<c.n;++i) {
            auto v=state.separator.push(buf[0][i],buf[1][i],p(pTSSens),p(pTSRelease),fsr);
            buf[0][i]=v.transientL; buf[1][i]=v.transientR;
            sustain[0][i]=v.sustainL; sustain[1][i]=v.sustainR;
        }
        for (int b = 0; b < kB; ++b)
        {
            auto& B = bands[b];
            const bool on = bandParam (b, pOn) > 0.5f;
            if (! on && B.onS <= 1e-4f) { if (B.lastType >= 0) B = Band {}; if (c.voice == 0) { dynGainDb[b].store(0, std::memory_order_relaxed); bandTransient[b].store(-1, std::memory_order_relaxed); bandLevel[b].store(-180, std::memory_order_relaxed); } continue; }
            const int type = std::clamp ((int) bandParam (b, pType), 0, (int) kNumTypes - 1);
            const int chan = std::clamp ((int) bandParam (b, pChan), 0, 4);
            const int slope = pi(slopeParam(b));
            if (type != B.lastType || chan != B.lastChan || slope != B.lastSlope)
            {
                for (auto& a : B.f) for (auto& q : a) q.reset();
                for (auto& a : B.sustainF) for (auto& q : a) q.reset();
                if (B.lastType < 0) { B.fS = bandParam (b, pFreq); B.gS = bandParam (b, pGain); B.qS = bandParam (b, pQ); }
                B.lastType = type; B.lastChan = chan; B.lastSlope = slope;
            }
            const float fT = bandParam (b, pFreq), gT = bandParam (b, pGain), qT = bandParam (b, pQ);
            const float range = bandParam (b, pDynRange), thr = bandParam (b, pDynThr);
            const bool dynamic = pi(spectralParam(b))==0 && std::abs (range) > 0.05f && (type == Bell || type == LowShelf || type == HighShelf || type == Tilt);
            const int target = spectralActive ? std::clamp (pi (targetParam(b)), 0, 2) : TargetAll;
            for (int i0 = 0; i0 < c.n; i0 += kSub)
            {
                const int n = std::min (kSub, c.n - i0);
                const float sm = 1.0f - std::exp (-float(n) / (0.012f * fsr));
                B.fS += (fT - B.fS) * sm; B.gS += (gT - B.gS) * sm; B.qS += (qT - B.qS) * sm;
                B.onS += ((on ? 1.0f : 0.0f) - B.onS) * sm;
                if (dynamic)
                {   // detector on the band's own channel, band-pass at the band frequency
                    proeq::design (BandPass, B.fS, 0, std::max (0.3f, B.qS), fsr, &B.detC);
                    for (int i = i0; i < i0 + n; ++i)
                    {
                        const float l = (target==TargetSustain?0:buf[0][i])+(target==TargetTransient?0:sustain[0][i]), r = (target==TargetSustain?0:buf[1][i])+(target==TargetTransient?0:sustain[1][i]);
                        const int source = pi(detectorParam(b));
                        const bool connected = (connectedIns.load(std::memory_order_relaxed) & 2u) != 0;
                        const auto detect = [&](float left, float right, proeq::BQ& f, proeq::BQ& fr) {
                            if (chan == Stereo) return std::max(std::abs(f.run(B.detC,left)), std::abs(fr.run(B.detC,right)));
                            const float v = chan == Side ? .5f*(left-right) : chan == Left ? left : chan == Right ? right : .5f*(left+right);
                            return std::abs(f.run(B.detC,v));
                        };
                        const float internal = static_cast<float>(detect(l,r,B.det,B.detR));
                        const float external = connected && source != 0 ? static_cast<float>(detect(in[2][i],in[3][i],B.scDet,B.scDetR)) : internal;
                        const float d = source == 1 ? external : source == 2 ? std::max(internal,external) : internal;
                        B.env = d > B.env ? d + (B.env - d) * att : d + (B.env - d) * rel;
                    }
                    const float over = std::max (0.0f, gainToDb (B.env + 1e-9f) - thr);
                    const float amount = over * (1.0f - 1.0f / std::max (1.0f, p (ratioParam(b))));
                    B.dyn = range > 0 ? std::min (range, amount) : std::max (range, -amount);
                }
                else B.dyn = 0;
                const float g = (B.gS + B.dyn) * (type == LowCut || type == HighCut || type == Notch || type == BandPass ? 1.0f : B.onS);
                B.nSt = proeq::design (type, B.fS, g, B.qS, fsr, B.st, 1 + std::clamp(pi(slopeParam(b)),0,7));
                const float wet = (type == LowCut || type == HighCut || type == Notch || type == BandPass) ? B.onS : 1.0f;
                for (int i = i0; i < i0 + n; ++i)
                {
                    auto apply = [&](float& l,float& r,proeq::BQ (&filters)[2][8]) {
                        float a=l, bb=r;
                        if(chan==Mid || chan==Side) { a=.5f*(l+r); bb=.5f*(l-r); }
                        auto run=[&](int lane,float x) { double y=x; for(int j=0;j<B.nSt;++j) y=filters[lane][j].run(B.st[j],y); return float(x+(y-x)*wet); };
                        if(chan==Stereo || chan==Mid || chan==Left) a=run(0,a);
                        if(chan==Stereo || chan==Side || chan==Right) bb=run(1,bb);
                        if(chan==Mid || chan==Side) { l=a+bb; r=a-bb; } else { l=a; r=bb; }
                    };
                    if(target!=TargetSustain) apply(buf[0][i],buf[1][i],B.f);
                    if(spectralActive && target!=TargetTransient) apply(sustain[0][i],sustain[1][i],B.sustainF);
                    if(spectralActive) {
                        const float t=std::abs(buf[0][i])+std::abs(buf[1][i]);
                        const float h=std::abs(sustain[0][i])+std::abs(sustain[1][i]);
                        B.tw+=(t/(t+h+1e-9f)-B.tw)*.01f;
                    }
                }
            }
            if (c.voice == 0) { dynGainDb[b].store (B.dyn, std::memory_order_relaxed);
            bandTransient[b].store (target == TargetAll ? -1.0f : B.tw, std::memory_order_relaxed);
            bandLevel[b].store (gainToDb (B.env + 1e-9f), std::memory_order_relaxed); }
        }
        if(spectralActive) for(int i=0;i<c.n;++i) { buf[0][i]+=sustain[0][i]; buf[1][i]+=sustain[1][i]; }
        // band listen: band-pass of the processed signal around the soloed band (its own channel)
        const int requestedListen = listen > 0 && listen <= kB && bandParam(listen-1,pOn) > .5f ? listen : 0;
        if (requestedListen && requestedListen != state.lastListen) { state.lastListen=requestedListen; lis[0][0].reset(); lis[1][0].reset(); state.listenMix=0; }
        if (state.lastListen > 0)
        {
            const int index=state.lastListen-1; auto& B=bands[index];
            proeq::Coef cbp; proeq::design(proeq::BandPass,B.fS,0,std::max(.1f,B.qS),fsr,&cbp);
            const int chan=std::clamp((int)bandParam(index,pChan),0,4);
            const float smooth=1.f-std::exp(-1.f/(.005f*fsr));
            for(int i=0;i<c.n;++i) {
                const float dryL=buf[0][i],dryR=buf[1][i]; float l=dryL,r=dryR;
                if(chan==Mid) { l=r=static_cast<float>(lis[0][0].run(cbp,.5f*(l+r))); }
                else if(chan==Side) { l=static_cast<float>(lis[1][0].run(cbp,.5f*(l-r))); r=-l; }
                else { l=static_cast<float>(lis[0][0].run(cbp,l)); r=static_cast<float>(lis[1][0].run(cbp,r)); if(chan==Left) r=0; if(chan==Right) l=0; }
                state.listenMix += ((requestedListen ? 1.f:0.f)-state.listenMix)*smooth;
                buf[0][i]=dryL+(l-dryL)*state.listenMix; buf[1][i]=dryR+(r-dryR)*state.listenMix;
            }
            if(!requestedListen && state.listenMix<1e-5f) { state.lastListen=0; state.listenMix=0; }
        }
        const float osm = 1.0f - std::exp (-1.0f / (0.01f * fsr));
        for (int i = 0; i < c.n; ++i)
        {
            outS += (outT - outS) * osm;
            out[0][i] = buf[0][i] * outS; out[1][i] = buf[1][i] * outS;
            monoPost[i] = 0.5f * (out[0][i] + out[1][i]);
        }
        if (ana != 0 && c.voice == 0)
        {
            pre.write (monoPre, c.n);
            post.write (monoPost, c.n);
            const bool sc = (connectedIns.load(std::memory_order_relaxed) & 2u) != 0;
            for(int i=0;i<c.n;++i) monoPre[i]=sc ? .5f*(in[2][i]+in[3][i]) : 0.f;
            sidechain.write(monoPre,c.n);
        }
    }
};
} // namespace sg
