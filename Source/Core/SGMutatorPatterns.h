#pragma once
#include "SGSequencer.h"
#include <random>

namespace sg::mutator {
inline constexpr int patternAlgorithms=10;
inline const char* patternAlgorithmName(int algorithm) noexcept
{
    static constexpr const char* names[]={"Automatic","Euclidean","Markov Melody","Harmonic Arp",
        "Generative Melody","Polyrhythmic","Motif Evolution","Bassline","Chord Progression","Rhythmic Mutation","Genre Adaptive"};
    return names[std::clamp(algorithm,0,patternAlgorithms)];
}
inline int choosePatternAlgorithm(int requested,std::mt19937& rng) noexcept
{ return requested>=1&&requested<=patternAlgorithms?requested:1+int(rng()%patternAlgorithms); }

// Pitch values are relative to MIDI 60: Hold Keys transposes the pattern,
// while Harmonic Arp uses held-key degrees in the native Arpeggiate engine.
inline SeqPattern makePattern(int algorithm,int complexity,std::mt19937& rng)
{
    algorithm=std::clamp(algorithm,1,patternAlgorithms);
    complexity=std::clamp(complexity,0,2);
    SeqPattern p; const int steps=complexity==2?32:16; p.lengthBeats=steps*.25f;
    const int scale[]={0,2,3,5,7,8,10,12};
    const int progression[]={0,5,3,10};
    const int thirds[]={3,3,4,4};
    const int chordTones[]={0,3,7,12};
    auto add=[&](int step,int semitone,float length=.19f,float velocity=.75f,int ratchet=1){
        if(step<0||step>=steps)return;
        SeqNote n;
        n.start=step*.25f; n.len=std::min(length,p.lengthBeats-n.start);
        n.pitch=std::clamp(60+semitone,0,127);
        n.vel=std::clamp(velocity,.15f,1.f); n.ratchet=std::clamp(ratchet,1,4);
        p.notes.push_back(n);
    };
    auto accent=[&](int i){return (i%4==0?.86f:.65f)+float(rng()%11)*.01f;};
    int degree=0; const int pulses=5+complexity;
    std::array<int,4> motif{0,2,4,2};
    const int style=int(rng()%3);
    for(int i=0;i<steps;++i)
    {
        const int beat=i/4, local=i%16;
        switch(algorithm)
        {
            case 1: // bucket-distributed Euclidean pulses
                if((local*pulses)%16<pulses) add(i,chordTones[(i/2)%4],.17f,accent(i));
                break;
            case 2: // weighted Markov transitions favour neighbouring notes and resolution
            {
                static constexpr int transitions[8]={-2,-1,-1,0,1,1,2,3};
                if(i==0||i%8==0) degree=0;
                else degree=std::clamp(degree+transitions[rng()%8],0,7);
                if(i%4==0||rng()%4!=0) add(i,scale[degree],.20f,accent(i));
                break;
            }
            case 3: // ascending/descending held-key degrees with octave expansion
            {
                static constexpr int degrees[]={0,1,2,1,0,1,2,1};
                add(i,degrees[i%8],.18f,accent(i));
                break;
            }
            case 4: // chord-aware melody, strong beats on triads, weak beats passing notes
            {
                const int chordIndex=(beat/4)%4, root=progression[chordIndex];
                const int tones[]={root,root+thirds[chordIndex],root+7};
                if(i%2==0||rng()%3==0)
                    add(i,i%4==0?tones[rng()%3]:scale[rng()%8],i%4==0?.22f:.15f,accent(i));
                break;
            }
            case 5: // overlapping 3-step and 5-step cycles
                if(i%3==0) add(i,0,.19f,accent(i));
                if(i%5==0) add(i,7+(i/5%2)*5,.16f,.56f);
                break;
            case 6: // restate a motif, transform every second phrase
            {
                const int phrase=i/4;
                if(i%4==0&&phrase%2==1) motif[1+int(rng()%3)]=int(rng()%7);
                if(i%4!=3||phrase%2==0) add(i,scale[motif[i%4]],.19f,accent(i));
                break;
            }
            case 7: // syncopated bassline with octaves
                if(local%4==0||local%4==2||local==7||local==15) add(i,(local%4==2?0:-12)+(local>=8&&local<12?5:0),.18f,accent(i),complexity==2&&local==15?2:1);
                break;
            case 8: // minor i-III-VI-VII, one triad on each beat group
                if(i%4==0)
                {
                    static constexpr int roots[]={0,3,8,10};
                    static constexpr int chordThirds[]={3,4,4,4};
                    const int j=beat%4;
                    add(i,roots[j],.78f,.72f); add(i,roots[j]+chordThirds[j],.78f,.62f); add(i,roots[j]+7,.78f,.59f);
                }
                break;
            case 9: // mutate rhythmic placements and ratchets of a repeated seed motif
                if(i%2==0) add(i==0?0:std::min(steps-1,i+int(rng()%2)),chordTones[(i/2)%4],.16f+.02f*(rng()%3),accent(i),rng()%5==0?2:1);
                break;
            case 10: // genre-adaptive trance, house or DnB-inspired rhythm masks
                if(style==0 || (style==1?(i%4==0||i%4==2):(local==0||local==3||local==6||local==10||local==13)))
                    add(i,chordTones[(i+beat)%4]+(style==2?-12:0),style==0?.19f:.15f,accent(i),complexity==2&&i%8==7?2:1);
                break;
        }
    }
    p.sortNotes(); return p;
}

inline SeqPattern varyPattern(const SeqPattern& source,bool preservePitch,float strength,std::mt19937& rng)
{
    SeqPattern p=source;
    if(!std::isfinite(p.lengthBeats)||p.lengthBeats<.25f||p.lengthBeats>128||p.notes.empty()||p.notes.size()>1024)
        return makePattern(choosePatternAlgorithm(0,rng),1,rng);
    for(const auto& n:p.notes)
        if(!std::isfinite(n.start)||!std::isfinite(n.len)||!std::isfinite(n.vel)||n.start<0||n.start>=p.lengthBeats||n.len<=0||n.pitch<0||n.pitch>127)
            return makePattern(choosePatternAlgorithm(0,rng),1,rng);
    strength=clampf(strength,0,1);
    for(auto& n:p.notes)
    {
        if(float(rng()%1000)/1000.f>=strength) continue;
        n.vel=clampf(n.vel+float(int(rng()%21)-10)*.01f,.15f,1.f);
        n.len=clampf(n.len*(.85f+.3f*float(rng()%101)/100.f),.01f,std::max(.01f,p.lengthBeats-n.start));
        if(!preservePitch&&rng()%4==0)n.pitch=std::clamp(n.pitch+(rng()%2?12:-12),0,127);
        if(rng()%5==0)n.ratchet=std::clamp(n.ratchet+(rng()%2?1:-1),1,4);
    }
    p.sortNotes(); return p;
}
}
