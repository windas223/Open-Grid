// =============================================================================
//  Spectra Grid - SGStretch: gapless, frameless time stretching + BPM detection
//
//  ANALYSIS (offline, background thread)
//    One FFT of the whole sample (no frames, no windows in time) is split into
//    ~90 overlapping bands on a psychoacoustic ERB scale (half a critical band
//    apart, raised-cosine edges that sum to exactly 1). Each band is shifted to
//    baseband and decimated with an inverse FFT, giving its analytic signal
//    x_k(n) = z_k(n/D_k) * e^(j w_k n): wide bands at the top keep sub-ms time
//    resolution, narrow bands at the bottom resolve the partials, as in the ear.
//    Sum_k Re x_k(n) == the original signal (perfect reconstruction).
//    Onsets are found from the band envelopes and refined to the exact sample.
//    The beat grid (BPM, first beat) comes from autocorrelation with a tempo
//    prior, dynamic-programming beat tracking and a robust least-squares fit
//    to the sample-accurate onsets; loops are snapped to their length.
//
//  SYNTHESIS (per voice, per sample, no frames, no grains -> no gaps)
//    y(t) = Sum_k Re( x_k(s(t)) * R_k(t) )
//    s(t) is the read position (any speed, changes per sample), R_k a unit
//    phasor turning at (pitch - speed) * w_inst: the bank of resonators keeps
//    every partial's own frequency while time runs at another rate.
//    - identity phase locking: bands around a spectral peak share its R
//      (vertical phase coherence -> no phasiness)
//    - stereo phase coherence: L and R share one set of phasors
//    - transients: phases reset to the source at every onset and the attack
//      plays at its original speed (elastic time map, the lost time is made
//      up afterwards, beats stay sample-accurate); at 1:1 the source itself is
//      played (bit-transparent), crossfaded in and out
//    - formant preservation (spectral envelope) for pitch shifts
//    - masking-based culling of inaudible bands (CPU)
//    - loops: phase-continuous wrap with a magnitude crossfade (gapless)
// =============================================================================
#pragma once
#include <vector>
#include <complex>
#include <memory>
#include <atomic>
#include <cstdint>
#include <string>

namespace sg
{
namespace stretch
{
struct Band
{
    double fc = 0;            // centre (Hz)
    double lo = 0, hi = 0;    // support (Hz)
    int64_t carrierBin = 0;   // centre bin in the analysis FFT
    double omega = 0;         // carrier, rad per source sample
    int D = 1;                // source samples per baseband sample
    int L = 0;                // baseband length
    int64_t offset = 0;       // into Analysis::z
    bool sideReference = false;  // fixed per band to avoid phase flips during playback
    int64_t shOffset = -1;    // v29.9: into Analysis::zS (percussion-sharpened copy), -1 = not reshaped
};

// one spectral peak of a partial track (frame-based OFFLINE analysis; synthesis is frameless)
struct Peak
{
    float f = 0, a = 0, ph = 0;               // Hz, amplitude (mid), phase at the frame centre
    std::complex<float> cL { 1, 0 }, cR { 1, 0 };   // channel = Re(c * mid analytic)  (stereo image, exact phases)
    int32_t next = -1, prev = -1;             // same track in the next / previous frame (global peak index)
    int32_t slot = 0;                         // oscillator slot (tracks alive at the same time never share one)
    uint32_t track = 0;
};

struct BeatInfo
{
    double bpm = 0;           // 0 = no tempo found
    double period = 0;        // samples per beat (fractional, sample-accurate)
    double firstBeat = 0;     // sample position of the first beat (may be fractional)
    double confidence = 0;    // 0..1
    bool loopSnapped = false; // tempo derived from the loop length
    int beatsInSample = 0;
    std::vector<double> beats;   // tracked beats (samples)
    // v29.8 neural tracker (SGBeatNet): bar positions and meter; beats may follow tempo changes (period = their fit)
    std::vector<double> downbeats;   // samples
    int beatsPerBar = 4;
    bool neural = false;             // the grid came from the neural tracker
    bool steadyTempo = true;         // the beats fit one period within 2 %
};

// v29.8: neural beat / downbeat tracking (SGBeatNet.h) for the beat grid; off = the classic DSP tracker only
std::atomic<bool>& neuralBeats();
// v29.9: neural percussive / tonal separation driving SELEBI-style percussive sharpening + elastic attacks
std::atomic<bool>& percussiveSharpening();

struct Analysis
{
    float sampleRate = 48000.0f;
    int length = 0;           // analysed source samples
    int pad = 0;
    bool circular = false;    // v56: a loop (sound at both ends): the filterbank is padded circularly so the wrap is seamless              // analysis time n = source sample + pad
    int64_t fftSize = 0;
    int channels = 1;
    // sines: partial tracks (frame k is centred on source sample k * hop)
    int hop = 256;
    int numFrames = 0, numSlots = 0, numTracks = 0;
    std::vector<uint32_t> frameStart;        // peaks of frame k: [frameStart[k], frameStart[k + 1])
    std::vector<Peak> peaks;
    float sineEnergy = 0;
    float sineMax = 0;                        // loudest partial                     // share of the signal energy captured by the partials (0..1)
    // residual (noise + transients): frameless ERB filterbank
    std::vector<Band> bands;
    std::vector<std::complex<float>> z[2];   // concatenated baseband signals (z[1] empty for mono)
    // v29.9 SELEBI-style percussive handling: the low (time-smeared) bands with their magnitude re-shaped to the
    // short-window envelope where the separation network hears percussion; played whenever time / pitch is changed
    std::vector<std::complex<float>> zS[2];
    std::vector<uint16_t> trackLen;          // v29.11: frames per partial track (the extreme-stretch gate; rebuilt on load)
    void computeTrackLen();
    std::vector<float> onsetPerc;            // v29.9: percussive share of each onset (0..1, neural separation)
    std::vector<double> onsets;              // sample-accurate onset positions (source samples, ascending)
    std::vector<float> onsetStrength;
    float peakAmp = 0;                       // largest band amplitude (for culling)
    BeatInfo beat;
    std::string name;
    size_t bytes() const { return (z[0].size() + z[1].size() + zS[0].size() + zS[1].size()) * sizeof (std::complex<float>) + peaks.size() * sizeof (Peak); }

    // full analysis (filterbank + onsets + beat grid). cancel may be null. maxSeconds caps the analysed length.
    static std::unique_ptr<Analysis> analyze (const float* l, const float* r, int len, float sampleRate,
                                              const std::atomic<bool>* cancel = nullptr, double maxSeconds = 30.0, bool sines = true,
                                              double tempoHint = 0.0);
    // v60 analysis cache: binary save / load (a known file is never analysed twice). load returns null on any mismatch.
    bool save (const std::string& path) const;
    static std::unique_ptr<Analysis> load (const std::string& path);
};

// v60: a content hash of the audio (identifies a file no matter its name or folder)
uint64_t audioHash (const float* l, const float* r, int len, float sampleRate);
// v60: tempo from a file name ("Lead_155bpm", "155 BPM", "loop-140-Fm", "128_bpm"), 0 = none
double tempoFromName (const std::string& name);
// v60 learning: the user's tempo corrections (detected -> confirmed). learnedTempo returns the tempo the user's history
// says this detection really is (0 = no rule yet); two or more consistent corrections near the same detected tempo
// make a rule (double / half time, or any steady ratio)
void learnTempoCorrection (double detected, double confirmed);
double learnedTempo (double detected);
void setLearningFile (const std::string& path);     // persisted between sessions (plain text)

// standalone tempo / onset detection on raw audio (uses the same filterbank)
BeatInfo detectBeats (const float* l, const float* r, int len, float sampleRate);
// resynthesizes the partial tracks (cubic phase) into the buffers (adds); sR may be null for mono
void synthTracks (const Analysis& a, float* sL, float* sR, int len);

// one playing voice
class Player
{
public:
    static constexpr int kMaxBands = 160;
    static constexpr int kMaxSlots = 2048;    // simultaneous partials (v48: 2048, was 512)
    static constexpr int kTick = 64;          // control period (samples): peaks, locking, rates (events split ticks exactly)
    Player();
    struct Settings
    {
        double speed = 1.0;       // source samples per output sample (includes the sample-rate ratio)
        double unitySpeed = 1.0;  // the speed at which time is not stretched (= the sample-rate ratio)
        double pitch = 1.0;       // output frequency multiplier (includes the sample-rate ratio)
        double unityPitch = 1.0;
        bool keepFormants = false;
        float formantShift = 0.0f;     // v48: spectral envelope shift in semitones (independent of the pitch)
        float formantAmount = 1.0f;    // 0..1: how strongly the envelope correction is applied
        float transients = 1.0f;  // 0..1
        double outRate = 48000.0;
        // region (source samples)
        double startS = 0, endS = 0, loopS = 0, loopE = 0, xfade = 0;
        int loopMode = 0;         // 0 off, 1 forward, 2 ping-pong
        bool allowDirect = true;  // false: always synthesize (tests)
        int parts = 3;
        bool cull = true;         // psychoacoustic culling of inaudible residual bands            // tests: 1 = partials only, 2 = residual only, 3 = both
        // warp anchors (source -> target samples, strictly increasing), any number: they point into an immutable,
        // pre-built array owned by the caller (no copy, no allocation on the audio thread)
        int warpMarkerCount = 0;
        const double* warpSource = nullptr;
        const double* warpTarget = nullptr;
    };
    void reset (const Analysis& a, const Settings& st, double startPos, int direction);
    // writes n samples (does not add). srcL / srcR = the source audio (srcR may equal srcL), used at 1:1 for
    // bit-transparent playback. Returns false once the end was reached (no loop) - the rest is silence.
    bool render (const Analysis& a, const Settings& st, float* outL, float* outR, int n,
                 const float* srcL, const float* srcR, int srcLen);
    double position() const noexcept { return s; }
    int direction() const noexcept { return dir; }
    bool finished() const noexcept { return done; }
    int bandsRendered() const noexcept { return activeBands; }
    float directMix() const noexcept { return directW; }
    // v57: jump to 'to' (source samples) with an equal-power crossfade of xfadeOut output samples: a copy of the
    // player keeps playing from where it was while this one starts at 'to' (granular Stretch mode, seeks)
    void jumpCrossfade (const Analysis& a, double to, int xfadeOut);
    bool crossfading() const noexcept { return ghostLeft > 0; }
private:
    void beginTick (const Analysis& a, const Settings& st);
    void synth (const Analysis& a, float* outL, float* outR, int m);
    void handleBoundary (const Analysis& a, const Settings& st);
    void resetPhases (const Analysis& a, double onsetPos);    // v48: only the bands the attack raises
    double resetOnset = -1;
    float onsetMax = 1.0f;                                    // strongest onset of the sample (elastic attacks: >= 50 %)                                   // onset of the current phase reset (source samples)
    std::complex<double> zAt (const Analysis& a, int ch, int k, double n, std::complex<double>* deriv = nullptr) const noexcept;
    // v29.13 unified warp: identity marker sets play exactly like the plain ratio; real markers glide between slopes
    const double* idSrc = nullptr; const double* idTgt = nullptr; int idCount = -1; bool idAll = false;
    bool markersOn = false;
    double vSmooth = -1.0;
    bool warpActive (const Settings& st) noexcept
    {
        if (st.warpMarkerCount < 2 || st.warpSource == nullptr || st.warpTarget == nullptr) return false;
        if (st.warpSource != idSrc || st.warpTarget != idTgt || st.warpMarkerCount != idCount)
        {   // the marker set is immutable while published: checked once per set
            idSrc = st.warpSource; idTgt = st.warpTarget; idCount = st.warpMarkerCount; idAll = true;
            for (int i = 0; i < idCount && idAll; ++i) idAll = std::abs (idSrc[i] - idTgt[i]) <= 1e-9;
        }
        return ! idAll;
    }
    bool useShaped = false;                                   // v29.9: read the percussion-sharpened bands (stretching)
    const std::complex<float>* bandZ (const Analysis& a, int ch, int k) const noexcept
    {
        const auto& bd = a.bands[(size_t) k];
        if (useShaped && bd.shOffset >= 0 && ! a.zS[ch].empty()) return a.zS[ch].data() + bd.shOffset;
        return a.z[ch].data() + bd.offset;
    }
    std::complex<double> midAt (const Analysis& a, int k, double n, std::complex<double>* deriv = nullptr) const noexcept;
    float directRead (const float* d, int len, double pos) const noexcept;

    struct B
    {
        std::complex<double> R { 1.0, 0.0 };     // phase correction (synthesis - analysis), shared by L and R
        std::complex<double> Rold { 1.0, 0.0 };
        std::complex<double> P, dP, Pold;        // per-sample phasors for the current tick
        double rho = 0;                          // R rotation per output sample
        float gain = 1, dGain = 0, splice = 1;
        float fadeW = 1, dFade = 0;
        bool fading = false, live = false, wasLive = false;
        int lockTo = -1;
        double u = 0;
        // v48 slow-stretch noise: a freshly rotating phasor (random-walk frequency inside the band) with the band's
        // smoothed level, blended in when the playback is much slower than the source
        std::complex<double> nP { 1.0, 0.0 }, ndP { 1.0, 0.0 };
        double nf = 0;
        float noiseW = 0, noiseTarget = 0, dNoise = 0;      // blend, ramped per sample
        float levS = -1.0f, levSR = -1.0f;                  // v56: band power smoothed over its own fluctuation time
        // v29.11 real band noise for slow stretches: complex white noise, one-pole low-passed to the band's half width
        // (unit power), on the band's centre carrier - a single wandering phasor sounded like chirping whistles
        float nzr = 0, nzi = 0, nzr2 = 0, nzi2 = 0, n1r = 0, n1i = 0, n1r2 = 0, n1i2 = 0, nzA = 0.1f, nzS = 1.0f;
        uint32_t nzSeed = 1;
        float gatedAmp = 0.0f;
        // v29.13 stereo coherence of the band (complex, smoothed): the right channel's noise keeps the source's L/R relation
        double cxr = 0, cxi = 0, pwl = 0, pwr = 0; float cohR = 0, cohI = 0, cohS = 1;                               // v29.11: amplitude of faded noise-born partials in this band
        double pSrc = -1.0, pOut = -1.0;                    // v77: smoothed source / output neighbourhood power (coherence compensation)
        float comp = 1.0f;
    };
    std::vector<B> b;
    uint32_t noiseSeed = 0x9E3779B9u;
    // partial oscillators (one per slot)
    struct Osc
    {
        uint32_t track = 0xffffffffu;
        float pr = 1, pi = 0, dr = 1, di = 0;      // phasor and its per-sample rotation
        float or_ = 1, oi = 0;                     // previous phasor while a phase reset crossfades
        float a = 0, da = 0;
        float lr = 1, li = 0, dlr = 0, dli = 0, rr = 1, ri = 0, drr = 0, dri = 0;   // channel coefficients
        bool on = false, fading = false, inherited = false, spliceIn = false;
        float f = 0;                               // current frequency (Hz, source)
    };
    std::vector<Osc> osc, oscOut;            // live partials, partials fading out after a loop splice
    std::vector<int> oscList, born;
    int numOut = 0;
    float fadeW = 1, dFadeW = 0;
    bool spliceMatch = false;
    int spliceTotal = 0, spliceDone = 0;
    std::vector<float> sineBand;             // partial amplitude per residual band (masking)
    std::vector<float> gatedPow;             // v29.11: power of the faded short partials per band (goes to the band noise)
    uint32_t tickId = 0;
    std::vector<uint32_t> seen;
    void sineTick (const Analysis& a, const Settings& st, int len, double s0, double s1, bool reset);
    void sineSynth (float* outL, float* outR, int m);
    struct TrackVal { float a, f; std::complex<float> cL, cR; double ph; bool ok; };
    static TrackVal evalTrack (const Analysis& a, int peakIdx, int frameOfPeak, double spos);
    std::vector<float> amp, logEnv, logEnvRaw, logEnvS;     // v48: smoothed formant envelope (frequency + time)
    bool envInit = false;
    std::vector<double> winst;
    double s = 0;
    int dir = 1;
    double debt = 0;
    double transientUntil = -1;
    size_t nextOnset = 0;
    size_t assessedOnset = size_t (-1);
    double onsetGap = 0.0;
    bool onsetFromQuiet = false;
    bool unityLocked = true, pendingReset = false, resetFading = false;
    float directW = 1.0f, directTarget = 1.0f;
    bool attackDirect = false;
    int tickLeft = 0, tickLen = 0;
    double rEff = 1.0;
    bool done = false, synthOn = false;
    int activeBands = 0;
    int spliceLeft = 0;
    const Settings* cur = nullptr;
    // v56 loop crossfade: a copy of the player keeps playing up to the loop end while this one already plays from
    // the same distance before the loop start; the two are crossfaded (equal power) in the output
    std::shared_ptr<Player> ghost;
    bool isGhost = false, ghostFree = false;
    double lastPitch = 0.0, ghostPitch = 0.0, ghostSpeed = 0.0;
    int ghostLeft = 0, ghostTotal = 0;
    float gBufL[256] {}, gBufR[256] {};
    void loopJump (const Analysis& a, double to);
    bool renderCore (const Analysis& a, const Settings& st, float* outL, float* outR, int n, const float* srcL, const float* srcR, int srcLen);   // splice for a crossfaded jump (no level / phase hand-over)
};

} // namespace stretch
} // namespace sg
