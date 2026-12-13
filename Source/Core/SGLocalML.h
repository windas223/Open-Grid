// =============================================================================
//  Open Grid - v67 local ML layer for the sample engines (Sampler Stretch / Granular, spectral analysis)
//
//  One shared place for every small learned decision the analysis makes. Design rules:
//   - analysis only: models decide WHAT is there (onsets, tempo, tone / noise, pitch); the sound itself is always
//     rendered by the deterministic DSP engine (null-testable, identical in every host)
//   - tiny dense nets (hundreds to a few thousand weights) with embedded weights: no files, no runtime, no GPU,
//     microseconds per decision, run once per sample at analysis time and cached with the analysis
//   - every model has a DSP fallback and a global switch (Neural analysis on / off)
//   - every model ships with its feature extractor in this file, so training (Tools/localml) and inference use the
//     exact same features
//  Models: onset classifier (v67; v68: hybrid decision, calibration, local learning with a deployment gate).
//  The other estimators (tempo / downbeat, f0, tone / noise) are classical DSP for now: there is no labelled real
//  material to train and validate them against (see the v68 report), and none is enabled without that evidence.
//  Plain C++ (no JUCE).
// =============================================================================
#pragma once
#include <atomic>
#include <algorithm>
#include <cmath>
#include <vector>
#include <string>
#include <cstdio>
#include <functional>
#include <cstdint>

namespace sg::ml
{
// global switch (Options > Neural analysis); read by the analysers
// v67: off by default (experimental) - the onset model is trained on synthetic data and still drops real hits in
// dense commercial drum loops; it helps on expressive solo material (vibrato, bowed, sung)
inline std::atomic<bool>& enabled() { static std::atomic<bool> on { false }; return on; }

//------------------------------------------------------------------------------
// a dense net: in -> tanh hidden -> tanh hidden -> sigmoid out (weights row-major [out][in], then biases)
struct TinyNet
{
    int nIn = 0, nH1 = 0, nH2 = 0;
    const float* w = nullptr;          // W1, b1, W2, b2, W3, b3 in that order
    const float* mean = nullptr;       // input standardisation
    const float* scale = nullptr;
    float run (const float* x) const noexcept
    {
        float z[64], h1[64], h2[64];
        for (int i = 0; i < nIn; ++i) z[i] = (x[i] - mean[i]) * scale[i];
        const float* p = w;
        for (int o = 0; o < nH1; ++o) { float s = p[nH1 * nIn + o]; for (int i = 0; i < nIn; ++i) s += p[o * nIn + i] * z[i]; h1[o] = std::tanh (s); }
        p += nH1 * nIn + nH1;
        for (int o = 0; o < nH2; ++o) { float s = p[nH2 * nH1 + o]; for (int i = 0; i < nH1; ++i) s += p[o * nH1 + i] * h1[i]; h2[o] = std::tanh (s); }
        p += nH2 * nH1 + nH2;
        float s = p[nH2]; for (int i = 0; i < nH2; ++i) s += p[i] * h2[i];
        return 1.0f / (1.0f + std::exp (-s));
    }
};

//------------------------------------------------------------------------------
// Onset classifier: "is this onset candidate a real hit / note start?" (vs vibrato, tremolo, a bow change, a slow
// swell or a legato pitch move, which the flux detector also reports). Features around the candidate time 'pos'.
constexpr int kOnsetFeatures = 10;
inline void onsetFeatures (const float* mono, int len, double pos, float sr, float fluxStrength, float* f)
{
    auto rmsDb = [&] (double t0, double t1, bool hp)
    {
        const int a = std::clamp ((int) (pos + t0 * sr), 1, len - 1), b = std::clamp ((int) (pos + t1 * sr), a + 1, len);
        double s = 0;
        for (int n = a; n < b; ++n) { const double x = hp ? (double) mono[n] - mono[n - 1] : (double) mono[n]; s += x * x; }
        return 10.0 * std::log10 (s / std::max (1, b - a) + 1e-12);
    };
    const double pre = rmsDb (-0.040, -0.005, false), post = rmsDb (0.0, 0.015, false), late = rmsDb (0.060, 0.120, false);
    const double preH = rmsDb (-0.040, -0.005, true), postH = rmsDb (0.0, 0.015, true);
    // attack time: 10 % -> 90 % of the peak of the rectified envelope within 80 ms after the candidate
    const int a = std::clamp ((int) (pos - 0.005 * sr), 0, len - 1), b = std::clamp ((int) (pos + 0.080 * sr), a + 1, len);
    float pk = 1e-9f; int pkN = a;
    float env = 0; const float k = 1.0f - std::exp (-1.0f / (0.0005f * sr));
    std::vector<float> e ((size_t) (b - a));
    for (int n = a; n < b; ++n) { env += (std::abs (mono[n]) - env) * k; e[(size_t) (n - a)] = env; if (env > pk) { pk = env; pkN = n; } }
    int n10 = a, n90 = pkN;
    for (int n = a; n <= pkN; ++n) if (e[(size_t) (n - a)] >= 0.1f * pk) { n10 = n; break; }
    for (int n = n10; n <= pkN; ++n) if (e[(size_t) (n - a)] >= 0.9f * pk) { n90 = n; break; }
    const double attackMs = 1000.0 * (n90 - n10) / sr;
    // zero-crossing rate change (noise bursts / clicks raise it)
    auto zcr = [&] (double t0, double t1)
    {
        const int s0 = std::clamp ((int) (pos + t0 * sr), 1, len - 1), s1 = std::clamp ((int) (pos + t1 * sr), s0 + 1, len);
        int z = 0; for (int n = s0; n < s1; ++n) z += (mono[n] >= 0.0f) != (mono[n - 1] >= 0.0f);
        return (double) z / std::max (1, s1 - s0);
    };
    f[0] = (float) (post - pre);                       // broadband rise
    f[1] = (float) (postH - preH);                     // high-frequency rise
    f[2] = (float) std::log2 (1.0 + attackMs);         // attack time
    f[3] = (float) (post - late);                      // decay after the attack (hits decay, swells do not)
    f[4] = (float) std::clamp (pre, -120.0, 0.0) / 60.0f; // level before (onsets out of silence are easy)
    f[5] = (float) ((postH - post) - (preH - pre));    // spectral tilt change toward the highs
    f[6] = (float) (zcr (0.0, 0.010) - zcr (-0.030, -0.005)) * 20.0f;
    f[7] = fluxStrength;                               // the flux detector's own (normalised) strength
    f[8] = (float) (rmsDb (0.0, 0.004, false) - post); // energy front-loaded in the first 4 ms
    f[9] = (float) (late - pre);                       // net level change (a note change keeps the level)
}

#include "SGLocalMLWeights.inc"     // generated by Tools/localml/train_onset.py

//------------------------------------------------------------------------------
// v68 hybrid decision. The network never removes a reliable musical onset on its own:
//  - DSP transient protection: strong flux peaks and sharp broadband / high-frequency attacks are always kept
//  - calibrated confidence: the raw output is Platt-scaled on held-out data (a probability you can threshold)
//  - adaptive threshold: in dense rhythmic material (many candidates per second, a loop) a candidate is dropped only
//    when the model is very sure; in sparse expressive material the usual threshold applies
//  - automatic fallback: if the inputs are out of the training range (any feature beyond 6 standard deviations) the
//    DSP decision stands
struct OnsetContext { float candidatesPerSecond = 0.0f; };

inline float calibrated (float pRaw)
{
    const float pr = std::clamp (pRaw, 1.0e-6f, 1.0f - 1.0e-6f);
    const float lg = std::log (pr / (1.0f - pr));
    return 1.0f / (1.0f + std::exp (-(kOnsetCalA * lg + kOnsetCalB)));
}

inline bool dspProtected (const float* f, float fluxStrength)
{
    return fluxStrength >= 0.35f                    // strong flux peak
        || (f[0] > 9.0f && f[8] > 1.5f)              // sharp broadband rise, front-loaded
        || f[1] > 12.0f;                             // strong high-frequency attack (hats, clicks, consonants)
}

inline bool inDistribution (const float* f)
{
    for (int i = 0; i < kOnsetFeatures; ++i) if (std::abs ((f[i] - kOnsetMean[i]) * kOnsetScale[i]) > 6.0f) return false;
    return true;
}

// a user-trained network (same topology as the built-in one), deployed only after it passed the gate
struct UserNet
{
    std::vector<float> w;             // empty = not deployed
    bool deployed() const noexcept { return w.size() == sizeof (kOnsetW) / sizeof (float); }
};
inline UserNet& userNet() { static UserNet u; return u; }
inline std::atomic<int>& userNetVersion() { static std::atomic<int> v { 0 }; return v; }

inline const TinyNet& onsetNet()
{
    static const TinyNet n { kOnsetFeatures, kOnsetH1, kOnsetH2, kOnsetW, kOnsetMean, kOnsetScale };
    return n;
}

struct OnsetVerdict { bool keep = true; float probability = 1.0f; bool protectedByDsp = false, fallback = false; };

inline OnsetVerdict judgeOnset (const float* mono, int len, double pos, float sr, float fluxStrength, const OnsetContext& ctx)
{
    OnsetVerdict v;
    float f[kOnsetFeatures];
    onsetFeatures (mono, len, pos, sr, fluxStrength, f);
    if (dspProtected (f, fluxStrength)) { v.protectedByDsp = true; return v; }
    if (! inDistribution (f)) { v.fallback = true; return v; }
    TinyNet net = onsetNet();
    const auto& u = userNet();
    if (u.deployed()) net.w = u.w.data();
    v.probability = calibrated (net.run (f));
    const float dropBelow = ctx.candidatesPerSecond > 6.0f ? 0.05f : 0.25f;     // dense loops: drop only when very sure
    v.keep = v.probability >= dropBelow;
    return v;
}

// compatibility helper (v67 API)
inline float onsetProbability (const float* mono, int len, double pos, float sr, float fluxStrength)
{
    float f[kOnsetFeatures];
    onsetFeatures (mono, len, pos, sr, fluxStrength, f);
    return calibrated (onsetNet().run (f));
}

//------------------------------------------------------------------------------
// v68 local learning from user corrections (message thread / background thread only, never the audio thread)
//  - a warp marker you ADD at a spot is a confident positive (weight 1)
//  - a warp marker you DELETE is only weak evidence (weight 0.25): markers are tempo anchors, not onset labels, so a
//    deletion does not mean "no onset here" - and it gives no label at all where the DSP sees a strong transient
//  - corrections are stored as feature rows (no audio), retrained as a fine-tune of the built-in net with an L2 pull
//    toward it, and deployed only if the candidate is not worse on the user's held-out corrections AND keeps its
//    accuracy on the built-in anchor set (no drift)
namespace learn
{
    inline std::string& storePath() { static std::string p; return p; }       // set once by the app (empty = off)

    inline void addCorrection (const float* mono, int len, double pos, float sr, bool added)
    {
        if (storePath().empty() || len < 64) return;
        float f[kOnsetFeatures];
        onsetFeatures (mono, len, pos, sr, 0.5f, f);
        if (! added && dspProtected (f, 0.0f)) return;        // a deleted marker on a clear transient: no label
        const float weight = added ? 1.0f : 0.25f;
        if (std::FILE* fp = std::fopen ((storePath() + "/onset_corrections.csv").c_str(), "a"))
        {
            for (int i = 0; i < kOnsetFeatures; ++i) std::fprintf (fp, "%g,", f[i]);
            std::fprintf (fp, "%d,%g\n", added ? 1 : 0, weight);
            std::fclose (fp);
        }
    }

    struct Row { float f[kOnsetFeatures]; float y, w; };
    inline std::vector<Row> loadRows()
    {
        std::vector<Row> rows;
        if (storePath().empty()) return rows;
        if (std::FILE* fp = std::fopen ((storePath() + "/onset_corrections.csv").c_str(), "r"))
        {
            Row r;
            while (true)
            {
                int ok = 0;
                for (int i = 0; i < kOnsetFeatures; ++i) ok += std::fscanf (fp, "%f,", &r.f[i]);
                int lab = 0; ok += std::fscanf (fp, "%d,%f\n", &lab, &r.w);
                if (ok != kOnsetFeatures + 2) break;
                r.y = (float) lab; rows.push_back (r);
            }
            std::fclose (fp);
        }
        return rows;
    }

    // weighted log loss / accuracy of a weight vector on rows
    inline void evaluate (const float* w, const std::vector<Row>& rows, double& loss, double& acc)
    {
        TinyNet n = onsetNet(); n.w = w;
        double L = 0, A = 0, W = 0;
        for (auto& r : rows)
        {
            const float p = std::clamp (n.run (r.f), 1.0e-5f, 1.0f - 1.0e-5f);
            L += -r.w * (r.y * std::log (p) + (1 - r.y) * std::log (1 - p));
            A += r.w * ((p >= 0.5f) == (r.y > 0.5f)); W += r.w;
        }
        loss = W > 0 ? L / W : 0; acc = W > 0 ? A / W : 1;
    }

    struct Report { int rows = 0; bool deployed = false; double userLossOld = 0, userLossNew = 0, anchorAccOld = 0, anchorAccNew = 0; };

    // fine-tune (plain SGD with analytic gradients, a few hundred passes over at most a few thousand rows: < 1 s)
    inline Report retrain (int minRows = 16)
    {
        Report rep;
        auto rows = loadRows();
        rep.rows = (int) rows.size();
        if ((int) rows.size() < minRows) return rep;
        std::vector<Row> tr, ho;
        for (size_t i = 0; i < rows.size(); ++i) (i % 5 == 4 ? ho : tr).push_back (rows[i]);
        std::vector<Row> anchor ((size_t) kOnsetAnchorRows);
        for (int i = 0; i < kOnsetAnchorRows; ++i)
        {
            for (int k = 0; k < kOnsetFeatures; ++k) anchor[(size_t) i].f[k] = kOnsetAnchor[i * (kOnsetFeatures + 1) + k];
            anchor[(size_t) i].y = kOnsetAnchor[i * (kOnsetFeatures + 1) + kOnsetFeatures]; anchor[(size_t) i].w = 1.0f;
        }
        const int nW = (int) (sizeof (kOnsetW) / sizeof (float));
        std::vector<float> w (kOnsetW, kOnsetW + nW), base = w;
        const int I = kOnsetFeatures, H1 = kOnsetH1, H2 = kOnsetH2;
        for (int ep = 0; ep < 300; ++ep)
            for (auto& r : tr)
            {
                float z[kOnsetFeatures], h1[64], h2[64];
                for (int i = 0; i < I; ++i) z[i] = (r.f[i] - kOnsetMean[i]) * kOnsetScale[i];
                float* W1 = w.data(); float* b1 = W1 + H1 * I; float* W2 = b1 + H1; float* b2 = W2 + H2 * H1; float* W3 = b2 + H2; float* b3 = W3 + H2;
                for (int o = 0; o < H1; ++o) { float s = b1[o]; for (int i = 0; i < I; ++i) s += W1[o * I + i] * z[i]; h1[o] = std::tanh (s); }
                for (int o = 0; o < H2; ++o) { float s = b2[o]; for (int i = 0; i < H1; ++i) s += W2[o * H1 + i] * h1[i]; h2[o] = std::tanh (s); }
                float s = b3[0]; for (int i = 0; i < H2; ++i) s += W3[i] * h2[i];
                const float p = 1.0f / (1.0f + std::exp (-s)), g = (p - r.y) * r.w, lr = 0.01f;
                float d2[64], d1[64];
                for (int i = 0; i < H2; ++i) d2[i] = g * W3[i] * (1 - h2[i] * h2[i]);
                for (int i = 0; i < H1; ++i) { float a = 0; for (int o = 0; o < H2; ++o) a += d2[o] * W2[o * H1 + i]; d1[i] = a * (1 - h1[i] * h1[i]); }
                for (int i = 0; i < H2; ++i) W3[i] -= lr * g * h2[i]; b3[0] -= lr * g;
                for (int o = 0; o < H2; ++o) { for (int i = 0; i < H1; ++i) W2[o * H1 + i] -= lr * d2[o] * h1[i]; b2[o] -= lr * d2[o]; }
                for (int o = 0; o < H1; ++o) { for (int i = 0; i < I; ++i) W1[o * I + i] -= lr * d1[o] * z[i]; b1[o] -= lr * d1[o]; }
                for (int k = 0; k < nW; ++k) w[(size_t) k] -= lr * 0.02f * (w[(size_t) k] - base[(size_t) k]);   // stay near the built-in net
            }
        evaluate (base.data(), ho.empty() ? tr : ho, rep.userLossOld, rep.anchorAccOld);
        double dummy;
        evaluate (w.data(), ho.empty() ? tr : ho, rep.userLossNew, dummy);
        evaluate (base.data(), anchor, dummy, rep.anchorAccOld);
        evaluate (w.data(), anchor, dummy, rep.anchorAccNew);
        // deployment gate
        rep.deployed = rep.userLossNew <= rep.userLossOld && rep.anchorAccNew >= rep.anchorAccOld - 0.01;
        if (rep.deployed)
        {
            if (std::FILE* fp = std::fopen ((storePath() + "/onset_user_model.bin").c_str(), "wb")) { std::fwrite (w.data(), 4, w.size(), fp); std::fclose (fp); }
        }
        return rep;
    }

    // load a deployed user model (app start, message thread, before any analysis runs)
    inline void loadUserModel()
    {
        if (storePath().empty()) return;
        const int nW = (int) (sizeof (kOnsetW) / sizeof (float));
        if (std::FILE* fp = std::fopen ((storePath() + "/onset_user_model.bin").c_str(), "rb"))
        {
            std::vector<float> w ((size_t) nW);
            if ((int) std::fread (w.data(), 4, w.size(), fp) == nW) { userNet().w = std::move (w); ++userNetVersion(); }
            std::fclose (fp);
        }
    }
} // namespace learn

//==============================================================================
// v69 data pipeline: one dataset format, one trainer, one gate for every task (onset, tempo, downbeat, pitch,
// tone / noise). Everything runs off the audio thread; nothing here touches rendering.
namespace data
{
    enum class Task : int { Onset, Tempo, Downbeat, Pitch, ToneNoise, Count };
    enum class Origin : int { MidiRender, Annotated, Transform, UserAdded, UserDeleted, Teacher };
    inline const char* taskName (Task t) { static const char* n[] { "onset", "tempo", "downbeat", "pitch", "tone/noise" }; return n[(int) t]; }
    // label confidence by origin: exact labels (MIDI renders, annotations) 1, transformed copies 0.8, user additions 1,
    // user deletions 0.25 (a removed warp marker is not proof of "no onset"), DSP teacher labels 0.2 (weak, never truth)
    inline float originWeight (Origin o) { static const float w[] { 1.0f, 1.0f, 0.8f, 1.0f, 0.25f, 0.2f }; return w[(int) o]; }
    inline bool isReal (Origin o) { return o == Origin::Annotated || o == Origin::UserAdded || o == Origin::UserDeleted; }

    struct Row { Task task = Task::Onset; Origin origin = Origin::MidiRender; uint64_t source = 0; std::vector<float> x; float y = 0, w = 1; };

    // dataset deduplication: identical (quantised) feature vectors of one task are kept once (highest weight)
    inline void dedup (std::vector<Row>& rows)
    {
        std::vector<std::pair<uint64_t, size_t>> keys;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            uint64_t h = 1469598103934665603ull ^ (uint64_t) rows[i].task;
            for (float v : rows[i].x) { h ^= (uint64_t) (int64_t) std::lround (v * 64.0f); h *= 1099511628211ull; }
            keys.push_back ({ h, i });
        }
        std::sort (keys.begin(), keys.end());
        std::vector<Row> out;
        for (size_t k = 0; k < keys.size();)
        {
            size_t best = keys[k].second, e = k;
            while (e < keys.size() && keys[e].first == keys[k].first) { if (rows[keys[e].second].w > rows[best].w) best = keys[e].second; ++e; }
            out.push_back (std::move (rows[best])); k = e;
        }
        rows.swap (out);
    }
    // source-separated split: every row of one source (song, clip, render) lands on the same side
    inline bool isValidation (uint64_t source) { uint64_t h = source * 0x9e3779b97f4a7c15ull; return (h >> 59) % 5 == 0; }
}

// generic small classifier: in -> H1 tanh -> H2 tanh -> sigmoid, trained with weighted cross entropy (+ hard examples)
struct Model
{
    int nIn = 0, h1 = 12, h2 = 6;
    std::vector<float> w, mean, scale;
    float calA = 1.0f, calB = 0.0f;
    bool valid() const noexcept { return ! w.empty(); }
    float raw (const float* x) const noexcept
    {
        TinyNet n { nIn, h1, h2, w.data(), mean.data(), scale.data() };
        return n.run (x);
    }
    float prob (const float* x) const noexcept
    {
        const float p = std::clamp (raw (x), 1.0e-6f, 1.0f - 1.0e-6f), lg = std::log (p / (1 - p));
        return 1.0f / (1.0f + std::exp (-(calA * lg + calB)));
    }
};

struct TrainReport { int train = 0, val = 0, valReal = 0, hard = 0; double f1 = 0, f1Baseline = 0, ece = 0; bool deploy = false; std::string why; };

namespace train
{
    inline void sgdPass (Model& m, const std::vector<const data::Row*>& rows, const std::vector<float>& extraW, float lr)
    {
        const int I = m.nIn, H1 = m.h1, H2 = m.h2;
        float z[64], a1[64], a2[64], d1[64], d2[64];
        for (size_t r = 0; r < rows.size(); ++r)
        {
            const auto& row = *rows[r];
            for (int i = 0; i < I; ++i) z[i] = (row.x[(size_t) i] - m.mean[(size_t) i]) * m.scale[(size_t) i];
            float* W1 = m.w.data(); float* b1 = W1 + H1 * I; float* W2 = b1 + H1; float* b2 = W2 + H2 * H1; float* W3 = b2 + H2; float* b3 = W3 + H2;
            for (int o = 0; o < H1; ++o) { float s = b1[o]; for (int i = 0; i < I; ++i) s += W1[o * I + i] * z[i]; a1[o] = std::tanh (s); }
            for (int o = 0; o < H2; ++o) { float s = b2[o]; for (int i = 0; i < H1; ++i) s += W2[o * H1 + i] * a1[i]; a2[o] = std::tanh (s); }
            float s = b3[0]; for (int i = 0; i < H2; ++i) s += W3[i] * a2[i];
            const float p = 1.0f / (1.0f + std::exp (-s)), g = (p - row.y) * row.w * extraW[r] * lr;
            for (int i = 0; i < H2; ++i) d2[i] = g * W3[i] * (1 - a2[i] * a2[i]);
            for (int i = 0; i < H1; ++i) { float a = 0; for (int o = 0; o < H2; ++o) a += d2[o] * W2[o * H1 + i]; d1[i] = a * (1 - a1[i] * a1[i]); }
            for (int i = 0; i < H2; ++i) W3[i] -= g * a2[i]; b3[0] -= g;
            for (int o = 0; o < H2; ++o) { for (int i = 0; i < H1; ++i) W2[o * H1 + i] -= d2[o] * a1[i]; b2[o] -= d2[o]; }
            for (int o = 0; o < H1; ++o) { for (int i = 0; i < I; ++i) W1[o * I + i] -= d1[o] * z[i]; b1[o] -= d1[o]; }
        }
    }
    inline double f1Of (const std::vector<const data::Row*>& rows, const std::function<bool (const data::Row&)>& predict)
    {
        double tp = 0, fp = 0, fn = 0;
        for (auto* r : rows) { const bool p = predict (*r), t = r->y > 0.5f; tp += p && t; fp += p && ! t; fn += ! p && t; }
        return tp > 0 ? 2 * tp / (2 * tp + fp + fn) : 0.0;
    }

    // train one task. baseline(row) is the classical DSP decision on that row (the bar to beat). Deployed only if the
    // validation split holds enough REAL rows (annotated audio / user corrections) and the model beats the baseline
    // there by a margin without being worse on the synthetic validation rows (automatic regression rejection).
    inline TrainReport run (std::vector<data::Row> rows, data::Task task, const std::function<bool (const data::Row&)>& baseline,
                            Model& out, int minRealVal = 200, double margin = 0.02)
    {
        TrainReport rep;
        rows.erase (std::remove_if (rows.begin(), rows.end(), [task] (const data::Row& r) { return r.task != task || r.x.empty(); }), rows.end());
        data::dedup (rows);
        std::vector<const data::Row*> tr, va, vaReal, vaSyn;
        for (auto& r : rows) ((r.origin != data::Origin::Teacher && data::isValidation (r.source)) ? va : tr).push_back (&r);   // teacher labels never validate
        for (auto* r : va) (data::isReal (r->origin) ? vaReal : vaSyn).push_back (r);
        rep.train = (int) tr.size(); rep.val = (int) va.size(); rep.valReal = (int) vaReal.size();
        if (tr.size() < 50) { rep.why = "not enough training rows"; return rep; }
        Model m; m.nIn = (int) tr[0]->x.size();
        m.mean.assign ((size_t) m.nIn, 0.0f); m.scale.assign ((size_t) m.nIn, 1.0f);
        for (int i = 0; i < m.nIn; ++i)
        {
            double s = 0, s2 = 0; for (auto* r : tr) { s += r->x[(size_t) i]; s2 += (double) r->x[(size_t) i] * r->x[(size_t) i]; }
            const double mu = s / tr.size(), sd = std::sqrt (std::max (1e-12, s2 / tr.size() - mu * mu));
            m.mean[(size_t) i] = (float) mu; m.scale[(size_t) i] = (float) (1.0 / sd);
        }
        m.w.resize ((size_t) (m.h1 * m.nIn + m.h1 + m.h2 * m.h1 + m.h2 + m.h2 + 1));
        uint32_t seed = 7; for (auto& v : m.w) { seed = seed * 1664525u + 1013904223u; v = ((float) (seed >> 8) / 8388608.0f - 1.0f) * 0.5f; }
        double pos = 0; for (auto* r : tr) pos += r->y > 0.5f;
        std::vector<float> ew (tr.size());
        for (size_t i = 0; i < tr.size(); ++i) ew[i] = tr[i]->y > 0.5f ? (float) (tr.size() / std::max (1.0, 2 * pos)) : (float) (tr.size() / std::max (1.0, 2 * (tr.size() - pos)));
        for (int ep = 0; ep < 60; ++ep) sgdPass (m, tr, ew, 0.01f);
        // hard-example mining: misclassified rows count 3x for 30 more passes
        for (size_t i = 0; i < tr.size(); ++i) if ((m.raw (tr[i]->x.data()) >= 0.5f) != (tr[i]->y > 0.5f)) { ew[i] *= 3.0f; ++rep.hard; }
        for (int ep = 0; ep < 30; ++ep) sgdPass (m, tr, ew, 0.005f);
        // calibration (Platt) on the validation split
        if (! va.empty())
        {
            double a = 1, b = 0;
            for (int it = 0; it < 400; ++it)
            {
                double ga = 0, gb = 0;
                for (auto* r : va)
                {
                    const float p = std::clamp (m.raw (r->x.data()), 1.0e-6f, 1.0f - 1.0e-6f); const double lg = std::log (p / (1 - p));
                    const double q = 1 / (1 + std::exp (-(a * lg + b))); ga += (q - r->y) * lg; gb += q - r->y;
                }
                a -= 0.5 * ga / va.size(); b -= 0.5 * gb / va.size();
            }
            m.calA = (float) a; m.calB = (float) b;
            double ece = 0; for (int bin = 0; bin < 5; ++bin)
            {
                double n = 0, pq = 0, yy = 0;
                for (auto* r : va) { const float q = m.prob (r->x.data()); if ((int) std::min (4.0f, q * 5) == bin) { ++n; pq += q; yy += r->y; } }
                if (n > 0) ece += n / va.size() * std::abs (pq / n - yy / n);
            }
            rep.ece = ece;
        }
        auto pred = [&m] (const data::Row& r) { return m.prob (r.x.data()) >= 0.5f; };
        const auto& judge = vaReal.empty() ? vaSyn : vaReal;
        rep.f1 = f1Of (judge, pred); rep.f1Baseline = f1Of (judge, baseline);
        const double f1Syn = f1Of (vaSyn, pred), f1SynBase = f1Of (vaSyn, baseline);
        out = m;
        if ((int) vaReal.size() < minRealVal) { rep.why = "not deployed: only " + std::to_string (vaReal.size()) + " real validation rows (needs " + std::to_string (minRealVal) + ")"; return rep; }
        if (rep.f1 < rep.f1Baseline + margin) { rep.why = "rejected: does not beat the DSP baseline on real audio"; return rep; }
        if (f1Syn < f1SynBase - 0.01) { rep.why = "rejected: regression on the synthetic validation set"; return rep; }
        rep.deploy = true; rep.why = "deployable";
        return rep;
    }

    // active learning: the rows the model is least sure about (to be confirmed by the user or an annotator)
    inline std::vector<size_t> mostUncertain (const Model& m, const std::vector<data::Row>& rows, size_t k)
    {
        std::vector<std::pair<float, size_t>> u;
        for (size_t i = 0; i < rows.size(); ++i) if ((int) rows[i].x.size() == m.nIn) u.push_back ({ std::abs (m.prob (rows[i].x.data()) - 0.5f), i });
        std::sort (u.begin(), u.end());
        std::vector<size_t> out; for (size_t i = 0; i < std::min (k, u.size()); ++i) out.push_back (u[i].second);
        return out;
    }
}

// per-task feature extractors (shared by training and inference). Each returns a fixed-size feature vector.
namespace features
{
    // tempo: is the candidate tempo T right (vs its half / double)? grid fit of the onsets at T, T/2, 2T + energy cues
    inline std::vector<float> tempo (const std::vector<double>& onsets, double sr, double bpm)
    {
        auto fit = [&] (double b)
        {
            if (b <= 0 || onsets.size() < 4) return 0.0;
            const double per = 60.0 * sr / b; double s = 0;
            for (double o : onsets) { const double ph = std::fmod (o, per) / per; s += std::cos (6.283185307 * ph); }
            return std::abs (s) / onsets.size();
        };
        const double dens = onsets.size() > 1 ? (onsets.size() - 1) * sr / std::max (1.0, onsets.back() - onsets.front()) : 0.0;
        return { (float) fit (bpm), (float) fit (bpm * 0.5), (float) fit (bpm * 2.0), (float) (bpm / 120.0), (float) (dens * 60.0 / std::max (1.0, bpm)) };
    }
    // downbeat: features of one beat (relative low-band energy, onset strength, position in a 4-beat cycle)
    inline std::vector<float> downbeat (const float* mono, int len, double beatPos, double period, float sr)
    {
        auto e = [&] (double t0, double t1, bool low)
        {
            const int a = std::clamp ((int) (beatPos + t0), 1, len - 1), b = std::clamp ((int) (beatPos + t1), a + 1, len);
            double s = 0, lp = 0; const double k = 1.0 - std::exp (-6.283 * 150.0 / sr);
            for (int n = a; n < b; ++n) { lp += (mono[n] - lp) * k; const double v = low ? lp : mono[n]; s += v * v; }
            return 10 * std::log10 (s / (b - a) + 1e-12);
        };
        return { (float) (e (0, 0.1 * sr, true) - e (-0.1 * sr, 0, true)), (float) (e (0, 0.1 * sr, false) - e (-0.1 * sr, 0, false)),
                 (float) (e (0, period, true) - e (period, 2 * period, true)), (float) (e (0, period, false) - e (0, period, true)) };
    }
    // pitch: is the DSP f0 right (vs an octave error)? normalised autocorrelation at lag, lag / 2, 2 lag + centroid
    inline std::vector<float> pitch (const float* x, int n, float sr, float f0)
    {
        auto ac = [&] (double lag)
        {
            const int L = (int) lag; if (L < 2 || L * 2 >= n) return 0.0;
            double s = 0, e = 0; for (int i = 0; i + L < n; ++i) { s += x[i] * x[i + L]; e += x[i] * x[i]; }
            return s / std::max (1e-12, e);
        };
        const double lag = sr / std::max (20.0f, f0);
        double c = 0, t = 0; for (int i = 1; i < n; ++i) { const double d = x[i] - x[i - 1]; c += d * d; t += (double) x[i] * x[i]; }
        return { (float) ac (lag), (float) ac (lag * 0.5), (float) ac (lag * 2.0), (float) std::log2 (f0 / 220.0f), (float) std::log10 (c / std::max (1e-12, t) + 1e-9) };
    }
    // tone / noise of one frame: spectral flatness, peak prominence, zero-crossing rate, frame-to-frame correlation
    inline std::vector<float> toneNoise (const float* x, int n)
    {
        int z = 0; double e = 0, c = 0, pk = 0;
        for (int i = 1; i < n; ++i) { z += (x[i] >= 0) != (x[i - 1] >= 0); e += (double) x[i] * x[i]; pk = std::max (pk, (double) std::abs (x[i])); }
        const int h = n / 2; for (int i = 0; i < h; ++i) c += (double) x[i] * x[i + h];
        double best = 0; for (int L = 16; L < h; L += 3) { double s = 0; for (int i = 0; i + L < n; i += 2) s += (double) x[i] * x[i + L]; best = std::max (best, s / std::max (1e-12, e * 0.5)); }
        return { (float) z / n, (float) (pk / std::sqrt (e / n + 1e-12)), (float) (c / std::max (1e-12, e)), (float) best };
    }
}
} // namespace sg::ml
