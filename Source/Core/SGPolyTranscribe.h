// =============================================================================
//  Open Grid - polyphonic note detection (audio -> MIDI notes), pure DSP, no model files.
//
//  Pipeline (after the current AMT literature, adapted to run instantly on a CPU):
//   1. multi-resolution log-frequency spectrogram, 3 bins per semitone (27.5 Hz - 4.4 kHz): a long STFT window for
//      the bass, a short one for the treble, blended per bin (CQT-like resolution without a CQT), 10 ms hop
//   2. global tuning estimate (concert-pitch deviation in cents, from interpolated spectral peaks)
//   3. spectral whitening (divide by the smoothed spectral envelope) so timbre does not bias pitch salience
//   4. harmonic-sum pitch salience with Klapuri's harmonic weights (the classic counterpart of the Harmonic-CQT /
//      harmonic stacking front-end used by Basic Pitch) and ITERATIVE ESTIMATION AND CANCELLATION per frame: the
//      strongest pitch is taken, its harmonics are removed with a spectral-smoothness estimate, repeat - so octave
//      and fifth "ghost" pitches of a played note do not become notes
//   5. per-pitch onset strength (harmonic-energy flux) for re-articulated / repeated notes
//   6. note tracking: gap filling, minimum length, onset splitting, velocity from the attack energy
//  Output: note events (pitch, start, end, velocity) and a Standard MIDI File writer.
// =============================================================================
#pragma once
#include "SGCore.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace sg::transcribe
{
struct Note { int pitch = 60; double start = 0, end = 0; int velocity = 100; float confidence = 0; };

struct Settings
{
    int   lowNote = 21, highNote = 108;      // A0 .. C8
    int   maxPolyphony = 8;
    float sensitivity = 0.5f;                // 0 = only clear notes, 1 = everything plausible
    float minNoteMs = 50.0f;
    float onsetSplit = 0.5f;                 // 0 = never split a held pitch, 1 = split on small re-attacks
    bool  estimateTuning = true;
};

struct Result
{
    std::vector<Note> notes;
    float tuningCents = 0;                   // detected deviation from A = 440 Hz
    double hopSeconds = 0.01;
    int frames = 0;
};

namespace detail
{
constexpr int kBinsPerSemi = 3;
constexpr int kLowMidi = 21, kHighMidi = 132;            // spectrum range (harmonics of the top note need room)
constexpr int kBins = (kHighMidi - kLowMidi) * kBinsPerSemi;
inline double midiToHz (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); }

// magnitude spectrum of one frame (Hann), length N, centred at sample c
inline void stftFrame (const std::vector<float>& x, long c, int N, std::vector<std::complex<float>>& buf, std::vector<float>& mag, const FFT& plan)
{
    buf.assign ((size_t) N, {});
    const long s0 = c - N / 2;
    for (int i = 0; i < N; ++i)
    {
        const long k = s0 + i;
        const float w = 0.5f - 0.5f * std::cos (2.0f * (float) kPi * (float) i / (float) N);
        buf[(size_t) i] = { k >= 0 && k < (long) x.size() ? safeSignal(x[(size_t) k], 16.f) * w : 0.0f, 0.0f };
    }
    plan.perform (buf.data(), false);
    mag.resize ((size_t) N / 2 + 1);
    const float norm = 4.0f / (float) N;
    for (int i = 0; i <= N / 2; ++i) mag[(size_t) i] = std::abs (buf[(size_t) i]) * norm;
}

// log-frequency value at frequency f from a linear spectrum: peak in the +-1/6 semitone band (parabolic interpolation)
inline float logBin (const std::vector<float>& mag, double binHz, double f)
{
    const double lo = f * std::pow (2.0, -1.0 / 72.0) / binHz, hi = f * std::pow (2.0, 1.0 / 72.0) / binHz;
    int a = (int) std::floor (lo), b = (int) std::ceil (hi);
    a = std::max (a, 1); b = std::min (b, (int) mag.size() - 2);
    if (b < a) { const int k = std::clamp ((int) std::lround (f / binHz), 1, (int) mag.size() - 2); return mag[(size_t) k]; }
    float m = 0; for (int k = a; k <= b; ++k) m = std::max (m, mag[(size_t) k]);
    return m;
}
}

// ---- main entry: mono audio at any sample rate ----
inline Result transcribe (const std::vector<float>& audio, double sampleRate, const Settings& st = {})
{
    using namespace detail;
    Result R;
    if (audio.size() < 1024 || !std::isfinite(sampleRate) || sampleRate < 8000.0 || sampleRate > 384000 || st.lowNote > st.highNote || st.highNote < 21 || st.lowNote > 108) return R;
    // Bound spectral storage and pairwise cleanup on long recordings.
    // Overlapping context protects attacks at block boundaries.
    if(audio.size()>sampleRate*32) {
        const size_t span=(size_t)(sampleRate*30), margin=(size_t)(sampleRate*.5);
        std::array<int,128> last; last.fill(-1);
        double tx=0,ty=0;
        for(size_t begin=0;begin<audio.size();begin+=span){
            const auto end=std::min(audio.size(),begin+span);
            const auto lo=begin>margin?begin-margin:0, hi=std::min(audio.size(),end+margin);
            auto part=transcribe(std::vector<float>(audio.begin()+lo,audio.begin()+hi),sampleRate,st);
            R.hopSeconds=part.hopSeconds;
            tx+=part.notes.size()*std::cos(part.tuningCents*.02*kPiD);
            ty+=part.notes.size()*std::sin(part.tuningCents*.02*kPiD);
            for(auto n:part.notes){
                n.start+=lo/sampleRate; n.end+=lo/sampleRate;
                if(n.end<=begin/sampleRate || n.start>=end/sampleRate)continue;
                int& index=last[n.pitch];
                if(index>=0 && n.start<R.notes[index].end-.015 && n.start<begin/sampleRate+.015){
                    R.notes[index].end=std::max(R.notes[index].end,n.end);continue;
                }
                n.start=std::max(n.start,begin/sampleRate);
                if(index>=0)R.notes[index].end=std::min(R.notes[index].end,n.start);
                index=(int)R.notes.size();R.notes.push_back(n);
            }
        }
        R.frames=(int)(audio.size()/sampleRate/R.hopSeconds)+1;
        R.tuningCents=(float)(std::atan2(ty,tx)*50/kPiD);
        return R;
    }
    const double sr = sampleRate;
    const int hop = std::max (1, (int) std::lround (sr * 0.01));
    R.hopSeconds = hop / sr;
    const int T = (int) (audio.size() / (size_t) hop) + 1;
    R.frames = T;
    int NL = 1; while (NL < sr * 0.186) NL <<= 1;           // ~186 ms: 5 Hz resolution for the bass
    int NH = 1; while (NH < sr * 0.046) NH <<= 1;           // ~46 ms for the treble (sharp onsets)
    // FFT::get is capped at 16384. Own the exact plans at every input rate.
    const FFT longPlan(NL), shortPlan(NH);
    double tuneX=0,tuneY=0,tuneWeight=0;
    const double binL = sr / NL, binH = sr / NH;
    std::vector<double> fc (kBins);
    for (int b = 0; b < kBins; ++b) fc[(size_t) b] = midiToHz (kLowMidi + (double) b / kBinsPerSemi);
    // 1. log-frequency spectrogram (linear magnitude), multi-resolution blend 250 - 700 Hz
    std::vector<std::vector<float>> S ((size_t) T, std::vector<float> (kBins, 0.0f));
    std::vector<std::vector<float>> SH ((size_t) T, std::vector<float> (kBins, 0.0f));    // short window only: timing
    {
        std::vector<std::complex<float>> buf; std::vector<float> mL, mH;
        for (int t = 0; t < T; ++t)
        {
            const long c = (long) t * hop;
            stftFrame (audio,c,NL,buf,mL,longPlan);
            stftFrame (audio,c,NH,buf,mH,shortPlan);
            // Reassign local peaks to fractional semitone bins. A broad FFT
            // lobe must not vote for several neighbouring fundamentals.
            auto peaks = [&](const std::vector<float>& m,double step,bool fast)
            {
                const float floor=*std::max_element(m.begin(),m.end())*.003f;
                for(int k=1;k+1<(int)m.size()&&k*step<sr*.48;++k)
                {
                    if(m[k]<=floor||m[k]<=m[k-1]||m[k]<m[k+1])continue;
                    const double a=std::log(m[k-1]+1.e-15),v=std::log(m[k]+1.e-15),z=std::log(m[k+1]+1.e-15);
                    const double dx=std::clamp(.5*(a-z)/std::min(-1.e-12,a-2*v+z),-.5,.5);
                    const double hz=(k+dx)*step;
                    const double mix=std::clamp((hz-650.)/650.,0.,1.);
                    const double gain=fast?mix:1-mix;
                    if(gain<=0||hz<26)continue;
                    const double midi=69+12*std::log2(hz/440.);
                    const double pos=(midi-kLowMidi)*kBinsPerSemi;
                    const float amp=(float)(gain*std::exp(v-.25*(a-z)*dx));
                    if(st.estimateTuning&&hz>65&&hz<1800&&amp>floor*12){
                        const double weight=amp*amp;
                        tuneX+=weight*std::cos(2*kPiD*midi); tuneY+=weight*std::sin(2*kPiD*midi); tuneWeight+=weight;
                    }
                    const int centre=(int)std::lround(pos);
                    for(int j=std::max(0,centre-1);j<=std::min(kBins-1,centre+1);++j)
                        S[t][j]+=amp*(float)std::max(0.,1.-std::abs(pos-j)/1.45);
                }
            };
            peaks(mL,binL,false); peaks(mH,binH,true);
            for(int b=0;b<kBins&&fc[b]<sr*.48;++b)SH[t][b]=logBin(mH,binH,fc[b]);
        }
    }
    float globalMax = 1.0e-9f;
    for (auto& fr : S) for (float v : fr) globalMax = std::max (globalMax, v);
    // Circular mean of interpolated peaks, weighted by energy.
    double tuneBins = 0.0;
    if(tuneWeight>0 && std::hypot(tuneX,tuneY)>.25*tuneWeight){
        const double offset=std::atan2(tuneY,tuneX)/(2*kPiD);
        tuneBins=offset*kBinsPerSemi; R.tuningCents=(float)(100*offset);
    }
    auto binOf = [&] (double midi) { return (midi - kLowMidi) * kBinsPerSemi + tuneBins; };   // fractional bin
    auto readBin = [&] (const std::vector<float>& fr, double b) -> float      // max over +-1 bin of a fractional position
    {
        const int c = (int) std::lround (b);
        float m = 0; for (int k = c - 1; k <= c + 1; ++k) if (k >= 0 && k < kBins) m = std::max (m, fr[(size_t) k]);
        return m;
    };
    // 3./4. whitening + iterative estimation and cancellation
    const int pLo = std::max (kLowMidi, st.lowNote), pHi = std::min (st.highNote, kHighMidi - 24);
    const int P = pHi - pLo + 1, H = 10;
    std::vector<std::vector<float>> act ((size_t) T, std::vector<float> ((size_t) P, 0.0f));
    std::vector<std::vector<float>> energy ((size_t) T, std::vector<float> ((size_t) P, 0.0f));     // short window: timing
    std::vector<std::vector<float>> level ((size_t) T, std::vector<float> ((size_t) P, 0.0f));      // multi-res: pitch-exact level
    const float sens = std::clamp (st.sensitivity, 0.0f, 1.0f);
    const float relStop = 0.42f - 0.30f * sens;                  // a further pitch must reach this share of the strongest
    const float floorDb = -38.0f - 22.0f * sens;                 // and be above this level re. the file's loudest bin
    std::vector<float> Y (kBins), env (kBins), sal ((size_t) P);
    for (int t = 0; t < T; ++t)
    {
        const auto& fr = S[(size_t) t];
        // per-pitch harmonic energy (onsets, note boundaries, velocity) from the SHORT window: sharp in time
        for (int p = 0; p < P; ++p)
        {
            float e = 0;
            float l = 0;
            for (int h = 1; h <= 6; ++h)
            {
                const double b = binOf (pLo + p + 12.0 * std::log2 ((double) h)); if (b >= kBins - 1) break;
                e += readBin (SH[(size_t) t], b) / (float) h;
                l += readBin(fr,b) / (float) h;           // centre bin only: a semitone away does not count
            }
            energy[(size_t) t][(size_t) p] = e;
            level[(size_t) t][(size_t) p] = l;
        }
        float frameMax = 0; for (float v : fr) frameMax = std::max (frameMax, v);
        if (frameMax < globalMax * std::pow (10.0f, floorDb / 20.0f)) continue;
        // whitening: divide by the envelope (moving average over +-2/3 octave), compressed
        for (int b = 0; b < kBins; ++b)
        {
            double s = 0; int n = 0;
            for (int k = std::max (0, b - 24); k <= std::min (kBins - 1, b + 24); ++k) { s += fr[(size_t) k]; ++n; }
            env[(size_t) b] = (float) (s / std::max (1, n));
        }
        for (int b = 0; b < kBins; ++b) Y[(size_t) b] = fr[(size_t) b] / std::pow (env[(size_t) b] + globalMax * 1e-4f, 0.67f);
        float first = 0;
        for (int iter = 0; iter < std::clamp(st.maxPolyphony,1,16); ++iter)
        {
            int best = -1; float bestS = 0;
            for (int p = 0; p < P; ++p)
            {
                const double f0 = midiToHz (pLo + p);
                float s = 0;
                for (int h = 1; h <= H; ++h)
                {
                    const double b = binOf (pLo + p + 12.0 * std::log2 ((double) h));
                    if (b >= kBins - 1) break;
                    const float g = (float) ((f0 + 27.0) / (h * f0 + 320.0));      // Klapuri's harmonic weight
                    s += g * readBin (Y, b);
                }
                // a fundamental must be present (no "missing fundamental" notes) and be a spectral peak at its
                // semitone (not the skirt of a neighbouring note's partial)
                const double b0 = binOf (pLo + p);
                const float c0 = readBin (Y, b0);
                const int ci = (int) std::lround (b0);
                const float side = std::max (ci - 3 >= 0 ? Y[(size_t) ci - 3] : 0.0f, ci + 3 < kBins ? Y[(size_t) ci + 3] : 0.0f);
                if (c0 <= 0 || c0 < .25f * side || act[t][p]>0) s = 0.0f;
                s *= std::min (1.0f, c0 / (0.25f * (s + 1e-9f)));
                sal[(size_t) p] = s;
                if (s > bestS) { bestS = s; best = p; }
            }
            if (best < 0) break;
            if (iter == 0) first = bestS;
            else if (bestS < relStop * first) break;
            // raw level of the candidate's fundamental must be above the noise floor
            if (readBin (fr, binOf (pLo + best)) < globalMax * std::pow (10.0f, floorDb / 20.0f)) break;
            act[(size_t) t][(size_t) best] = std::max (act[(size_t) t][(size_t) best], bestS / std::max (first, 1e-9f));
            // cancellation with spectral smoothness: each harmonic is reduced by the smoothed partial amplitude
            std::vector<float> amp ((size_t) H + 2, 0.0f);
            for (int h = 1; h <= H; ++h) { const double b = binOf (pLo + best + 12.0 * std::log2 ((double) h)); amp[(size_t) h] = b < kBins - 1 ? readBin (Y, b) : 0.0f; }
            for (int h = 1; h <= H; ++h)
            {
                const double b = binOf (pLo + best + 12.0 * std::log2 ((double) h));
                if (b >= kBins - 1) break;
                const float sm = h == 1 ? amp[1] : std::min (amp[(size_t) h], (amp[(size_t) h - 1] + amp[(size_t) h] + amp[(size_t) h + 1]) / 3.0f * 1.3f);
                const int c = (int) std::lround (b);
                for (int k = c - 2; k <= c + 2; ++k) if (k >= 0 && k < kBins) Y[(size_t) k] = std::max (0.0f, Y[(size_t) k] - sm * (std::abs (k - c) == 2 ? 0.5f : 1.0f));
            }
        }
    }
    // 5./6. note tracking
    const int minFrames = std::max (2, (int) std::lround (clampf(st.minNoteMs,10,10000) * 0.001 / R.hopSeconds));
    const float splitThr = 1.6f - 1.2f * std::clamp (st.onsetSplit, 0.0f, 1.0f);           // log-energy rise that splits a note
    for (int p = 0; p < P; ++p)
    {
        // fill gaps of up to 2 frames
        std::vector<char> on ((size_t) T, char{0});
        for (int t = 0; t < T; ++t) on[(size_t) t] = act[(size_t) t][(size_t) p] > 0.0f;
        for (int t = 1; t + 2 < T; ++t)
            if (! on[(size_t) t] && on[(size_t) t - 1] && (on[(size_t) t + 1] || on[(size_t) t + 2])) on[(size_t) t] = 1;
        int t = 0;
        while (t < T)
        {
            if (! on[(size_t) t]) { ++t; continue; }
            int e = t; while (e < T && on[(size_t) e]) ++e;
            // split at strong re-attacks inside the segment
            int s0 = t;
            for (int k = t + 2; k <= e; ++k)
            {
                bool split = k == e;
                if (! split && st.onsetSplit>0 && k - s0 >= minFrames + 2)
                {
                    const float a = std::log (energy[(size_t) k][(size_t) p] + 1e-9f), b = std::log (energy[(size_t) k - 2][(size_t) p] + 1e-9f);
                    split = a - b > splitThr;
                }
                if (! split) continue;
                // exact boundaries from the short-window energy: the long bass window smears ~90 ms each way
                int a0 = s0, a1 = k;
                {
                    float pk = 0; for (int q = s0; q < std::min (k, s0 + 40); ++q) pk = std::max (pk, energy[(size_t) q][(size_t) p]);
                    while (a0 < a1 - 1 && energy[(size_t) a0][(size_t) p] < 0.3f * pk) ++a0;
                    float tailPk = 0; for (int q = a0; q < a1; ++q) tailPk = std::max (tailPk, energy[(size_t) q][(size_t) p]);
                    while (a1 > a0 + 1 && energy[(size_t) a1 - 1][(size_t) p] < 0.03f * tailPk) --a1;
                }
                if (a1 - a0 >= minFrames)
                {
                    Note n; n.pitch = pLo + p;
                    n.start = a0 * R.hopSeconds; n.end = std::min(audio.size()/sr,a1 * R.hopSeconds);
                    float peak = 0, conf = 0;
                    for (int q = a0; q < std::min (a1, a0 + 6); ++q) peak = std::max (peak, energy[(size_t) q][(size_t) p]);
                    for (int q = a0; q < a1; ++q) conf += act[(size_t) q][(size_t) p];
                    const float db = 20.0f * std::log10 (std::max (1e-9f, peak / globalMax));
                    n.velocity = std::clamp ((int) std::lround (127.0 + db * 2.2), 15, 127);
                    n.confidence = conf / (float) (a1 - a0);
                    R.notes.push_back (n);
                }
                s0 = k;
            }
            t = e;
        }
    }
    // clean-up: (a) smear precursors (a "note" whose attack energy is far below what the same pitch reaches right
    // after it), (b) notes much weaker than the loudest note sounding at their onset, (c) weak, short candidates
    {
        const float minConf = 0.36f - 0.16f * sens;
        auto eAt = [&] (int p, int t) { return energy[(size_t) std::clamp (t, 0, T - 1)][(size_t) p]; };
        std::vector<Note> kept;
        for (const auto& n : R.notes)
        {
            const int p = n.pitch - pLo, t0 = (int) std::lround (n.start / R.hopSeconds), t1 = (int) std::lround (n.end / R.hopSeconds);
            float own = 0, later = 0, loudest = 0;
            for (int t = t0; t < std::min (t1, t0 + 6); ++t) own = std::max (own, eAt (p, t));
            for (int t = t0; t < t0 + 40; ++t) later = std::max (later, eAt (p, t));
            for (int t = t0; t < t0 + 10; ++t) for (int q = 0; q < P; ++q) loudest = std::max (loudest, eAt (q, t));
            const bool precursor = own < 0.25f * later;
            const bool buried = own < (0.06f - 0.04f * sens) * loudest;
            const bool weak = n.confidence < minConf && (n.end - n.start) < 0.25;
            const bool ghost = n.confidence < minConf * 0.85f;
            if (! precursor && ! buried && ! weak && ! ghost) kept.push_back (n);
        }
        R.notes.swap (kept);
        // (d) neighbours and harmonic echoes: a note that starts with a much stronger note (within 60 ms) a semitone
        // away, or at a harmonic interval above it (octave, 12th, 2 octaves, 17th, 19th), and stays clearly weaker
        // than that note's partial at the same place, is that note's leakage, not a played note
        auto peakOf = [&] (const Note& n)
        {
            const int p = n.pitch - pLo, t0 = (int) std::lround (n.start / R.hopSeconds), t1 = (int) std::lround (n.end / R.hopSeconds);
            float e = 0; for (int t = t0; t < std::min (t1, t0 + 12); ++t) e = std::max (e, level[(size_t) std::clamp (t, 0, T - 1)][(size_t) p]);
            return e;
        };
        std::vector<float> pk; for (auto& n : R.notes) pk.push_back (peakOf (n));
        std::vector<char> drop (R.notes.size(), char{0});
        for (size_t i = 0; i < R.notes.size(); ++i)
            for (size_t j = 0; j < R.notes.size(); ++j)
            {
                if (i == j) continue;
                const auto& a = R.notes[i]; const auto& b = R.notes[j];
                const int d = a.pitch - b.pitch;
                // release leakage: starts right where a much stronger note stops, near one of its partials
                if ((std::abs(d)<=1 || d==12 || d==19 || d==24) && a.start >= b.end - 0.15 && a.start <= b.end + 0.1 && a.end <= b.end + 0.15 && pk[i] < 0.9f * pk[j]) { drop[i] = 1; break; }
                if (std::abs (a.start - b.start) > 0.06 || std::min (a.end, b.end) - std::max (a.start, b.start) < 0.5 * (a.end - a.start)) continue;
                bool semi = std::abs (d) == 1;
                for (int hv : { 12, 19, 24, 28, 31, 34, 36 }) semi = semi || std::abs (d - hv) == 1;
                const bool harmonic = d == 12 || d == 19 || d == 24 || d == 28 || d == 31;
                if ((semi && pk[i] < 0.6f * pk[j]) || (harmonic && pk[i] < 0.45f * pk[j] && a.confidence < b.confidence)) { drop[i] = 1; break; }
            }
        std::vector<Note> kept2;
        float fileMax = 1e-9f; for (auto& fr : level) for (float v : fr) fileMax = std::max (fileMax, v);
        // (e) a note needs an attack of its own: pitches that "appear" inside held material without any rise of
        // their own energy are residues of the cancellation, unless the network of evidence is strong
        for (size_t i = 0; i < R.notes.size(); ++i)
        {
            const auto& n = R.notes[i];
            const int p = n.pitch - pLo, t0 = (int) std::lround (n.start / R.hopSeconds);
            if (t0 < 5) continue;
            float after = 0; for (int t = t0; t < t0 + 4; ++t) after = std::max (after, eAt (p, t));
            const float before = eAt (p, t0 - 4);
            if (after < 1.4f * before && n.confidence < 0.6f) drop[i] = 1;
        }
        for (size_t i = 0; i < R.notes.size(); ++i)
            if (! drop[i] && pk[i] > fileMax * std::pow (10.0f, (-36.0f - 14.0f * sens) / 20.0f)) kept2.push_back (R.notes[i]);
        R.notes.swap (kept2);
    }
    std::sort (R.notes.begin(), R.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start || (a.start == b.start && a.pitch < b.pitch); });
    return R;
}

// ---- Standard MIDI File (type 0, one track), 480 ticks per quarter ----
inline std::vector<uint8_t> toMidiFile (const std::vector<Note>& notes, double bpm = 120.0, int channel = 0, const std::string& trackName = "Open Grid transcription")
{
    const int ppq = 480;
    const double ticksPerSec = ppq * bpm / 60.0;
    struct Ev { long tick; int order; uint8_t a, b, c; };
    std::vector<Ev> ev;
    for (const auto& n : notes)
    {
        const long t0 = (long) std::lround (n.start * ticksPerSec), t1 = std::max (t0 + 1, (long) std::lround (n.end * ticksPerSec));
        ev.push_back ({ t0, 1, (uint8_t) (0x90 | (channel & 15)), (uint8_t) std::clamp (n.pitch, 0, 127), (uint8_t) std::clamp (n.velocity, 1, 127) });
        ev.push_back ({ t1, 0, (uint8_t) (0x80 | (channel & 15)), (uint8_t) std::clamp (n.pitch, 0, 127), 0 });
    }
    std::stable_sort (ev.begin(), ev.end(), [] (const Ev& x, const Ev& y) { return x.tick < y.tick || (x.tick == y.tick && x.order < y.order); });
    std::vector<uint8_t> trk;
    auto vlq = [&] (uint32_t v)
    {
        uint8_t tmp[5]; int n = 0;
        tmp[n++] = (uint8_t) (v & 0x7f);
        while ((v >>= 7) > 0) tmp[n++] = (uint8_t) ((v & 0x7f) | 0x80);
        while (n > 0) trk.push_back (tmp[--n]);
    };
    vlq (0); trk.push_back (0xFF); trk.push_back (0x03); vlq ((uint32_t) trackName.size()); trk.insert (trk.end(), trackName.begin(), trackName.end());
    const uint32_t uspq = (uint32_t) std::lround (60000000.0 / bpm);
    vlq (0); trk.push_back (0xFF); trk.push_back (0x51); trk.push_back (3);
    trk.push_back ((uint8_t) (uspq >> 16)); trk.push_back ((uint8_t) (uspq >> 8)); trk.push_back ((uint8_t) uspq);
    long last = 0;
    for (const auto& e : ev) { vlq ((uint32_t) (e.tick - last)); last = e.tick; trk.push_back (e.a); trk.push_back (e.b); trk.push_back (e.c); }
    vlq (0); trk.push_back (0xFF); trk.push_back (0x2F); trk.push_back (0);
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, (uint8_t) (ppq >> 8), static_cast<uint8_t>(ppq & 0xff), 'M', 'T', 'r', 'k' };
    const uint32_t L = (uint32_t) trk.size();
    f.push_back ((uint8_t) (L >> 24)); f.push_back ((uint8_t) (L >> 16)); f.push_back ((uint8_t) (L >> 8)); f.push_back ((uint8_t) L);
    f.insert (f.end(), trk.begin(), trk.end());
    return f;
}
} // namespace sg::transcribe
