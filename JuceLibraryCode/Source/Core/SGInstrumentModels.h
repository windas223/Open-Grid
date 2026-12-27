#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace sg::instrument {
inline constexpr double pi = 3.14159265358979323846;
inline constexpr int maxModes = 24;
inline double bounded(double x, double lo, double hi, double fallback = 0) noexcept
{ return std::clamp(std::isfinite(x) ? x : fallback, lo, hi); }
inline double partialGain(double hz, double sr) noexcept
{
    // Raised cosine transition leaves headroom for envelope and modulation sidebands.
    const double t = bounded((.48*sr-hz)/(.08*sr),0,1);
    return t*t*(3-2*t);
}
inline double approach(double current,double target,double seconds,double sr) noexcept
{ return current + (target-current)*std::min(1.0,1.0/(seconds*sr)); }
inline double turn(double phase) noexcept { return phase-std::floor(phase); }

struct BrassProfile { double formant, width, tilt, attack, release, duty; };
inline constexpr std::array<BrassProfile,7> brassProfiles{{
    {1800,950,8,.014,.080,.16},   // Trumpet
    {1050,750,6,.024,.100,.22},   // Trombone
    {720,540,4,.034,.120,.25},    // Horn
    {440,410,3,.044,.140,.30},    // Tuba
    {1450,1200,7,.025,.115,.20},  // Ensemble
    {2100,1400,12,.008,.075,.12}, // Synth brass
    {1650,1050,8,.018,.095,.18}   // Hybrid brass: dual bore resonance
}};
inline constexpr std::array<const char*,brassProfiles.size()> brassNames{
    "Trumpet","Trombone","French Horn","Tuba","Brass Ensemble","Synth Brass","Hybrid Brass"
};

// Lip-inspired periodic flow and bore radiation, represented by a band-limited
// analytic Fourier series. No nonlinear feedback loop or discontinuous sampled pulse.
struct BrassVoice {
    double phase=0, envelope=0, pressure=0, brightness=0, body=0, last=0;
    double tick(double hz,double sr,bool gate,double velocity,double drive,double bright,double resonance,int profile,int modes) noexcept
    {
        sr=bounded(sr,8000,768000,48000); hz=bounded(hz,1,.46*sr,440);
        const auto& p=brassProfiles[(std::size_t)std::clamp(profile,0,int(brassProfiles.size())-1)];
        velocity=bounded(velocity,0,1,.8); drive=bounded(drive,0,1,.5);
        pressure=approach(pressure,drive,.005,sr);
        brightness=approach(brightness,bounded(bright,0,1,.5),.008,sr);
        body=approach(body,bounded(resonance,0,1,.5),.012,sr);
        envelope=approach(envelope,gate?velocity*(.3+.7*pressure):0,gate?p.attack:p.release*.24,sr);
        phase=turn(phase+hz/sr);
        const double theta=2*pi*phase, aperture=pi*bounded(p.duty+.14*(1-pressure),.08,.46);
        const double ct=std::cos(theta), st=std::sin(theta), ca=std::cos(aperture), sa=std::sin(aperture);
        double sn=st, cn=ct, an=sa, ac=ca, sum=0, norm=0;
        const double tilt=p.tilt*(.28+1.15*brightness+.7*pressure);
        const int n=std::clamp(modes,4,maxModes);
        for(int k=1;k<=n;++k)
        {
            const double f=hz*k, aa=partialGain(f,sr);
            if(aa<=0) break;
            const double shape=k/tilt, distance=(f-p.formant)/p.width;
            double radiation=.45+1.3*body/(1+distance*distance);
            if(profile==6) { const double second=(f-720)/560; radiation+=.65*body/(1+second*second); }
            const double weight=an/k/(1+shape*shape)*radiation*aa;
            sum+=weight*sn; norm+=std::abs(weight);
            const double ns=sn*ct+cn*st, nc=cn*ct-sn*st;
            const double na=an*ca+ac*sa, nac=ac*ca-an*sa;
            sn=ns; cn=nc; an=na; ac=nac;
        }
        last=.9*envelope*sum/std::max(.35,norm);
        return last;
    }
};

struct AcousticProfile { double stiffness, decay, damping, strikePos, attack, formant, width; bool sustained; };
inline constexpr std::array<AcousticProfile,9> acousticProfiles{{
    {.0007,1.00,.30,.15,.003,1700,1250,false}, // Piano
    {.00003,.70,.19,.22,.004,850,650,false},   // Guitar
    {.00002,1.35,.15,.32,.003,1200,900,false}, // Harp
    {.00000,.85,.11,.11,.045,1050,780,true},  // Bowed strings
    {.01200,.38,.35,.40,.003,2200,1400,false}, // Mallet
    {.00000,.48,.11,.24,.028,850,780,true},   // Woodwind
    {.00350,.32,.36,.48,.002,1500,1200,false},// Percussion
    {.00001,.58,.24,.29,.006,620,470,false}, // Classical guitar
    {.00009,1.10,.14,.18,.004,1400,850,false} // Plucked strings
}};
inline constexpr std::array<const char*,acousticProfiles.size()> acousticNames{
    "Piano","Acoustic Guitar","Harp","Bowed Strings","Mallets","Woodwind","Acoustic Percussion","Classical Guitar","Plucked Strings"
};

// Damped modal bank with stiffness-dependent partial frequencies, strike
// position coupling, body resonances, and sustained excitation for bowed/wind models.
struct AcousticVoice {
    std::array<double,maxModes> phase{}, energy{};
    double attack=0, brightness=0, body=0, last=0, old=0, cross=0;
    bool previousGate=false;
    void retrigger() noexcept { previousGate=false; }
    double tick(double hz,double sr,bool gate,double velocity,double strike,double bright,double resonance,double decay,int profile,int modes) noexcept
    {
        sr=bounded(sr,8000,768000,48000); hz=bounded(hz,1,.46*sr,440);
        const auto& p=acousticProfiles[(std::size_t)std::clamp(profile,0,int(acousticProfiles.size())-1)];
        velocity=bounded(velocity,0,1,.8); strike=bounded(strike,0,1,.5);
        decay=bounded(decay,.08,8,1);
        brightness=approach(brightness,bounded(bright,0,1,.5),.008,sr);
        body=approach(body,bounded(resonance,0,1,.5),.012,sr);
        if(gate&&!previousGate)
        {
            old=last; cross=1; attack=0;
            phase.fill(0); energy.fill(velocity*(.25+.75*strike));
        }
        previousGate=gate;
        attack=approach(attack,gate?1:0,gate?p.attack:.06,sr);
        const int n=std::clamp(modes,4,maxModes);
        double sum=0,norm=0;
        for(int j=0;j<maxModes;++j)
        {
            const double k=j+1, ratio=k*std::sqrt((1+p.stiffness*k*k)/(1+p.stiffness));
            const double f=hz*ratio, aa=partialGain(f,sr);
            const double loss=6.9*(1+p.damping*j)/(decay*p.decay*sr);
            if(p.sustained&&gate)
                energy[j]=approach(energy[j],velocity*(.25+.75*strike),.025+.002*j,sr);
            else energy[j]*=std::max(0.0,1-loss*(gate?1:2.5));
            if(energy[j]<1.e-12) energy[j]=0;
            if(j>=n||aa<=0) continue;
            phase[j]=turn(phase[j]+f/sr);
            const double d=(f-p.formant)/p.width;
            const double contact=std::sin(pi*k*p.strikePos);
            const double tilt=1+j*(.08+.48*(1-brightness));
            double weight=contact/(std::sqrt(k)*tilt)*(.45+1.4*body/(1+d*d))*aa;
            if(profile==5 && (j&1)) weight*=.28; // closed-bore odd-mode emphasis
            sum+=energy[j]*weight*std::sin(2*pi*phase[j]); norm+=std::abs(weight);
        }
        const double value=.95*attack*sum/std::max(.30,norm);
        cross=std::max(0.0,cross-1/(.003*sr));
        last=value*(1-cross)+old*cross;
        return last;
    }
};
}
