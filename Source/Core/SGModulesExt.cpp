#include "SGStereoSource.h"
// =============================================================================
//  Spectra Grid - v2 modules: Modal, Spectral Filter + Rez,
//  Sampler, Resynth engine, FM3 (alias-free 3-operator FM)
// =============================================================================
#include <chrono>
#include "SGOscTools.h"
#include <thread>
#include "SGNodesExt.h"
#include "SGSysMem.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

//==============================================================================
// MODAL OSCILLATOR (resonator bank)
//==============================================================================
constexpr int kModes = 64;

const float* materialRatios (int m)
{
    static float tables[8][kModes];
    static bool init = [] {
        for (int k = 0; k < kModes; ++k)
        {
            const float n = (float) (k + 1);
            tables[0][k] = n;                                                        // string
            const float beta = k == 0 ? 4.7300f : (k == 1 ? 7.8532f : (k == 2 ? 10.9956f : (2.0f * n + 1.0f) * kPi * 0.5f));
            tables[1][k] = (beta / 4.7300f) * (beta / 4.7300f);                      // free beam
            tables[5][k] = 2.0f * n - 1.0f;                                          // tube (odd)
            tables[6][k] = k == 0 ? 1.0f : 1.0f + (float) k * (float) k * 3.0f / (1.0f + 0.03f * (float) k);   // marimba-like
            tables[7][k] = std::pow (n, 1.62f) * (1.0f + 0.02f * std::sin (n));       // glass
        }
        // square plate (m^2 + n^2), sorted unique
        std::vector<float> plate;
        for (int a = 1; a < 20; ++a) for (int b = a; b < 20; ++b) plate.push_back ((float) (a * a + b * b) / 2.0f);
        std::sort (plate.begin(), plate.end());
        plate.erase (std::unique (plate.begin(), plate.end()), plate.end());
        for (int k = 0; k < kModes; ++k) tables[2][k] = plate[(size_t) k];
        // circular membrane (Bessel zero ratios)
        static const float mem[] = { 1.0f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f, 3.600f, 3.652f, 4.060f, 4.154f, 4.601f,
                                     4.832f, 4.903f, 5.131f, 5.412f, 5.553f, 5.650f, 5.977f, 6.157f, 6.209f, 6.528f, 6.715f };
        for (int k = 0; k < kModes; ++k) tables[3][k] = k < 24 ? mem[k] : mem[23] + 0.33f * (float) (k - 23);
        // church bell partials
        static const float bell[] = { 0.5f, 1.0f, 1.183f, 1.506f, 2.0f, 2.514f, 2.662f, 3.011f, 4.166f, 5.433f, 6.796f, 8.215f };
        for (int k = 0; k < kModes; ++k) tables[4][k] = k < 12 ? bell[k] * 2.0f : bell[11] * 2.0f + 1.6f * (float) (k - 11);
        return true;
    }();
    (void) init;
    return tables[std::clamp (m, 0, 7)];
}

struct ModalNode : Node, DrawnWaveTarget
{
    // params: 0 Tune 1 Fine 2 Level 3 Material 4 Modes 5 Decay 6 Damping 7 Brightness 8 Inharm 9 Position
    //         10 Exciter 11 Hardness 12 Exciter Level 13 Stereo 14 Variation
    struct V
    {
        float re[kModes] {}, im[kModes] {}, cr[kModes] {}, ci[kModes] {}, g[kModes] {}, rnd[kModes] {};
        float prevGate = 0, exc = 0, lp = 0, burst = 0; int malletLeft = 0, malletLen = 1; bool bow = false;
        Rng rng;
        int drawnLeft = 0; double drawnPh = 0;
    };
    std::vector<V> vs;
    DrawnWave drawn;                                    // v27: Exciter "Drawn" strikes with the drawn shape
    static constexpr int kExDrawn = 5;
    explicit ModalNode (const NodeSpec& sp) : Node (sp) {}
    void setDrawnCycle (const std::vector<float>& cycle) override { drawn.setCycle (cycle); setParam (10, (float) kExDrawn); }
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "modalDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "modalDrawn"); }
    void prepare (float s) override
    {
        Node::prepare (s);
        vs.assign (kMaxVoices, V {});
        for (int i = 0; i < kMaxVoices; ++i) vs[(size_t) i].rng = Rng (31u + 977u * (uint32_t) i);
        (void) materialRatios (0);
    }
    void noteOn (int v, const VoiceInfo&) override
    {
        auto& s = vs[(size_t) v];
        for (int k = 0; k < kModes; ++k) s.rnd[k] = s.rng.nextBi();
    }
    void excite (V& s, float sampleRate, int type, float hard)
    {
        switch (type)
        {
            case 0: s.exc = 1.0f; break;
            case 1: s.malletLen = std::max (2, (int) ((0.4f + (1.0f - hard) * 8.0f) * 0.001f * sampleRate)); s.malletLeft = s.malletLen; break;
            case 2: s.burst = 1.0f; break;
            default: break;
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = vs[(size_t) c.voice];
        const int nm = std::clamp (pi (4), 1, kModes);
        const float* ratios = materialRatios (pi (3));
        const float f0 = pitchToFreq (SG_IN (0, 0)[0] + p (0) + p (1) * 0.01f);
        const float decay = clampf (SG_IN (3, 0)[0], 0.02f, 60.0f);
        const float damp = clampf (SG_IN (6, 0)[0], 0.0f, 1.0f);
        const float bright = clampf (SG_IN (5, 0)[0], -1.0f, 1.0f);
        const float pos = clampf (SG_IN (4, 0)[0], 0.0f, 1.0f);
        const float inh = p (8), var = p (14), stereo = p (13);
        const float expo = -1.6f + 0.8f * (bright + 1.0f);
        float sumSq = 0;
        for (int k = 0; k < nm; ++k)
        {
            float r = std::pow (ratios[k], 1.0f + inh * 0.12f) * (1.0f + var * s.rnd[k] * 0.012f);
            const float f = f0 * r;
            if (f >= c.sr * 0.45f || r <= 0.0f) { s.g[k] = 0; s.cr[k] = s.ci[k] = 0; continue; }
            const float t60 = decay / (1.0f + damp * 6.0f * (r - 1.0f) / std::max (1.0f, ratios[0]));
            const float rad = std::exp (-6.9078f / (std::max (t60, 0.005f) * c.sr));
            const float w = kTwoPi * f / c.sr;
            s.cr[k] = rad * std::cos (w); s.ci[k] = rad * std::sin (w);
            float a = std::pow (r, expo) * (0.08f + std::abs (std::sin (kPi * (float) (k + 1) * (0.07f + pos * 0.86f))));
            s.g[k] = a; sumSq += a * a;
        }
        const float norm = sumSq > 0 ? 0.12f / std::sqrt (sumSq) : 0.0f;
        for (int k = 0; k < nm; ++k) s.g[k] *= norm;
        for (int k = nm; k < kModes; ++k) s.g[k] = 0.0f;
        const int type = pi (10);
        const float hard = p (11), exLvl = p (12);
        const float lpA = 0.03f + 0.97f * hard * hard;
        for (int i = 0; i < c.n; ++i)
        {
            const float gt = SG_IN (2, 0)[i];
            if (gt > 0.0f && s.prevGate <= 0.0f)
            {
                excite (s, c.sr, type, hard);
                if (type == kExDrawn && drawn.ready()) { s.drawnLeft = std::max (2, (int) (c.sr / std::max (20.0f, f0))); s.drawnPh = 0.0; }
            }
            s.bow = gt > 0.0f && type == 3;
            s.prevGate = gt;
            float x = 0.0f;
            if (s.exc != 0.0f) { x += s.exc * 2.0f; s.exc = 0.0f; }
            if (s.malletLeft > 0)
            {
                const float t = 1.0f - (float) s.malletLeft / (float) s.malletLen;
                x += std::sin (kPi * t) * 0.07f; --s.malletLeft;
            }
            if (s.burst > 1.0e-4f) { x += s.rng.nextBi() * s.burst * 0.3f; s.burst *= 1.0f - 1.0f / ((2.0f + (1.0f - hard) * 30.0f) * 0.001f * c.sr); }
            if (s.bow) x += s.rng.nextBi() * 0.02f;
            if (s.drawnLeft > 0) { x += drawn.shape (s.drawnPh) * 0.25f; s.drawnPh += (double) f0 / c.sr; --s.drawnLeft; }
            s.lp += (x - s.lp) * lpA;
            float e = (s.lp + (SG_IN (1, 0)[i] + SG_IN (1, 1)[i]) * 0.01f) * exLvl;
            float l = 0, r = 0;
            for (int k = 0; k < nm; ++k)
            {
                const float re = s.re[k] * s.cr[k] - s.im[k] * s.ci[k] + e * s.g[k];
                const float im = s.re[k] * s.ci[k] + s.im[k] * s.cr[k];
                s.re[k] = re; s.im[k] = im;
                const float pan = stereo * ((k & 1) ? 1.0f : -1.0f);
                l += im * (1.0f - pan); r += im * (1.0f + pan);
            }
            SG_OUT (0, 0)[i] = fastTanh (l * p (2)) ; SG_OUT (0, 1)[i] = fastTanh (r * p (2));
        }
    }
};

//==============================================================================
// FM3 - alias-free 3 operator FM (phase / linear through-zero / exponential)
//==============================================================================
struct FM3Node : Node, DrawnWaveTarget
{
    // params: 0 Tune 1 Fine 2 Level 3 Note Reset 4 Algorithm 5 FM Type 6 Oversampling
    //         7..10 Op1 Ratio/Level/Feedback/Wave  11..14 Op2  15..18 Op3   (+ FM Amt / FM Mode)
    // decimation cascade (v16.3): one continuous half-band filter per stage (the old 4x path split the stream between two
    // filters, each seeing every other pair - that aliased); stage filters ~-120 dB
    struct V { double ph[3] {}; float prev[3][2] {}; HalfbandStage<40> d1; HalfbandStage<8> d2; HalfbandStage<6> d3; float prevSync = 0; BlepBuffer blep; };
    V st[kMaxVoices];
    FMSlot fm;
    DrawnWave drawn;                                    // v27: operator wave "Drawn"
    static constexpr int kDrawnWave = 6;
    explicit FM3Node (const NodeSpec& sp) : Node (sp) { fm.bind (sp); MinBlep::warm(); }
    void setDrawnCycle (const std::vector<float>& cycle) override { drawn.setCycle (cycle); setParam (10, (float) kDrawnWave); }   // Op1 plays it
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "fm3Drawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "fm3Drawn"); }
    void noteOn (int v, const VoiceInfo&) override
    {
        if (pi (3)) for (auto& p_ : st[v].ph) p_ = 0.0;
    }
    // modulation matrix [algorithm][carrier][modulator], carriers mask
    static bool modBy (int alg, int dst, int src) noexcept
    {
        switch (alg)
        {
            case 0: return (dst == 0 && src == 1) || (dst == 1 && src == 2);
            case 1: return dst == 0 && (src == 1 || src == 2);
            case 2: return (dst == 0 || dst == 1) && src == 2;
            case 3: return dst == 0 && src == 1;
            case 4: return dst == 1 && src == 2;
            case 6: return (dst == 0 && (src == 1 || src == 2)) || (dst == 1 && src == 2);
            default: return false;
        }
    }
    static bool isCarrier (int alg, int op) noexcept
    {
        switch (alg)
        {
            case 0: case 1: case 6: return op == 0;
            case 2: case 4: return op <= 1;
            case 3: return op == 0 || op == 2;
            default: return true;
        }
    }
    static inline float wave (int w, float ph, float dt) noexcept
    {
        switch (w)
        {
            case 0: return std::sin (ph * kTwoPi);
            case 1: return 1.0f - 4.0f * std::abs (ph - 0.5f);
            case 2: return 2.0f * ph - 1.0f - polyBlep (ph, dt);
            case 3: return (ph < 0.5f ? 1.0f : -1.0f) + polyBlep (ph, dt) - polyBlep (wrap01 (ph + 0.5f), dt);
            case 4: return ph < 0.5f ? std::sin (ph * kTwoPi) : 0.0f;
            default: return std::abs (std::sin (ph * kTwoPi)) * 2.0f - 1.0f;
        }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int alg = std::clamp (pi (4), 0, 6);
        const int type = pi (5);
        const int os = pi (6) == 0 ? 1 : (pi (6) == 1 ? 2 : (pi (6) == 2 ? 4 : 8));
        const float osr = c.sr * (float) os;
        float ratio[3], lvl[3], fb[3]; int wv[3];
        for (int o = 0; o < 3; ++o)
        {
            ratio[o] = p (7 + o * 4); lvl[o] = p (8 + o * 4); fb[o] = p (9 + o * 4); wv[o] = pi (10 + o * 4);
        }
        int numCar = 0; for (int o = 0; o < 3; ++o) if (isCarrier (alg, o)) ++numCar;
        const float carGain = 1.0f / std::sqrt ((float) std::max (1, numCar));
        const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        const bool haveDrawn = drawn.ready();
        auto opWave = [&] (int w, float ph, double f, double inc) noexcept
        {
            return (w == kDrawnWave && haveDrawn) ? drawn.read (ph, f, osr) : wave (std::min (w, 5), ph, (float) std::max (std::abs (inc), 1.0e-6));
        };
        for (int i = 0; i < c.n; ++i)
        {
            float base = pitchToFreq (SG_IN (0, 0)[i] + p (0) + p (1) * 0.01f);
            if (fmAmt != 0.0f) base = fmFreq (base, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
            const float l2 = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f), l3 = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float fbMod = SG_IN (4, 0)[i];
            const float lv[3] = { lvl[0], l2, l3 };
            // v27 hard sync: all operators restart at the edge's exact sub-sample time; the output jump this makes
            // (whole operator stack, old phases vs restarted ones) is band-limited with a minBLEP at the oversampled rate
            const float syn = SG_IN (1, 0)[i];
            if (syn > 0.0f && s.prevSync <= 0.0f)
            {
                const double a = std::clamp ((double) -s.prevSync / ((double) syn - (double) s.prevSync), 0.0, 1.0);
                auto stack = [&] (const double* phs) noexcept
                {
                    float y[3] = { 0, 0, 0 };
                    for (int o = 2; o >= 0; --o)
                    {
                        float m = 0.0f;
                        for (int src = o + 1; src < 3; ++src) if (modBy (alg, o, src)) m += y[src] * lv[src] * 2.0f;
                        const float fbk = clampf (fb[o] + (o == 0 ? fbMod : 0.0f), 0.0f, 1.0f);
                        const float self = fbk * 0.5f * (s.prev[o][0] + s.prev[o][1]);
                        const double inc = base * ratio[o] / osr;
                        const float phRead = type == 0 ? wrap01 ((float) phs[o] + m + self) : wrap01 ((float) phs[o] + self);
                        y[o] = opWave (wv[o], phRead, base * ratio[o], inc);
                    }
                    float sum = 0; for (int o = 0; o < 3; ++o) if (isCarrier (alg, o)) sum += y[o] * lv[o];
                    return sum * carGain;
                };
                double oldPh[3], zero[3] = { 0.0, 0.0, 0.0 };
                for (int o = 0; o < 3; ++o) { oldPh[o] = s.ph[o] - (1.0 - a) * base * ratio[o] / c.sr; oldPh[o] -= std::floor (oldPh[o]); }
                const float jump = stack (zero) - stack (oldPh);
                for (int o = 0; o < 3; ++o) { s.ph[o] = (1.0 - a) * base * ratio[o] / c.sr; s.ph[o] -= std::floor (s.ph[o]); }
                s.blep.addStep (jump, (1.0 - a) * (double) os);
            }
            s.prevSync = syn;
            float sub[8];
            for (int k = 0; k < os; ++k)
            {
                float y[3] = { 0, 0, 0 };
                for (int o = 2; o >= 0; --o)
                {
                    float m = 0.0f;
                    for (int src = o + 1; src < 3; ++src) if (modBy (alg, o, src)) m += y[src] * lv[src] * 2.0f;
                    const float fbk = clampf (fb[o] + (o == 0 ? fbMod : 0.0f), 0.0f, 1.0f);
                    const float self = fbk * 0.5f * (s.prev[o][0] + s.prev[o][1]);
                    const float f = base * ratio[o];
                    double inc = f / osr;
                    float phRead = (float) s.ph[o];
                    if (type == 0) phRead = wrap01 (phRead + m + self);                         // phase modulation (DX)
                    else if (type == 1) { inc *= 1.0 + 4.0 * (double) m; phRead = wrap01 (phRead + self); }   // linear through-zero FM
                    else { inc *= std::exp2 (clampf (4.0f * m, -8.0f, 8.0f)); phRead = wrap01 (phRead + self); } // exponential FM
                    y[o] = opWave (wv[o], phRead, f, inc);
                    s.prev[o][1] = s.prev[o][0]; s.prev[o][0] = y[o];
                    advancePhase (s.ph[o], inc);
                }
                float sum = 0;
                for (int o = 0; o < 3; ++o) if (isCarrier (alg, o)) sum += y[o] * lv[o];
                sub[k] = s.blep.process (sum * carGain);
            }
            float yOut;
            if (os == 1) yOut = sub[0];
            else if (os == 2) yOut = s.d1.down (sub[0], sub[1]);
            else if (os == 4) { const float a = s.d2.down (sub[0], sub[1]), b = s.d2.down (sub[2], sub[3]); yOut = s.d1.down (a, b); }
            else
            {
                float q[4]; for (int k = 0; k < 4; ++k) q[k] = s.d3.down (sub[2 * k], sub[2 * k + 1]);
                const float a = s.d2.down (q[0], q[1]), b = s.d2.down (q[2], q[3]);
                yOut = s.d1.down (a, b);
            }
            SG_OUT (0, 0)[i] = yOut * p (2);
        }
        copyToRight (out, 0, c.n);
    }
};

} // namespace

//==============================================================================
// SAMPLER
//==============================================================================
SamplerNode::SamplerNode (const NodeSpec& s) : Node (s)
{
    fm.bind (s);
    for (auto& h : vhead) h.store (-1.0f);
    holdVoices.resize (kMaxVoices);
    for (auto& h : grainView) h.store (-1.0f);
    spub.publish (std::make_unique<SliceTable>());
    markerPub.publish (std::make_unique<WarpMarkerSet>());
    for (size_t i = 0; i < s.ins.size(); ++i) if (s.ins[i].param == pSpeed) speedPort = (int) i;
    for (size_t i = 0; i < s.ins.size(); ++i) if (s.ins[i].param == pScan) scanPort = (int) i;
    sincTable.resize (512 * 8);
    for (int ph = 0; ph < 512; ++ph)
    {
        const float frac = (float) ph / 512.0f;
        float sum = 0;
        for (int t = 0; t < 8; ++t)
        {
            const float x = (float) (t - 3) - frac;
            const float sinc = std::abs (x) < 1e-6f ? 1.0f : std::sin (kPi * x) / (kPi * x);
            const float w = 0.42f + 0.5f * std::cos (kPi * x / 4.0f) + 0.08f * std::cos (2.0f * kPi * x / 4.0f);
            sincTable[(size_t) (ph * 8 + t)] = sinc * w; sum += sinc * w;
        }
        for (int t = 0; t < 8; ++t) sincTable[(size_t) (ph * 8 + t)] /= sum;
    }
    // demo sample (synthesized e-piano tone, C4) so the module plays out of the box; not saved in presets
    const int len = 48000 * 2;
    std::vector<float> l ((size_t) len), r ((size_t) len);
    const float f0 = 261.63f;
    for (int i = 0; i < len; ++i)
    {
        const float t = (float) i / 48000.0f;
        const float env = std::exp (-t * 1.6f) * (1.0f - std::exp (-t * 900.0f));
        const float mod = std::sin (kTwoPi * f0 * t) * 1.4f * std::exp (-t * 6.0f);
        const float y = std::sin (kTwoPi * f0 * t + mod) + 0.25f * std::sin (kTwoPi * f0 * 2.0f * t) * std::exp (-t * 3.0f)
                      + 0.08f * std::sin (kTwoPi * f0 * 7.03f * t) * std::exp (-t * 14.0f);
        l[(size_t) i] = y * env * 0.4f;
        r[(size_t) i] = l[(size_t) i] * (0.92f + 0.08f * std::sin (kTwoPi * 5.0f * t));
    }
    setSample (std::move (l), std::move (r), 48000.0f, "Demo e-piano");
}

void SamplerNode::prepare (float s) { Node::prepare (s); }

namespace { std::atomic<uint64_t> gSampleIds { 1 }; }

SamplerNode::~SamplerNode()
{
    const Node* expected = this;
    GranularNode::previewSolo.compare_exchange_strong (expected, nullptr);
    if (job) { job->cancel.store (true); if (job->th.joinable()) job->th.join(); }
}

void SamplerNode::startAnalysis()
{
    if (! uiData || uiData->length() < 64) return;
    job = std::make_unique<Job>();
    job->id = uiData->id;
    analysedId = uiData->id;
    wstate.store (1);
    auto src = uiData;                              // shared: the audio stays alive while the thread reads it
    Job* jb = job.get();
    jb->th = std::thread ([jb, src]
    {
        const float* l = src->ch[0].data();
        const float* r = src->ch[1].empty() ? l : src->ch[1].data();
        // warp + tempo analysis of up to 1 hour when the RAM allows it (about 2 MB per analysed second, at least 30 s)
        const double maxSec = sg::ramAllowedSeconds (2.0e6 * (src->ch[1].empty() ? 1.0 : 1.6) * std::max (1.0, (double) src->sampleRate / 48000.0), 30.0, 3600.0);
        // v60: a known file is loaded from the analysis cache (keyed by the audio content, so renames don't matter);
        // the tempo comes from the metadata or the file name when present, else from the detector (+ learned rules)
        const int alen = std::min (src->length(), (int) (maxSec * src->sampleRate));
        const double hint = src->metaTempo > 0.0 ? src->metaTempo : stretch::tempoFromName (src->name);
        std::string cachePath;
        if (! analysisCacheDir().empty())
        {
            char hex[40]; std::snprintf (hex, sizeof hex, "%016llx_%d", (unsigned long long) stretch::audioHash (l, r, alen, src->sampleRate), (int) std::lround (hint * 10.0));
            cachePath = analysisCacheDir() + "/" + hex + ".sga";
        }
        std::unique_ptr<stretch::Analysis> a;
        if (! cachePath.empty()) a = stretch::Analysis::load (cachePath);
        if (a == nullptr)
        {
            a = stretch::Analysis::analyze (l, r, src->length(), src->sampleRate, &jb->cancel, maxSec, true, hint);
            if (a && ! jb->cancel.load() && ! cachePath.empty()) a->save (cachePath);
        }
        if (a && ! jb->cancel.load() && hint <= 0.0 && a->beat.bpm > 0.0)
        {   // v29.24: a detected tempo outside 70 .. 180 BPM (older cached analyses could be slower than the BPM control's
            // range) is folded by octaves into it; the beat grid follows (half-way beats inserted / every other kept)
            auto& b = a->beat;
            while (b.bpm < 70.0)
            {
                b.bpm *= 2.0; b.period *= 0.5;
                std::vector<double> nb; for (size_t i = 0; i < b.beats.size(); ++i) { nb.push_back (b.beats[i]); if (i + 1 < b.beats.size()) nb.push_back (0.5 * (b.beats[i] + b.beats[i + 1])); }
                b.beats = std::move (nb);
            }
            while (b.bpm > 180.0)
            {
                b.bpm *= 0.5; b.period *= 2.0;
                std::vector<double> nb; for (size_t i = 0; i < b.beats.size(); i += 2) nb.push_back (b.beats[i]);
                b.beats = std::move (nb);
            }
        }
        if (a && ! jb->cancel.load())
        {
            auto w = std::make_unique<Warp>();
            a->name = src->name;
            w->a = std::move (a);
            w->players.resize (kMaxVoices);          // every engine voice has a frameless stretch player
            w->sampleId = src->id;
            // key, tuning and a note / key per transient (left channel; analysis thread only)
            if (! jb->cancel.load())
                w->keys = keydetect::analyse (l, std::min (src->length(), w->a->length), src->sampleRate, w->a->onsets);
            {   // v29.26 One Shot sustain point: after the attack peak, where the 10 ms envelope has fallen to half its peak
                // (at least 60 ms after the peak, at most 60 % into the sample)
                const int L = std::min (src->length(), w->a->length), W = std::max (16, (int) (0.01 * src->sampleRate));
                std::vector<float> env; for (int i0 = 0; i0 + W <= L; i0 += W) { double e = 0; for (int k = 0; k < W; ++k) { const float v = l[i0 + k]; e += v * v; } env.push_back ((float) std::sqrt (e / W)); }
                if (env.size() > 4)
                {
                    size_t pk = 0; for (size_t k = 0; k < env.size() / 2 + 1 && k < env.size(); ++k) if (env[k] > env[pk]) pk = k;
                    const size_t minK = pk + (size_t) std::ceil (0.06 * src->sampleRate / W), maxK = (size_t) (0.6 * env.size());
                    size_t k = std::min (minK, maxK);
                    while (k < maxK && env[k] > 0.5f * env[pk]) ++k;
                    w->sustainS = (double) k * W;
                }
                // v29.29 the shared OG Model (sines + noise + transients); the One Shot hold plays a frozen frame of it
                if (! jb->cancel.load()) w->og = ogmodel::get (l, r, L, src->sampleRate);
            }
            jb->result = std::move (w);
        }
        jb->done.store (true);
    });
}

void SamplerNode::collectGarbage()
{
    pub.collect();
    wpub.collect();
    markerPub.collect();
    if (job && job->done.load())
    {
        if (job->th.joinable()) job->th.join();
        if (job->result && uiData && job->result->sampleId == uiData->id)
        {
            auto info = std::make_shared<WarpInfo>();
            const auto& a = *job->result->a;
            info->beat = a.beat; info->onsets = a.onsets; info->onsetStrength = a.onsetStrength; info->groove = groove::detect (a.beat, a.onsets, a.onsetStrength); info->sineShare = a.sineEnergy; info->tracks = a.numTracks;
            info->analysedSeconds = a.length / (double) a.sampleRate; info->bytes = a.bytes(); info->sampleId = job->result->sampleId;
            info->keys = job->result->keys;
            uiWarpInfo = info;
            wpub.publish (std::move (job->result));
            wstate.store (2);
        }
        else if (wstate.load() == 1) wstate.store (0);
        job.reset();
    }
    spub.collect();
    const int sm = pi (pSliceMode);
    const bool want = pi (pWarp) >= 1 || wantAnalysis.load() || sm == 1 || sm == 2 || sm == 3;
    if (want && ! job && uiData && uiData->length() >= 64 && uiData->id != analysedId) startAnalysis();
    rebuildSlices();
}

// slices: equal parts, detected onsets or the beat grid, inside Start..End
void SamplerNode::rebuildSlices()
{
    const int mode = pi (pSliceMode), count = std::clamp (pi (pSlices), 1, 128);
    const uint64_t sid = uiData ? uiData->id : 0;
    const uint64_t ready = uiWarpInfo && uiWarpInfo->sampleId == sid ? 1 : 0;
    const float a = p (pStart), b = p (pEnd);
    uint64_t sig = sid * 1000003u ^ ((uint64_t) mode << 40) ^ ((uint64_t) count << 48) ^ (ready << 56)
                 ^ (uint64_t) (std::lround (a * 100000.0f)) * 31u ^ (uint64_t) (std::lround (b * 100000.0f)) * 131071u;
    if (sig == sliceSig && uiSliceTable != nullptr) return;
    sliceSig = sig;
    auto t = std::make_shared<SliceTable>();
    t->sampleId = sid; t->mode = mode;
    if (uiData && mode != 0 && uiData->length() > 64)
    {
        const double len = uiData->length() - 1;
        double s0 = std::min (a, b) * len, s1 = std::max (a, b) * len;
        if (s1 - s0 < 64) s1 = std::min (len, s0 + 64);
        t->end = s1;
        const double minGap = 0.045 * uiData->sampleRate;
        if (mode == 4 || ((mode == 1 || mode == 2 || mode == 3) && ! ready))
        {
            for (int k = 0; k < count; ++k) t->starts.push_back (std::round (s0 + (s1 - s0) * k / count));
        }
        else if (mode == 1)
        {
            // onsets: the strongest ones (up to Slices), at least 45 ms apart, the region start always begins slice 1
            std::vector<std::pair<double, double>> cand;      // strength, position
            const auto& on = uiWarpInfo->onsets;
            const auto& stg = uiWarpInfo->onsetStrength;
            for (size_t k = 0; k < on.size(); ++k)
                if (on[k] > s0 + minGap && on[k] < s1 - minGap) cand.push_back ({ k < stg.size() ? (double) stg[k] : 1.0, std::round (on[k]) });
            std::stable_sort (cand.begin(), cand.end(), [] (const auto& x, const auto& y) { return x.first > y.first; });
            // only real attacks: weak onsets (a kick's pitch drop, a tail) are below 40 % of the strongest
            double top = 0; for (size_t k = 0; k < on.size(); ++k) top = std::max (top, k < stg.size() ? (double) stg[k] : 1.0);
            cand.erase (std::remove_if (cand.begin(), cand.end(), [top] (const auto& c) { return c.first < 0.4 * top; }), cand.end());
            std::vector<double> pick { s0 };
            for (auto& c : cand)
            {
                bool ok = true;
                for (double q : pick) if (std::abs (q - c.second) < minGap) { ok = false; break; }
                if (ok) pick.push_back (c.second);
                if ((int) pick.size() >= count) break;
            }
            std::sort (pick.begin(), pick.end());
            t->starts = pick;
        }
        else
        {
            // beat grid: 1/16 or 1/8 notes from the detected tempo and first beat
            const auto& bt = uiWarpInfo->beat;
            const double step = bt.period > 0 ? bt.period / (mode == 2 ? 4.0 : 2.0) : (s1 - s0) / count;
            double x = bt.period > 0 ? bt.firstBeat : s0;
            while (x - step >= s0 - 1.0) x -= step;
            std::vector<double> pick;
            if (x > s0 + minGap * 0.5) pick.push_back (s0);
            for (; x < s1 - minGap * 0.5 && (int) pick.size() < count; x += step) if (x >= s0 - 1.0) pick.push_back (std::round (std::max (s0, x)));
            if (pick.empty()) pick.push_back (s0);
            t->starts = pick;
        }
        t->count = (int) t->starts.size();
    }
    uiSliceTable = t;
    spub.publish (std::make_unique<SliceTable> (*t));
}

// ---- root key: YIN on the loudest sustained part
void SamplerNode::detectPitch (SampleData& d)
{
    d.rootHz = 0; d.rootConfidence = 0;
    const int len = d.length();
    if (len < 4096) return;
    const float* l = d.ch[0].data();
    const float* r = d.ch[1].empty() ? l : d.ch[1].data();
    // window: after the attack, where the level is high
    const int W = 4096, hop = 1024;
    double best = 0; int bestPos = -1;
    for (int pos = 0; pos + W < len && pos < (int) (d.sampleRate * 20.0f); pos += hop)
    {
        double e = 0; for (int i = pos; i < pos + W; i += 4) { const double x = 0.5 * (l[i] + r[i]); e += x * x; }
        if (e > best) { best = e; bestPos = pos; }
    }
    if (bestPos < 0 || best < 1e-6) return;
    const int start = std::min (len - W - 1, bestPos + (int) (0.04f * d.sampleRate));
    const int pos = std::max (0, start);
    const int maxLag = std::min (W / 2, (int) (d.sampleRate / 30.0f)), minLag = std::max (2, (int) (d.sampleRate / 4200.0f));
    std::vector<double> x ((size_t) W), df ((size_t) maxLag + 2, 0.0);
    for (int i = 0; i < W; ++i) x[(size_t) i] = 0.5 * (l[pos + i] + r[pos + i]);
    const int N = W - maxLag - 1;
    for (int tau = 1; tau <= maxLag; ++tau)
    {
        double s = 0; for (int i = 0; i < N; ++i) { const double q = x[(size_t) i] - x[(size_t) (i + tau)]; s += q * q; }
        df[(size_t) tau] = s;
    }
    // cumulative mean normalized difference
    double run = 0; std::vector<double> cm ((size_t) maxLag + 2, 1.0);
    for (int tau = 1; tau <= maxLag; ++tau) { run += df[(size_t) tau]; cm[(size_t) tau] = run > 0 ? df[(size_t) tau] * tau / run : 1.0; }
    int tauB = -1;
    for (int tau = minLag; tau < maxLag; ++tau)
        if (cm[(size_t) tau] < 0.15) { while (tau + 1 < maxLag && cm[(size_t) tau + 1] < cm[(size_t) tau]) ++tau; tauB = tau; break; }
    if (tauB < 0) return;
    const double a0 = cm[(size_t) tauB - 1], a1 = cm[(size_t) tauB], a2 = cm[(size_t) tauB + 1];
    const double den = a0 - 2 * a1 + a2;
    const double t = tauB + (std::abs (den) > 1e-12 ? 0.5 * (a0 - a2) / den : 0.0);
    d.rootHz = (float) (d.sampleRate / t);
    d.rootConfidence = (float) std::clamp (1.0 - a1 * 4.0, 0.0, 1.0);
}

float SamplerNode::detectedRoot() const
{
    if (! uiData || uiData->rootHz <= 0.0f || uiData->rootConfidence < 0.3f) return -1.0f;
    return 69.0f + 12.0f * std::log2 (uiData->rootHz / 440.0f);
}

void SamplerNode::applyDetectedRoot()
{
    const float m = detectedRoot();
    if (m < 0.0f) return;
    const float root = std::round (m);
    setParam (pRoot, std::clamp (root, 0.0f, 127.0f));
    setParam (pFine, std::clamp (-(m - root) * 100.0f, -100.0f, 100.0f));      // play the sample in tune with the keys
}

bool SamplerNode::waitForAnalysis (int timeoutMs)
{
    wantAnalysis.store (true);
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count() < timeoutMs)
    {
        collectGarbage();
        if (wstate.load() == 2 && uiWarpInfo && uiData && uiWarpInfo->sampleId == uiData->id) return true;
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    }
    return false;
}

namespace
{
std::array<double, 5> samplerBell (float freq, float gain, float q, float sampleRate)
{
    const double a = std::pow (10.0, gain / 40.0);
    const double w = 2 * kPiD * std::clamp (double (freq), 20.0, sampleRate * 0.45) / sampleRate;
    const double alpha = std::sin (w) / (2 * std::max (0.1f, q));
    const double d = 1 + alpha / a, b1 = -2 * std::cos (w) / d;
    return { (1 + alpha * a) / d, b1, (1 - alpha * a) / d, b1, (1 - alpha / a) / d };
}

float samplerBellTick (float x, double* z, const std::array<double, 5>& b) noexcept
{
    const double y = b[0] * x + z[0];
    z[0] = b[1] * x - b[3] * y + z[1];
    z[1] = b[2] * x - b[4] * y;
    return static_cast<float> (y);
}
}

std::atomic<uint32_t> SamplerNode::previewBeatCount { 0 };
std::atomic<int64_t> SamplerNode::previewBeatAt[SamplerNode::kBeatRing] {};
std::atomic<int> SamplerNode::previewBeatBar[SamplerNode::kBeatRing] {};
std::atomic<uint32_t> SamplerNode::previewSync { 0 };
std::atomic<int64_t> SamplerNode::previewSyncAt { 0 };

void SamplerNode::processWarp (const Ctx& c, const float* const* in, float* const* out, const SampleData& sd)
{
    auto& s = st[c.voice];
    auto& pl = warp->players[(size_t) c.voice];
    const auto& A = *warp->a;
    const int len = std::min (sd.length(), A.length);
    const float* dl = sd.ch[0].data();
    const float* dr = sd.ch[1].empty() ? dl : sd.ch[1].data();
    double a = p (pStart), b = p (pEnd); if (b < a) std::swap (a, b);
    const double startS = std::min (a * len, (double) len - 2), endS = std::min ((double) len, std::max (startS + 2.0, b * len));
    double ls = p (pLoopStart), le = p (pLoopEnd); if (le < ls) std::swap (ls, le);
    stretch::Player::Settings set;
    set.startS = startS; set.endS = endS;
    set.loopS = std::clamp (ls * len, startS, endS); set.loopE = std::clamp (le * len, startS, endS);
    set.loopMode = (set.loopE - set.loopS > 16.0) ? pi (pLoop) : 0;
    set.xfade = (double) p (pXfade) * (set.loopE - set.loopS);
    bool rev = pi (pReverse) == 1 || (pi (pReverse) == 2 && s.randomReverse); const bool kt = pi (pKeyTrack) == 1;
    const double srRatio = (double) sd.sampleRate / (double) c.sr;
    const bool granularMode = pi (pWarp) == 2;
    // v29.26 One Shot (Spectral): the sample becomes a playable instrument - every key plays it spectrally pitched with
    // its formants kept (no chipmunk timbre), the attack untouched (transients on, 1:1 time), and while the key is held
    // the sound SUSTAINS: past the sustain point (found on the decay by the analysis) time slows to a crawl (a living
    // spectral freeze of that moment); on release it runs on at normal speed into the sample's own tail.
    const bool oneShot = pi (pWarp) == 3;
    const bool gFreeze = pi (pGrainFreeze) == 1;
    const float gSpray = p (pSpray), gPitchRand = p (pGrainPitchRand), gSpread = p (pSpread);
    const int gQuant = pi (pGrainQuant);
    const float rootP = p (pRoot), tune = p (pTune) + p (pFine) * 0.01f;
    const float atk = 1.0f / std::max (1.0f, p (pAttack) * 0.001f * c.sr);
    const float relK = 1.0f - std::exp (-4.6f / std::max (1.0f, p (pRelease) * 0.001f * c.sr));
    const float velAmt = p (pVel), level = p (pLevel);
    double sampleBpm = p (pBpm) > 0.5f ? (double) p (pBpm) : A.beat.bpm;
    const bool sync = pi (pSync) == 1 && sampleBpm > 1.0 && hostBpm > 1.0;
    const double tempoRatio = sync ? hostBpm / sampleBpm : 1.0;
    set.keepFormants = pi (pFormants) == 1;
    set.formantShift = std::clamp (p (pFormantShift), -24.0f, 24.0f);
    set.formantAmount = std::clamp (p (pFormantAmt), 0.0f, 1.0f);
    set.allowDirect = ! (std::abs (set.formantShift) > 1e-3f && set.formantAmount > 1e-3f);   // a formant shift needs the synthesis even at 1:1
    set.transients = std::clamp (p (pTransients), 0.0f, 1.0f);   // v20: the Transients knob works again (was forced to 0: attacks smeared, beats drifted up to 13 ms)
    // v29.12: the tempo is one stretch factor (speed x host BPM / sample BPM); the BPM estimate only sets that factor.
    // Warp markers take over only when they really move time - identity markers (placed on attacks, not dragged) used
    // to switch every sample into segment-by-segment marker playback (attacks lost their elastic handling).
    if (markers != nullptr && markers->moves && markers->sampleId == sd.id && markers->absS.size() > 2 && markers->absS.size() == markers->absT.size())
    {
        set.warpMarkerCount = (int) markers->absS.size();      // unlimited: the player reads the pre-built anchors
        set.warpSource = markers->absS.data();
        set.warpTarget = markers->absT.data();
    }
    set.outRate = c.sr;
    set.unitySpeed = srRatio; set.unityPitch = srRatio;
    // v29.28/29 Hold Point: 0 = automatic (the decay's half-level point), else anywhere in the sample (continuous: the
    // hold is a frozen frame of the shared OG Model)
    const float holdPt = std::clamp (p (pHoldPoint), 0.0f, 0.95f);
    const double autoSus = warp->sustainS > 0.0 ? warp->sustainS : startS + 0.3 * (endS - startS);
    const double sustainS = oneShot ? std::clamp (holdPt >= 0.01f ? (double) holdPt * len : autoSus, startS, endS - 2.0) : 0.0;
    if (oneShot)
    {
        set.loopMode = 0; set.warpMarkerCount = 0;
        if (std::abs (set.formantShift) < 1e-3f) { set.keepFormants = true; set.formantAmount = std::max (set.formantAmount, 0.85f); }
        set.transients = 1.0f;
    }
    float tl[stretch::Player::kTick], tr[stretch::Player::kTick];
    // v29.27/29 hybrid hold: past the sustain point the held note crossfades (150 ms) from the spectral player into the
    // OG Model frozen at that moment (steady, per-key formant-kept, Loom-style shaping); release fades back (250 ms)
    // into the player, which has crawled only a few ms meanwhile and plays the sample's own tail
    const ogmodel::Model* og = warp->og.get();
    const float holdAmt = oneShot && og != nullptr && og->frames > 0 ? std::clamp (p (pHoldResynth), 0.0f, 1.0f) : 0.0f;
    ogmodel::Settings hset;
    hset.transients = 0.0f;
    hset.shape.motion = std::clamp (p (pHoldMotion), 0.0f, 1.0f);
    hset.shape.tilt = std::clamp (p (pHoldTilt), -12.0f, 12.0f); hset.shape.oddEven = std::clamp (p (pHoldOddEven), -1.0f, 1.0f);
    hset.shape.stretch = std::clamp (p (pHoldStretch), -1.0f, 1.0f); hset.shape.maxPartials = std::clamp (pi (pHoldPartials), 8, ogmodel::kMaxSlots);
    auto& hv = holdVoices[(size_t) c.voice];
    const bool exitLoopOnRelease = pi (pLoopRel) == 1;
    const int loopMode = set.loopMode;
    const float bellGain = p (pBellGain);
    const bool bell = std::abs (bellGain) > 0.01f;
    const auto bellB = bell ? samplerBell (p (pBellFreq), bellGain, p (pBellQ), c.sr) : std::array<double, 5>{};
    int i = 0;
    while (i < c.n)
    {
        // gate edge at i
        const float g = SG_IN (1, 0)[i];
        if (g > 0.0f && s.prevGate <= 0.0f)
        {
            if (pi (pReverse) == 2) { s.directionRng = s.directionRng * 1664525u + 1013904223u; rev = s.randomReverse = (s.directionRng >> 31) != 0; }
            const double startMod = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f) * (len - 1);
            s.pos = rev ? endS - 1.0 : std::max (startS, startMod);
            if (set.loopMode > 0 && startAtLoop.load (std::memory_order_relaxed)) s.pos = rev ? set.loopE - 1 : set.loopS;
            s.dir = rev ? -1 : 1; s.playing = true; s.released = false;
            s.vel = c.vi ? c.vi->velocity : 1.0f;
            s.env = 0.0f;
            uiFocusVoice.store (c.voice, std::memory_order_relaxed);
            voiceWarp[c.voice] = false;              // (re)start the player below
            s.gOn = false;
            s.warpSpeed = -1;
            if (holdAmt > 0.0f) { hv.start (*og, sustainS, (uint32_t) c.voice * 7919u + (uint32_t) s.rng); holdMix[c.voice] = 0.0f; }
            s.bz[0][0] = s.bz[0][1] = s.bz[1][0] = s.bz[1][1] = 0;
            markPreviewSync (i);
        }
        if (g <= 0.0f && s.prevGate > 0.0f) s.released = true;
        s.prevGate = g;
        // the segment runs until the gate changes
        int j = i + 1;
        while (j < c.n && ((SG_IN (1, 0)[j] > 0.0f) == (g > 0.0f))) ++j;
        if (! s.playing) { for (int t = i; t < j; ++t) out[0][t] = out[1][t] = 0.0f; i = j; continue; }
        for (int chunk = i; chunk < j;)
        {
            int chunkEnd = std::min (j, chunk + stretch::Player::kTick);
            const float semis = clampf ((kt ? SG_IN (0, 0)[chunk] - rootP : 0.0f) + tune + SG_IN (3, 0)[chunk], -120.0f, 120.0f);
            const double pitch = std::exp2 ((double) semis / 12.0);
            double speed = (speedPort >= 0 ? (double) SG_IN (speedPort, 0)[chunk] : (double) p (pSpeed));
            speed = std::clamp (std::isfinite (speed) ? speed : 1.0, 0.01, 16.0);
            double targetSpeed = std::clamp (speed * (oneShot ? 1.0 : tempoRatio), 0.01, 16.0);
            if (oneShot && ! s.released && s.dir > 0 && s.pos >= sustainS) targetSpeed = std::max (0.01, 0.03 * speed);   // hold: crawl
            if (oneShot && s.dir < 0 && ! s.released && s.pos <= sustainS) targetSpeed = std::max (0.01, 0.03 * speed);
            if (s.warpSpeed < 0.0) s.warpSpeed = targetSpeed;
            speed = s.warpSpeed;
            double grainPitch = 1.0;
            if (granularMode)
            {
                // v58 Granular playback: the spectral player moves at the BPM knob's speed (Freeze = a living spectral freeze);
                // every grain (Density) jumps to the scanned position + Spray with a crossfade of Grain Size, may take a
                // new pitch (Grain Pitch Rand / Quant) and a new place in the stereo field (Spread)
                if (gFreeze) speed = 0.0;               // otherwise the BPM knob sets how fast the grains move through the sample
                if (! s.gOn) { s.gOn = true; s.gScanAcc = 0; s.gUntil = 0; s.gSemis = 0; s.gPan = s.gPanS = 0; }
                const double span = std::max (2.0, endS - startS);
                if (s.gUntil <= 0.0)
                {
                    const double interval = (double) c.sr / std::max (0.5f, p (pDensity));
                    s.gUntil += interval;
                    auto rnd = [&s] { s.rng = s.rng * 1664525u + 1013904223u; return (double) (s.rng >> 8) / 8388608.0 - 1.0; };
                    if (!pl.crossfading() && (gSpray > 0.001f || gPitchRand > 0.01f || gSpread > 0.001f))
                    {
                        double target = pl.position();
                        if (gSpray > 0.001f)
                        {
                            target += (double) gSpray * rnd() * 0.5 * span;
                            if (set.loopMode > 0 && set.loopE - set.loopS > 16.0) { const double L = set.loopE - set.loopS; target = set.loopS + std::fmod (std::fmod (target - set.loopS, L) + L, L); }
                            else target = std::clamp (target, startS, endS - 2.0);
                            // Avoid starting inside an attack when transient protection is enabled.
                            if (set.transients > 0.0f && s.dir > 0)
                            {
                                const auto after = std::upper_bound (A.onsets.begin(), A.onsets.end(), target);
                                if (after != A.onsets.begin())
                                {
                                    const double onset = *(after - 1);
                                    if (target - onset < 0.004 * A.sampleRate)
                                        target = std::max (set.loopMode > 0 ? set.loopS : startS, onset - 0.002 * A.sampleRate);
                                }
                            }
                        }
                        float r = gPitchRand * (float) rnd();
                        if (gQuant == 1) r = std::round (r);
                        else if (gQuant == 2) r = 12.0f * std::round (r / 12.0f);
                        else if (gQuant == 3) { const float c1 = 12.0f * std::round (r / 12.0f), c2 = 12.0f * std::round ((r - 7.0f) / 12.0f) + 7.0f; r = std::abs (c1 - r) <= std::abs (c2 - r) ? c1 : c2; }
                        s.gSemis = r;
                        s.gPan = gSpread * (float) rnd();
                        // a grain never cuts the previous one (that clicked at high Density / long Grain Size); a pitch
                        // change without Spray also crossfades in place instead of stepping
                        if (voiceWarp[c.voice] && (gSpray > 0.001f || gPitchRand > 0.01f))
                        {
                            // v66: the crossfade overlaps at most half of the grain interval (was 90 %): two engines run only
                            // half of the time, the grain change stays a smooth equal-power fade
                            const int xf = std::max (32, (int) std::min ((double) p (pGrainSize) * 0.001 * c.sr, 0.5 * interval));
                            pl.jumpCrossfade (A, gSpray > 0.001f ? target : pl.position(), xf);
                        }
                    }
                }
                chunkEnd = std::min (chunkEnd, chunk + std::max (1, int (std::ceil (s.gUntil))));
                s.gUntil -= chunkEnd - chunk;
                grainPitch = std::exp2 ((double) s.gSemis / 12.0);
                set.transients = speed < 0.05 ? 0.0f : set.transients;
            }
            const double speedMix = -std::expm1 (-(chunkEnd - chunk) / std::max (1.0, (oneShot ? 0.07 : 0.008) * c.sr));   // one shot: ~70 ms glide into / out of the hold
            s.warpSpeed += (targetSpeed - s.warpSpeed) * speedMix;
            if (std::abs (targetSpeed - s.warpSpeed) < 1e-5) s.warpSpeed = targetSpeed;
            set.speed = speed * srRatio; set.pitch = pitch * grainPitch * srRatio;
            if (! voiceWarp[c.voice]) { pl.reset (A, set, s.pos, s.dir); voiceWarp[c.voice] = true; }
            set.loopMode = exitLoopOnRelease && s.released ? 0 : loopMode;
            const double before = voiceWarp[c.voice] ? pl.position() : -1.0;
            bool alive = pl.render (A, set, tl, tr, chunkEnd - chunk, dl, dr, len);
            if (holdAmt > 0.0f)
            {
                const int nn = chunkEnd - chunk;
                const bool inHold = ! s.released && (s.dir > 0 ? s.pos >= sustainS : s.pos <= sustainS);
                const float target = inHold ? holdAmt : 0.0f;
                const float m0 = holdMix[c.voice];
                const float rate = (float) nn / (float) ((target > m0 ? 0.15 : 0.25) * c.sr);
                const float m1 = target > m0 ? std::min (target, m0 + rate) : std::max (target, m0 - rate);
                holdMix[c.voice] = m1;
                if (m0 > 1e-4f || m1 > 1e-4f)
                {
                    hset.rho = (float) pitch;
                    hset.formant = set.keepFormants ? set.formantAmount : 0.0f;
                    hset.formantShift = std::exp2 (set.formantShift / 12.0f);
                    hv.pos = sustainS;                                   // frozen
                    float hl[stretch::Player::kTick], hr[stretch::Player::kTick];
                    hv.render (*og, hset, hl, hr, nn, 0.0, c.sr);
                    for (int t = 0; t < nn; ++t)
                    {   // equal-power crossfade (the two are uncorrelated in phase)
                        const float x = m0 + (m1 - m0) * (float) t / (float) nn;
                        const float gp = std::cos (0.5f * (float) M_PI * x), gh = std::sin (0.5f * (float) M_PI * x);
                        tl[t] = tl[t] * gp + hl[t] * gh; tr[t] = tr[t] * gp + hr[t] * gh;
                    }
                    if (m1 > 1e-4f) alive = true;
                }
            }
            const double after = pl.position();
            if (set.loopMode == 1 && before >= 0.0 && s.dir > 0 && after < before - 16.0)
            {   // the loop wrapped inside this chunk: where (output samples) from the source distance to Loop End
                const double r = std::max (1e-6, (after - set.loopS + set.loopE - before) / std::max (1, chunkEnd - chunk));
                const double w = std::clamp ((set.loopE - before) / r, 0.0, (double) (chunkEnd - chunk - 1));
                markPreviewSync (chunk + (int) std::lround (w));
                trackBeats (A.beat, before, set.loopE, chunk, chunk + w);                       // v29.25 beats up to the wrap
                if (after > set.loopS) trackBeats (A.beat, set.loopS - 1e-6, after, chunk + w, chunkEnd);   // and after it
                else trackBeats (A.beat, set.loopS - 1e-6, set.loopS, chunk + w, chunk + w);
            }
            else if (before >= 0.0 && s.dir > 0 && after > before) trackBeats (A.beat, before, after, chunk, chunkEnd);
            for (int t = chunk; t < chunkEnd; ++t)
            {
                if (s.released) { s.env += (0.0f - s.env) * relK; if (s.env < 1.0e-4f) { s.playing = false; s.env = 0.0f; } }
                else s.env = std::min (1.0f, s.env + atk);
                const float vg = ((1.0f - velAmt) + velAmt * s.vel) * level * s.env;
                // v53 safety: the stretch output is never allowed far above full scale (a soft ceiling at +6 dBFS)
                auto guard = [] (float x) { const float ax = std::abs (x); return ax <= 1.0f ? x : std::copysign (1.0f + std::tanh (ax - 1.0f), x); };
                float left = guard (tl[t - chunk]) * vg, right = guard (tr[t - chunk]) * vg;
                if (granularMode && gSpread > 0.001f)
                {   // grain pan (smoothed over ~5 ms): equal-power balance
                    s.gPanS += (s.gPan - s.gPanS) * 0.005f;
                    const float gl = std::sqrt (0.5f * (1.0f - s.gPanS)) * 1.41421f, gr = std::sqrt (0.5f * (1.0f + s.gPanS)) * 1.41421f;
                    left *= std::min (1.0f, gl); right *= std::min (1.0f, gr);
                }
                out[0][t] = bell ? samplerBellTick (left, s.bz[0], bellB) : left;
                out[1][t] = bell ? samplerBellTick (right, s.bz[1], bellB) : right;
            }
            s.pos = pl.position(); s.dir = pl.direction();
            if (! alive) s.playing = false;
            chunk = chunkEnd;
        }
        i = j;
    }
    head.store ((float) (s.pos / (double) std::max (1, len - 1)), std::memory_order_relaxed);
}

float SamplerNode::readAt (const float* d, int len, double pos, int interp) const noexcept
{
    if (! (pos > -4.0 && pos < (double) len + 4.0)) return 0.0f;       // NaN / inf / far outside: silence, never a wild index
    const int i0 = (int) std::floor (pos);
    const float f = std::clamp ((float) (pos - i0), 0.0f, 1.0f);
    auto at = [&] (int i) { return (i >= 0 && i < len) ? d[i] : 0.0f; };
    if (interp == 0) return at (i0) + (at (i0 + 1) - at (i0)) * f;
    if (interp == 1)
    {
        const float y0 = at (i0 - 1), y1 = at (i0), y2 = at (i0 + 1), y3 = at (i0 + 2);
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }
    const float* k = sincTable.data() + (size_t) std::min (511, (int) (f * 512.0f)) * 8;
    float acc = 0;
    for (int t = 0; t < 8; ++t) acc += at (i0 - 3 + t) * k[t];
    return acc;
}

void SamplerNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    if (const auto* solo = GranularNode::previewSolo.load (std::memory_order_relaxed); solo != nullptr && solo != this)
    {   // v57: another sample player is being previewed in its editor
        for (size_t o = 0; o < spec.outs.size() * 2; ++o) std::fill (out[o], out[o] + c.n, 0.0f);
        return;
    }
    auto& s = st[c.voice];
    const SampleData* sd = sample;
    if (sd == nullptr || sd->length() < 4)
    {
        for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f);
        vhead[c.voice].store (-1.0f, std::memory_order_relaxed);
        return;
    }
    const int engine = std::clamp (pi (pEngine), 0, 2);
    const int sliceMode = pi (pSliceMode);
    const SliceTable* sl = (sliceMode != 0 && slices != nullptr && slices->sampleId == sd->id && slices->count > 0) ? slices : nullptr;
    if (engine == 0 && sl == nullptr && pi (pWarp) >= 1 && warp != nullptr && warp->a && warp->sampleId == sd->id && c.voice < (int) warp->players.size())
    {
        float* o[2] = { SG_OUT (0, 0), SG_OUT (0, 1) };
        processWarp (c, in, o, *sd);
        // (no FM in warp mode; Interp is replaced by the 16-tap sinc of the transparent 1:1 path)
        (void) in;
        vhead[c.voice].store (s.playing ? head.load (std::memory_order_relaxed) : -1.0f, std::memory_order_relaxed);
        return;
    }
    if (voiceWarp[c.voice] && warp != nullptr && c.voice < (int) warp->players.size()) { s.pos = warp->players[(size_t) c.voice].position(); voiceWarp[c.voice] = false; }
    // v29.25: the previewed sampler reports the beats its playhead crosses (the editor click follows the audio)
    const stretch::BeatInfo* beatSrc = (GranularNode::previewSolo.load (std::memory_order_relaxed) == this && warp != nullptr && warp->a
                                        && warp->sampleId == sd->id && warp->a->beat.period > 0.0) ? &warp->a->beat : nullptr;
    const int len = sd->length();
    const float* dl = sd->ch[0].data();
    const float* dr = sd->ch[1].empty() ? dl : sd->ch[1].data();
    double a = p (pStart), b = p (pEnd); if (b < a) std::swap (a, b);
    double startS = std::min (a * len, (double) len - 2), endS = std::min ((double) len, std::max (startS + 2.0, b * len));
    double ls = p (pLoopStart), le = p (pLoopEnd); if (le < ls) std::swap (ls, le);
    bool rev = pi (pReverse) == 1 || (pi (pReverse) == 2 && s.randomReverse); const bool kt = pi (pKeyTrack) == 1;
    const int interp = pi (pInterp);
    const float atk = 1.0f / std::max (1.0f, p (pAttack) * 0.001f * c.sr);
    const float relK = 1.0f - std::exp (-4.6f / std::max (1.0f, p (pRelease) * 0.001f * c.sr));
    const float rootP = p (pRoot), tune = p (pTune) + p (pFine) * 0.01f;
    const float velAmt = p (pVel);
    const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
    const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
    const double srRatio = (double) sd->sampleRate / (double) c.sr;
    const int character = std::clamp (pi (pCharacter), 0, 3);
    const bool exitLoopOnRelease = pi (pLoopRel) == 1;
    const float level = p (pLevel);

    // slices: this voice plays one slice (note - Slice Key), at its original pitch
    if (sl != nullptr && s.sliced) { startS = s.sliceS; endS = s.sliceE; }
    double loopS = std::clamp (ls * len, startS, endS), loopE = std::clamp (le * len, startS, endS);
    if (sl != nullptr && s.sliced) { loopS = startS; loopE = endS; }
    const int loopMode = (loopE - loopS > 16.0) ? pi (pLoop) : 0;
    // v29.20: the crossfade blends in material from before Loop Start; with less pre-roll than that (a loop from the
    // sample start) it read silence: the last part of every pass faded out. Limited to the available pre-roll.
    const double xf = std::min ((double) p (pXfade) * (loopE - loopS), loopS);

    // bell filter (RBJ peaking, per block)
    const float bf = p (pBellFreq), bgain = p (pBellGain), bq = p (pBellQ);
    const bool bell = std::abs (bgain) > 0.01f;
    const auto bellB = bell ? samplerBell (bf, bgain, bq, c.sr) : std::array<double, 5>{};
    // vintage repitch: a variable hardware clock (sample + hold), fixed bit depth
    const double hwRate = character == 1 ? 26040.0 : character == 2 ? 22050.0 : 0.0;
    const float qSteps = character == 1 ? 2048.0f : 128.0f;
    const float tapeLp = 1.0f - std::exp (-kTwoPi * 12500.0f / c.sr);
    auto rnd = [&s] { s.rng = s.rng * 1664525u + 1013904223u; return (float) (s.rng >> 8) * (1.0f / 16777216.0f); };
    // fragments / cycles
    const double grainLen = std::max (16.0, (double) p (pGrainSize) * 0.001 * c.sr);
    const double density = std::max (0.5f, p (pDensity));
    const double spray = p (pSpray), scan = p (pScan), spread = p (pSpread);
    const int cycN = std::clamp (pi (pCycles), 1, 16);
    double rootHz = 440.0 * std::exp2 ((rootP - 69.0) / 12.0);
    if (sd->rootHz > 0.0f && sd->rootConfidence >= 0.3f && std::abs (69.0 + 12.0 * std::log2 (sd->rootHz / 440.0) - rootP) < 0.6) rootHz = sd->rootHz;
    const double cycleLen = std::clamp ((double) sd->sampleRate / rootHz, 4.0, (double) len / 3.0);
    const double grainNorm = 1.0 / std::sqrt (std::max (1.0, density * grainLen / c.sr));

    for (int i = 0; i < c.n; ++i)
    {
        const float g = SG_IN (1, 0)[i];
        if (g > 0.0f && s.prevGate <= 0.0f)
        {
            if (pi (pReverse) == 2) { s.directionRng = s.directionRng * 1664525u + 1013904223u; rev = s.randomReverse = (s.directionRng >> 31) != 0; }
            const double startMod = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f) * (len - 1);
            s.sliced = false;
            if (sl != nullptr)
            {
                const int note = c.vi ? c.vi->note : 60;
                const int k = note - pi (pSliceKey);
                if (k < 0 || k >= sl->count) { s.playing = false; s.prevGate = g; SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = 0.0f; continue; }
                s.sliceS = sl->starts[(size_t) k];
                s.sliceE = k + 1 < sl->count ? sl->starts[(size_t) k + 1] : sl->end;
                s.sliced = true;
                startS = s.sliceS; endS = std::max (s.sliceS + 2.0, s.sliceE);
                loopS = startS; loopE = endS;
            }
            s.pos = rev ? endS - 1.0 : std::max (startS, s.sliced ? startS : startMod);
            if (! s.sliced && pi (pLoop) > 0 && startAtLoop.load (std::memory_order_relaxed)) s.pos = rev ? loopE - 1 : loopS;
            s.dir = rev ? -1 : 1; s.playing = true; s.released = false;
            s.vel = c.vi ? c.vi->velocity : 1.0f;
            uiFocusVoice.store (c.voice, std::memory_order_relaxed);
            s.scanPos = std::max (startS, startMod); s.gTimer = 0; s.cyc = 0; s.hwPhase = 1.0;
            markPreviewSync (i);
            for (auto& gr : s.g) gr.on = false;
            s.bz[0][0] = s.bz[0][1] = s.bz[1][0] = s.bz[1][1] = 0;
        }
        if (g <= 0.0f && s.prevGate > 0.0f) s.released = true;
        s.prevGate = g;
        if (! s.playing) { SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = 0.0f; continue; }

        const float semis = (kt && ! s.sliced ? SG_IN (0, 0)[i] - rootP : 0.0f) + tune + SG_IN (3, 0)[i];
        float rate = std::exp2 (semis / 12.0f);
        if (fmAmt != 0.0f) rate = fmFreq (rate, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
        float yl = 0, yr = 0;

        if (engine == 0)
        {
            // ---- Sample (repitch), with optional slices and vintage character
            double inc = (double) rate * srRatio * s.dir;
            if (character == 3)
            {
                s.wow += 0.55 / c.sr; s.flutter += 6.8 / c.sr;
                s.wow -= std::floor (s.wow); s.flutter -= std::floor (s.flutter);
                inc *= 1.0 + 0.0016 * std::sin (s.wow * kTwoPi) + 0.00055 * std::sin (s.flutter * kTwoPi);
            }
            if (hwRate > 0.0)
            {
                // the hardware's DAC clock runs at its rate times the pitch: new value at each tick, held in between
                s.hwPhase += hwRate * rate / c.sr;
                if (s.hwPhase >= 1.0)
                {
                    s.hwPhase -= std::floor (s.hwPhase);
                    const double grid = (double) sd->sampleRate / hwRate;
                    const double qp = std::floor (s.pos / grid) * grid;
                    s.hold[0] = std::round (readAt (dl, len, qp, 0) * qSteps) / qSteps;
                    s.hold[1] = std::round (readAt (dr, len, qp, 0) * qSteps) / qSteps;
                }
                yl = s.hold[0]; yr = s.hold[1];
            }
            else
            {
                yl = readAt (dl, len, s.pos, interp); yr = readAt (dr, len, s.pos, interp);
                const bool inLoop = loopMode == 1 && ! (exitLoopOnRelease && s.released);
                if (inLoop && xf > 1.0 && s.dir > 0 && s.pos > loopE - xf)
                {
                    const float t = (float) ((s.pos - (loopE - xf)) / xf);
                    const double alt = s.pos - (loopE - loopS);
                    const float ga = std::cos (t * kPi * 0.5f), gb = std::sin (t * kPi * 0.5f);
                    yl = yl * ga + readAt (dl, len, alt, interp) * gb;
                    yr = yr * ga + readAt (dr, len, alt, interp) * gb;
                }
            }
            if (character == 3)
            {
                yl = std::tanh (1.25f * yl) * 0.82f; yr = std::tanh (1.25f * yr) * 0.82f;
                s.lp[0] += (yl - s.lp[0]) * tapeLp; s.lp[1] += (yr - s.lp[1]) * tapeLp;
                yl = s.lp[0]; yr = s.lp[1];
            }
            const double posPrev = s.pos;
            s.pos += inc;
            const bool looping = loopMode != 0 && ! (exitLoopOnRelease && s.released);     // release: leave the loop, play to the end
            if (beatSrc != nullptr && s.dir > 0 && s.pos > posPrev && s.pos < loopE) trackBeats (*beatSrc, posPrev, s.pos, i, i + 1);   // v29.25
            if (looping && loopMode == 1)
            {
                if (s.dir > 0 && s.pos >= loopE) { s.pos -= (loopE - loopS); markPreviewSync (i + 1); if (beatSrc) trackBeats (*beatSrc, loopS - 1e-6, s.pos, i + 1, i + 1); }
                else if (s.dir < 0 && s.pos < loopS) { s.pos += (loopE - loopS); markPreviewSync (i + 1); }
            }
            else if (looping && loopMode == 2)
            {
                if (s.pos >= loopE) { s.pos = loopE - (s.pos - loopE); s.dir = -s.dir; }
                else if (s.pos < loopS && (s.dir < 0 || rev)) { s.pos = loopS + (loopS - s.pos); s.dir = -s.dir; }
            }
            else if (loopMode != 0 && s.dir < 0 && ! rev) s.dir = 1;              // left a ping-pong loop: carry on forwards
            if (s.pos >= endS || s.pos < startS)
            {
                if (! looping) s.playing = false;
                else s.pos = std::clamp (s.pos, startS, endS - 1.0);
            }
        }
        else if (engine == 1)
        {
            // ---- Fragments: granular playback, time and pitch independent
            s.scanPos += (scanPort >= 0 ? SG_IN (scanPort, 0)[i] : scan) * srRatio;
            if (s.scanPos >= endS) s.scanPos = startS + std::fmod (s.scanPos - startS, std::max (1.0, endS - startS));
            if (s.scanPos < startS) s.scanPos = endS - std::fmod (startS - s.scanPos, std::max (1.0, endS - startS));
            s.gTimer -= 1.0;
            if (s.gTimer <= 0.0 && ! s.released)
            {
                s.gTimer += c.sr / density * (0.7 + 0.6 * rnd());
                for (auto& gr : s.g)
                    if (! gr.on)
                    {
                        const double jitter = (rnd() - 0.5) * spray * (endS - startS) * 0.5;
                        const double gsem = (rnd() - 0.5) * 2.0 * spread * 0.35;
                        gr.inc = (double) rate * std::exp2 (gsem / 12.0) * srRatio * (rev ? -1.0 : 1.0);
                        gr.len = (int) grainLen;
                        const double span = gr.len * std::abs (gr.inc);
                        gr.pos = std::clamp (s.scanPos + jitter, startS, std::max (startS, endS - (rev ? 0.0 : span) - 2.0));
                        if (rev) gr.pos = std::max (gr.pos, startS + span + 2.0);
                        gr.age = 0;
                        const float pan = (rnd() - 0.5f) * 2.0f * (float) spread;
                        gr.gl = std::cos ((pan + 1.0f) * kPi * 0.25f) * 1.4142f; gr.gr = std::sin ((pan + 1.0f) * kPi * 0.25f) * 1.4142f;
                        gr.on = true;
                        break;
                    }
            }
            int alive = 0;
            for (auto& gr : s.g)
            {
                if (! gr.on) continue;
                const float w = 0.5f - 0.5f * std::cos (kTwoPi * (float) gr.age / (float) gr.len);
                yl += readAt (dl, len, gr.pos, interp) * w * gr.gl;
                yr += readAt (dr, len, gr.pos, interp) * w * gr.gr;
                gr.pos += gr.inc;
                if (++gr.age >= gr.len || gr.pos >= len - 2 || gr.pos < 1) gr.on = false;
                ++alive;
            }
            yl *= (float) grainNorm; yr *= (float) grainNorm;
            s.pos = s.scanPos;
            if (s.released && alive == 0 && s.env < 1.0e-3f) s.playing = false;
        }
        else
        {
            // ---- Cycles: a single cycle (or N) of the sample as an oscillator; Scan moves through the sample
            const double win = cycleLen * cycN;
            s.scanPos += (scanPort >= 0 ? SG_IN (scanPort, 0)[i] : scan) * srRatio;
            const double lo = startS + win, hi = std::max (lo + 1.0, endS - win - 2.0);
            if (s.scanPos > hi) s.scanPos = lo + std::fmod (s.scanPos - lo, std::max (1.0, hi - lo));
            if (s.scanPos < lo) s.scanPos = lo;
            const double f = 440.0 * std::exp2 (((kt ? SG_IN (0, 0)[i] : 60.0f) + tune + SG_IN (3, 0)[i] - 69.0) / 12.0) * (rate / std::exp2 (semis / 12.0f));
            s.cyc += f / (cycN * (double) c.sr);
            s.cyc -= std::floor (s.cyc);
            // two overlapping windows, crossfaded: the loop point never clicks
            const double ph = s.cyc;
            const double p0 = s.scanPos + ph * win, p1 = s.scanPos + (ph - 1.0) * win;
            const float w1 = (float) ph, w0 = 1.0f - w1;
            yl = readAt (dl, len, p0, 1) * w0 + readAt (dl, len, p1, 1) * w1;
            yr = readAt (dr, len, p0, 1) * w0 + readAt (dr, len, p1, 1) * w1;
            s.pos = p0;
        }

        // envelope
        if (s.released) { s.env += (0.0f - s.env) * relK; if (s.env < 1.0e-4f) { s.playing = false; s.env = 0.0f; } }
        else s.env = std::min (1.0f, s.env + atk);
        const float vg = (1.0f - velAmt) + velAmt * s.vel;
        float ol = yl * s.env * vg * level, orr = yr * s.env * vg * level;
        if (bell)
        {
            ol = samplerBellTick (ol, s.bz[0], bellB);
            orr = samplerBellTick (orr, s.bz[1], bellB);
        }
        SG_OUT (0, 0)[i] = ol;
        SG_OUT (0, 1)[i] = orr;
    }
    const float hp = (float) (s.pos / (double) (len - 1));
    head.store (hp, std::memory_order_relaxed);
    vhead[c.voice].store (s.playing ? hp : -1.0f, std::memory_order_relaxed);
    if (engine == 1 && s.playing)
    {
        int k = 0;
        for (auto& gr : s.g) if (gr.on && k < kGrainView) grainView[k++].store ((float) (gr.pos / (double) (len - 1)), std::memory_order_relaxed);
        for (; k < kGrainView; ++k) grainView[k].store (-1.0f, std::memory_order_relaxed);
    }
}

void SamplerNode::setSample (std::vector<float> l, std::vector<float> r, float sampleRate, const std::string& name)
{
    auto d = std::make_shared<SampleData>();
    d->ch[0] = std::move (l); d->ch[1] = std::move (r); d->sampleRate = sampleRate; d->name = name;
    d->id = gSampleIds.fetch_add (1);
    detectPitch (*d);
    if (job) job->cancel.store (true);           // an analysis of the previous audio is now useless
    uiWarpInfo.reset(); wstate.store (0);
    uiData = d;
    pub.publish (std::make_unique<SampleData> (*d));
    uiMarkers.clear();
    auto emptyMarkers = std::make_unique<WarpMarkerSet>(); emptyMarkers->sampleId = d->id;
    markerPub.publish (std::move (emptyMarkers));
}

void SamplerNode::setWarpMarkers (std::vector<WarpMarker> m)
{
    if (uiData == nullptr) return;
    for (auto& v : m) { v.source = std::clamp (v.source, 0.0f, 1.0f); v.target = std::clamp (v.target, 0.0f, 1.0f); }
    std::sort (m.begin(), m.end(), [] (const auto& a, const auto& b) { return a.source < b.source; });
    uiMarkers = std::move (m);
    auto set = std::make_unique<WarpMarkerSet>(); set->sampleId = uiData->id; set->items = uiMarkers;
    if (! uiMarkers.empty())
    {
        const double last = (double) std::max (2, uiData->length());
        set->absS.reserve (uiMarkers.size() + 2); set->absT.reserve (uiMarkers.size() + 2);
        set->absS.push_back (0.0); set->absT.push_back (0.0);
        for (const auto& mk : uiMarkers)
        {
            const double src = (double) mk.source * last, dst = (double) mk.target * last;
            if (src <= set->absS.back() + 1.0 || dst <= set->absT.back() + 1.0 || src >= last - 1.0 || dst >= last - 1.0) continue;
            set->absS.push_back (src); set->absT.push_back (dst);
            if (std::abs (src - dst) > 1.0) set->moves = true;
        }
        set->absS.push_back (last); set->absT.push_back (last);
    }
    markerPub.publish (std::move (set));
}

bool SamplerNode::applyGroove (double newSwing, bool quantize)
{
    if (uiData == nullptr || uiWarpInfo == nullptr || ! uiWarpInfo->groove.ok) return false;
    const auto mk = groove::reswing (uiWarpInfo->groove, uiWarpInfo->beat, uiWarpInfo->onsets, newSwing, quantize);
    const double last = (double) std::max (2, uiData->length());
    std::vector<WarpMarker> m;
    for (const auto& k : mk) m.push_back ({ (float) (k.source / last), (float) (k.target / last) });
    setWarpMarkers (std::move (m));
    return true;
}

void SamplerNode::saveExtra (ExtraData& d) const
{
    if (! uiMarkers.empty())
    {
        for (const auto& m : uiMarkers) { d.arrays["warpMarkerSource"].push_back (m.source); d.arrays["warpMarkerTarget"].push_back (m.target); }
    }
    if (! uiData || uiData->length() == 0 || uiData->name == "Demo e-piano") return;
    const size_t n = std::min ((size_t) uiData->length(), (size_t) (uiData->sampleRate * 60.0f));
    d.arrays["sampleL"].assign (uiData->ch[0].begin(), uiData->ch[0].begin() + (long) n);
    if (! uiData->ch[1].empty()) d.arrays["sampleR"].assign (uiData->ch[1].begin(), uiData->ch[1].begin() + (long) n);
    d.arrays["sampleRate"] = { uiData->sampleRate };
    d.strings["sampleName"] = uiData->name;
}

void SamplerNode::loadExtra (const ExtraData& d)
{
    auto l = d.arrays.find ("sampleL");
    if (l != d.arrays.end())
    {
        auto r = d.arrays.find ("sampleR"); auto sr_ = d.arrays.find ("sampleRate"); auto nm = d.strings.find ("sampleName");
        setSample (l->second, r != d.arrays.end() ? r->second : l->second,
                   sr_ != d.arrays.end() && ! sr_->second.empty() ? sr_->second[0] : 48000.0f, nm != d.strings.end() ? nm->second : "Sample");
    }
    auto src = d.arrays.find ("warpMarkerSource"), dst = d.arrays.find ("warpMarkerTarget");
    if (src != d.arrays.end() && dst != d.arrays.end())
    {
        std::vector<WarpMarker> m;
        for (size_t i = 0; i < std::min (src->second.size(), dst->second.size()); ++i) m.push_back ({ src->second[i], dst->second[i] });
        setWarpMarkers (std::move (m));
    }
}

//==============================================================================
// RESYNTH ENGINE (harmonic and noise resynthesis)
//==============================================================================
std::unique_ptr<ResynthData> ResynthData::analyze (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right)
{
    auto d = std::make_unique<ResynthData>();
    sgstereo::prepare (mono, right, d->left, d->right);
    d->name = name;
    d->sampleRate = sampleRate;
    constexpr int N = 4096, hop = 512;
    const int len = (int) mono.size();
    d->duration = (float) len / sampleRate;
    d->frameRate = sampleRate / (float) hop;
    const int frames = std::max (1, (len - N) / hop + 1);
    d->numFrames = frames;
    d->harm.assign ((size_t) frames * H, 0.0f);
    d->env.assign ((size_t) frames * E, 0.0f);
    d->noise.assign ((size_t) frames * B, 0.0f);
    d->spec.assign ((size_t) frames * S, 0.0f);
    d->f0.assign ((size_t) frames, 110.0f);
    d->pr.assign ((size_t) frames * P, 0.0f);
    d->pa.assign ((size_t) frames * P, 0.0f);
    float slotHz[P] {}; bool slotOn[P] {};
    std::vector<float> win (N), mag (N / 2 + 1);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (kTwoPi * (float) i / (float) N);
    std::vector<std::complex<float>> buf (N);
    const auto& fft = FFT::get (N);
    const float binHz = sampleRate / (float) N;
    auto magAt = [&] (float hz) { const float b = hz / binHz; const int i = (int) b; if (i < 1 || i >= N / 2 - 1) return 0.0f; const float f = b - (float) i; return mag[(size_t) i] * (1 - f) + mag[(size_t) i + 1] * f; };
    std::vector<float> energy ((size_t) frames, 0.0f);
    for (int fr = 0; fr < frames; ++fr)
    {
        const int off = fr * hop;
        for (int i = 0; i < N; ++i) buf[(size_t) i] = { (off + i < len ? mono[(size_t) (off + i)] : 0.0f) * win[(size_t) i], 0.0f };
        if (d->left.empty()) fft.perform (buf.data(), false);
        else d->fieldStereo.measure (fr, frames, off, N, sampleRate, win.data(), d->left, d->right, mag.data(), 4.f / N);
        float e = 0;
        for (int k = 0; k <= N / 2; ++k) { if (d->left.empty()) mag[(size_t) k] = std::abs (buf[(size_t) k]) * (4.0f / (float) N); e += mag[(size_t) k] * mag[(size_t) k]; }
        energy[(size_t) fr] = e;
        // fundamental: weighted subharmonic summation over up to 30 harmonics (robust against strong formants)
        float bestF = 110.0f, best = -1.0f;
        for (int cIdx = 0; cIdx < 280; ++cIdx)
        {
            const float f = 45.0f * std::pow (2.0f, (float) cIdx / 48.0f);
            if (f > 1500.0f) break;
            const int H2 = std::clamp ((int) (5000.0f / f), 3, 30);
            float sc = 0, w = 1.0f;
            for (int h = 1; h <= H2; ++h, w *= 0.9f) sc += w * std::sqrt (magAt (f * (float) h));
            sc -= 0.4f * std::sqrt (magAt (f * 0.5f)) + 0.2f * std::sqrt (magAt (f * 1.5f));
            if (sc > best * 1.0001f) { best = sc; bestF = f; }
        }
        // refine: fine search (+-3 %, 0.1 % steps) maximizing the same harmonic score
        {
            const float coarse = bestF;
            float fb = coarse, sb = -1.0f;
            for (int j = -30; j <= 30; ++j)
            {
                const float f = coarse * (1.0f + 0.001f * (float) j);
                const int H2 = std::clamp ((int) (5000.0f / f), 3, 30);
                float sc = 0, w = 1.0f;
                for (int h = 1; h <= H2; ++h, w *= 0.9f) sc += w * std::sqrt (magAt (f * (float) h));
                if (sc > sb) { sb = sc; fb = f; }
            }
            bestF = fb;
        }
        d->f0[(size_t) fr] = bestF;
        // harmonics: peak search around h*f0
        float* hp = &d->harm[(size_t) fr * H];
        for (int h = 1; h <= H; ++h)
        {
            const float hz = bestF * (float) h;
            if (hz >= sampleRate * 0.48f) break;
            const int c0 = std::max (1, (int) ((hz - bestF * 0.3f) / binHz)), c1 = std::min (N / 2 - 1, (int) ((hz + bestF * 0.3f) / binHz) + 1);
            float m = 0; for (int k = c0; k <= c1; ++k) m = std::max (m, mag[(size_t) k]);
            hp[h - 1] = m;
        }
        // spectral envelope (interpolated harmonic peaks on a log grid)
        float* ep = &d->env[(size_t) fr * E];
        for (int e2 = 0; e2 < E; ++e2)
        {
            const float hz = envFreq (e2);
            const float hIdx = hz / bestF;
            const int h0 = (int) std::floor (hIdx);
            const float t = hIdx - (float) h0;
            const float a0 = h0 >= 1 && h0 <= H ? hp[h0 - 1] : (h0 < 1 ? hp[0] : 0.0f);
            const float a1 = h0 + 1 <= H ? hp[h0] : 0.0f;
            ep[e2] = a0 + (a1 - a0) * t;
        }
        // residual noise per band: median-ish (lower average) of non-harmonic bins
        float* np = &d->noise[(size_t) fr * B];
        for (int b2 = 0; b2 < B; ++b2)
        {
            const float lo = bandFreq (b2) / 1.26f, hi = bandFreq (b2) * 1.26f;
            float sum = 0; int cnt = 0;
            for (int k = std::max (1, (int) (lo / binHz)); k <= std::min (N / 2, (int) (hi / binHz)); ++k)
            {
                const float hz = (float) k * binHz;
                const float hRel = hz / bestF;
                if (std::abs (hRel - std::round (hRel)) * bestF < 2.5f * binHz) continue;   // skip harmonic bins
                sum += mag[(size_t) k] * mag[(size_t) k]; ++cnt;
            }
            np[b2] = cnt ? std::sqrt (sum / (float) cnt) : 0.0f;
        }
        // sinusoidal peaks + partial tracking (for inharmonic "Partials" resynthesis)
        {
            float mx = 0; for (int k = 2; k < N / 2 - 2; ++k) mx = std::max (mx, mag[(size_t) k]);
            const float thr = std::max (1.0e-5f, mx * 0.001f);     // -60 dB
            struct Pk { float hz, a; };
            Pk pk[256]; int np2 = 0;
            for (int k = 2; k < N / 2 - 2 && np2 < 256; ++k)
            {
                const float a = mag[(size_t) k - 1], b = mag[(size_t) k], c2 = mag[(size_t) k + 1];
                if (b < thr || b < a || b <= c2) continue;
                const float den = a - 2.0f * b + c2;
                const float binOffset = std::abs (den) > 1e-12f ? clampf (0.5f * (a - c2) / den, -0.5f, 0.5f) : 0.0f;
                pk[np2++] = { ((float) k + binOffset) * binHz, b - 0.25f * (a - c2) * binOffset };
            }
            std::sort (pk, pk + np2, [] (const Pk& x, const Pk& y) { return x.a > y.a; });
            np2 = std::min (np2, P);
            bool taken[P] {};
            float* PR = &d->pr[(size_t) fr * P]; float* PA = &d->pa[(size_t) fr * P];
            for (int q = 0; q < np2; ++q)
            {
                int bestIndex = -1; float bestD = 0.03f;
                for (int sl = 0; sl < P; ++sl)
                    if (slotOn[sl] && ! taken[sl]) { const float dd = std::abs (pk[q].hz / slotHz[sl] - 1.0f); if (dd < bestD) { bestD = dd; bestIndex = sl; } }
                if (bestIndex < 0)
                    for (int sl = 0; sl < P; ++sl) if (! slotOn[sl] && ! taken[sl]) { bestIndex = sl; break; }
                if (bestIndex < 0) continue;
                taken[bestIndex] = true;
                slotHz[bestIndex] = pk[q].hz;
                PR[bestIndex] = pk[q].hz; PA[bestIndex] = pk[q].a;
            }
            for (int sl = 0; sl < P; ++sl) { slotOn[sl] = taken[sl]; if (! taken[sl]) PR[sl] = slotHz[sl]; }
        }
        // display spectrogram
        float* sp = &d->spec[(size_t) fr * S];
        for (int s2 = 0; s2 < S; ++s2) sp[s2] = clampf ((gainToDb (magAt (specFreq (s2))) + 84.0f) / 84.0f, 0.0f, 1.0f);
    }
    // root pitch: median f0 of frames with significant energy
    float maxE = 0; for (float e : energy) maxE = std::max (maxE, e);
    std::vector<float> voiced;
    for (int fr = 0; fr < frames; ++fr) if (energy[(size_t) fr] > maxE * 0.05f) voiced.push_back (d->f0[(size_t) fr]);
    if (! voiced.empty())
    {
        std::nth_element (voiced.begin(), voiced.begin() + (long) voiced.size() / 2, voiced.end());
        d->rootPitch = freqToPitch (voiced[voiced.size() / 2]);
    }
    {
        const float rootHz = pitchToFreq (d->rootPitch);
        for (auto& v : d->pr) v = v > 0.0f ? v / rootHz : 0.0f;    // store partial frequencies as ratios of the root
    }
    if (mono.size() > (size_t) (sampleRate * 30.0f)) mono.resize ((size_t) (sampleRate * 30.0f));
    d->mono = std::move (mono);
    d->og = ogmodel::get (d->channel (0), d->channel (1), (int) d->mono.size(), sampleRate);   // v29.30 shared OG Model (cached)
    return d;
}

ResynthNode::ResynthNode (const NodeSpec& s) : Node (s)
{
    fm.bind (s);
    ResynthNode::reserveVoices (1);
    // default content: a synthetic vowel-like source so the module sounds without a file
    std::vector<float> demo ((size_t) 48000 * 2);
    Rng r (7);
    double ph = 0.0;
    for (size_t i = 0; i < demo.size(); ++i)
    {
        const float t = (float) i / 48000.0f;
        const float f = 110.0f * (1.0f + 0.004f * std::sin (kTwoPi * 5.0f * t));
        ph += f / 48000.0; ph -= std::floor (ph);
        const float fm1 = 700.0f + 500.0f * std::sin (kTwoPi * 0.5f * t);
        float y = 0;
        for (int h = 1; h <= 40; ++h)
        {
            const float hz = f * (float) h;
            const float g = std::exp (-std::pow ((hz - fm1) / 180.0f, 2.0f)) + 0.6f * std::exp (-std::pow ((hz - 2200.0f) / 300.0f, 2.0f)) + 0.05f / (float) h;
            y += g * std::sin (kTwoPi * (float) h * (float) ph);
        }
        demo[i] = y * 0.15f + r.nextBi() * 0.01f;
    }
    loadAudio (std::move (demo), 48000.0f, "Demo vowel");
}

void ResynthNode::loadAudio (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right)
{
    if (mono.size() > (size_t) (sampleRate * 30.0f)) mono.resize ((size_t) (sampleRate * 30.0f));
    if (right.size() > mono.size()) right.resize (mono.size());
    auto d = ResynthData::analyze (std::move (mono), sampleRate, name, std::move (right));
    uiShared = std::shared_ptr<ResynthData> (new ResynthData (*d));
    pub.publish (std::move (d));
}

void ResynthNode::reserveVoices (int n)
{
    vs.ensure (n, [] (V& v, int i)
    {
        v.osc.init (false); v.oscR.init (false);                           // no mutator in Resynth
        v.og = std::make_shared<ogmodel::Player>();
        v.noiseOut.assign (1024, 0.0f);
        v.rng = Rng (4049u + 7u * (uint32_t) i);
    });
}

void ResynthNode::noteOn (int v, const VoiceInfo&)
{
    auto* sp = vs.get (v);
    if (sp == nullptr) return;
    auto& s = *sp;
    s.countdown = 0;
    s.osc.lastK = -1; s.osc.size[0] = s.osc.size[1] = 0;
    s.oscR.size[0] = s.oscR.size[1] = 0;
    s.osc.ph = 0.0;
    for (int u = 0; u < 8; ++u) s.uph[u] = u == 0 ? 0.0 : s.rng.next01();
    for (int k = 0; k < ResynthData::P; ++k)
    {
        const float ph = s.rng.next01() * kTwoPi;
        s.zr[k] = std::cos (ph); s.zi[k] = std::sin (ph); s.amp[k] = 0.0f; s.ampInc[k] = 0.0f; s.gainL[k] = s.gainR[k] = s.quad[k] = 0;
    }
}

float ResynthNode::harmonicAmp (const ResynthData* d, int f0i, int f1i, float ft, int k, float fAbs, float shift, bool formant, int bl) const noexcept
{
    const int F = d->numFrames;
    float acc = 0, wsum = 0;
    for (int o = -bl; o <= bl; ++o)
    {
        const int a = std::clamp (f0i + o, 0, F - 1), b = std::clamp (f1i + o, 0, F - 1);
        float va, vb;
        if (formant)
        {
            const float hz = fAbs * (float) k / shift;
            const float ex = std::log (std::max (hz, 1.0f) / 30.0f) / std::log (600.0f) * (float) (ResynthData::E - 1);
            const int e0 = std::clamp ((int) ex, 0, ResynthData::E - 2); const float et = clampf (ex - (float) e0, 0.0f, 1.0f);
            const float* EA = &d->env[(size_t) a * ResynthData::E]; const float* EB = &d->env[(size_t) b * ResynthData::E];
            va = hz < 30.0f || hz > 18000.0f ? 0.0f : EA[e0] * (1 - et) + EA[e0 + 1] * et;
            vb = hz < 30.0f || hz > 18000.0f ? 0.0f : EB[e0] * (1 - et) + EB[e0 + 1] * et;
        }
        else
        {
            const float hk = (float) k / shift;
            const int h0 = (int) hk; const float ht = hk - (float) h0;
            auto hv = [&] (int fr, int h) { return (h >= 1 && h <= ResynthData::H) ? d->harm[(size_t) fr * ResynthData::H + (size_t) (h - 1)] : 0.0f; };
            va = hv (a, h0) * (1 - ht) + hv (a, h0 + 1) * ht;
            vb = hv (b, h0) * (1 - ht) + hv (b, h0 + 1) * ht;
        }
        const float w = 1.0f / (1.0f + (float) std::abs (o));
        acc += (va * (1 - ft) + vb * ft) * w; wsum += w;
    }
    return acc / std::max (wsum, 1e-6f);
}

void ResynthNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto* sp = vs.get (c.voice);
    if (sp == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
    auto& s = *sp;
    const ResynthData* d = data;
    if (d == nullptr || d->numFrames == 0)
    {
        for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f);
        return;
    }
    const ResynthData* dB = (dataB != nullptr && dataB->numFrames > 0) ? dataB : nullptr;
    // v29.30 Mode = OG Model: the shared engine (sines + noise + original attacks) with this module's controls:
    // Tune / Fine / Root / Pitch Track, Position / Speed / Playback / Loop, Harmonics (= partial budget), Tonal, Noise,
    // Formant + Formant Shift (pitch input 3), Brightness (tilt), Stretch, Odd/Even, Level
    if (pi (pMode) == 2 && d->og != nullptr && d->og->frames > 0 && s.og != nullptr)
    {
        const ogmodel::Model& M = *d->og;
        auto& P = *s.og;
        const int n = c.n, playMode = pi (pPlay);
        const double L = (double) M.length;
        const double lo = std::min (p (pLoopStart), p (pLoopEnd)) * L, hi = std::max (lo + 64.0, (double) std::max (p (pLoopStart), p (pLoopEnd)) * L);
        bool restart = false;
        for (int i = 0; i < n; ++i)
        {
            const float g = SG_IN (1, 0)[i];
            if (g > 0.0f && s.prevGate <= 0.0f && playMode != 2) { s.ogPos = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f) * L; restart = true; }
            s.prevGate = g;
        }
        if (restart) P.start (M, s.ogPos, (uint32_t) c.voice * 977u + 3u);
        const float rootP = pi (pRoot) == 0 ? d->rootPitch : (float) (pi (pRoot) - 1);
        const float note = SG_IN (0, 0)[0] + p (pTune) + p (pFine) * 0.01f;
        const float ptrack = p (pPitchTrack);
        ogmodel::Settings st;
        st.rho = std::exp2 ((note - rootP) / 12.0f);
        if (ptrack < 1.0f)
        {   // Pitch Track < 1: flatten the sample's own pitch movement towards the root
            const int fr = std::clamp ((int) (s.ogPos / M.sr * d->frameRate), 0, d->numFrames - 1); const float f0 = d->f0[(size_t) fr];   // Resynth's own robust pitch track
            if (f0 > 0.0f) st.rho *= std::pow (pitchToFreq (rootP) / f0, 1.0f - ptrack);
        }
        st.formant = pi (pFormant) == 1 ? 1.0f : 0.0f;
        st.formantShift = std::exp2 (SG_IN (3, 0)[0] / 12.0f);
        st.tonal = p (pTonal); st.noise = p (pNoise); st.transients = 1.0f;
        st.shape.tilt = p (pBright); st.shape.stretch = clampf (p (pStretch), -1.0f, 1.0f); st.shape.oddEven = clampf (p (pOddEven), -1.0f, 1.0f);
        st.shape.maxPartials = std::clamp (pi (pHarmonics) * 2, 8, ogmodel::kMaxSlots);
        const double speed = (double) p (pSpeed) * M.sr / c.sr;
        double target = s.ogPos;
        if (playMode == 2) target = clampf (SG_IN (2, 0)[0], 0.0f, 1.0f) * L;
        else target = s.ogPos + speed * n;
        bool ended = false;
        if (playMode == 1) { if (target >= hi) { target = lo + std::fmod (target - lo, hi - lo); P.start (M, target, (uint32_t) c.voice * 977u + 5u); } }
        else if (playMode == 0 && (target >= L || target < 0.0)) { ended = true; target = std::clamp (target, 0.0, L); }
        const double advance = playMode == 1 && target < s.ogPos ? speed : (target - s.ogPos) / std::max (1, n);
        P.pos = s.ogPos;
        const float lvl = p (pLevel);
        float tl[64], tr[64];
        for (int i = 0; i < n; i += 64)
        {
            const int m = std::min (64, n - i);
            P.render (M, st, tl, tr, m, advance, c.sr);
            for (int t = 0; t < m; ++t) { SG_OUT (0, 0)[i + t] = ended ? 0.0f : tl[t] * lvl; SG_OUT (0, 1)[i + t] = ended ? 0.0f : tr[t] * lvl; }
        }
        s.ogPos = target;
        head.store ((float) (s.ogPos / std::max (1.0, L)));
        return;
    }
    const int F = d->numFrames;
    const int playMode = pi (pPlay);                   // 0 one-shot, 1 loop, 2 scan (position only)
    const bool partials = pi (pMode) == 1;
    const float tonal = p (pTonal), noiseLvl = p (pNoise);
    const bool formant = pi (pFormant) == 1;
    const float rootP = pi (pRoot) == 0 ? d->rootPitch : (float) (pi (pRoot) - 1);
    const int maxH = std::clamp (pi (pHarmonics), 1, ResynthData::H);
    const float bright = p (pBright), blur = p (pBlur), ptrack = p (pPitchTrack);
    const float stretch = p (pStretch), oddEven = p (pOddEven);
    const int hshift = pi (pHShift);
    const int unisonCount = partials ? 1 : std::clamp (pi (pUnison), 1, 8);
    const float det = p (pDetune), stereo = p (pStereo);
    const float tune = p (pTune) + p (pFine) * 0.01f;
    const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
    const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
    static thread_local std::vector<std::complex<float>> nbuf (1024);
    static thread_local std::vector<float> namp (513);
    const auto& fft1k = FFT::get (1024);
    const bool spatial = d->fieldStereo.active() || (dB && dB->fieldStereo.active());
    s.osc.xfadeLen = s.oscR.xfadeLen = 64;
    const float uniGain = 1.0f / std::sqrt ((float) unisonCount);
    float uDet[8], uPan[8];
    for (int u = 0; u < unisonCount; ++u)
    {
        const float spreadPosition = unisonCount == 1 ? 0.0f : (float) u / (float) (unisonCount - 1) * 2.0f - 1.0f;
        uDet[u] = std::exp2 (spreadPosition * det * 0.35f / 12.0f);
        uPan[u] = spreadPosition * stereo;
    }

    // loop region in frames (whole sample by default)
    const double regionLo = (double) std::min (p (pLoopStart), p (pLoopEnd)) * (double) (F - 1);
    const double regionHi = std::max (regionLo + 1.0, (double) std::max (p (pLoopStart), p (pLoopEnd)) * (double) (F - 1));
    for (int i = 0; i < c.n; ++i)
    {
        const float g = SG_IN (1, 0)[i];
        const float posParam = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f);
        if (g > 0.0f && s.prevGate <= 0.0f && playMode != 2) s.pos = posParam * (double) (F - 1);
        s.prevGate = g;
        if (playMode == 2) s.pos = posParam * (double) (F - 1);

        const int f0i = std::clamp ((int) s.pos, 0, F - 1), f1i = std::min (f0i + 1, F - 1);
        const float ft = (float) (s.pos - (double) f0i);
        const float srcF0 = d->f0[(size_t) f0i] * (1 - ft) + d->f0[(size_t) f1i] * ft;
        const float rootHz = pitchToFreq (rootP);
        float f = pitchToFreq (SG_IN (0, 0)[i] + tune) * std::pow (srcF0 / rootHz, ptrack);
        if (fmAmt != 0.0f) f = fmFreq (f, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
        const float fAbs = std::max (std::abs (f), 1.0f);
        const bool ended = playMode == 0 && s.pos >= regionHi - 1.0e-9;
        const float morph = dB ? clampf (SG_IN (6, 0)[i], 0.0f, 1.0f) : 0.0f;

        if (--s.countdown <= 0)
        {
            s.countdown = 64;
            const float shift = std::exp2 (SG_IN (3, 0)[i] / 12.0f);
            const int bl = (int) std::lround (blur * 8.0f);
            if (! partials)
            {
                const int K = std::clamp ((int) (0.48f * c.sr / (fAbs * std::max (1.0f, uDet[unisonCount - 1]))), 1, maxH);
                // frame position of B follows A proportionally
                int b0 = 0, b1 = 0; float bt = 0;
                if (dB)
                {
                    const double pb = s.pos / (double) std::max (1, F - 1) * (double) (dB->numFrames - 1);
                    b0 = std::clamp ((int) pb, 0, dB->numFrames - 1); b1 = std::min (b0 + 1, dB->numFrames - 1); bt = (float) (pb - b0);
                }
                for (int k = 1; k <= K; ++k)
                {
                    const int src = k - hshift;
                    float a = 0.0f;
                    if (src >= 1)
                    {
                        a = harmonicAmp (d, f0i, f1i, ft, src, fAbs, shift, formant, bl);
                        if (dB && morph > 0.0f) a += (harmonicAmp (dB, b0, b1, bt, src, fAbs, shift, formant, bl) - a) * morph;
                    }
                    if (bright != 0.0f) a *= std::exp2 (bright / 6.02f * std::log2 ((float) k));
                    if (oddEven != 0.0f) a *= (k & 1) ? (oddEven > 0 ? 1.0f - oddEven : 1.0f) : (oddEven < 0 ? 1.0f + oddEven : 1.0f);
                    s.osc.amps[(size_t) k] = ended ? 0.0f : a * tonal;
                    s.osc.phs[(size_t) k] = 0.0f;
                    if (spatial)
                    {
                        auto image = d->fieldStereo.at (f0i, srcF0 * src);
                        if (dB && morph > 0) image = image.blend (dB->fieldStereo.at (b0, dB->f0[b0] * src), morph);
                        const float angle = (image.pan + 1) * kPi * 0.25f;
                        s.oscR.amps[k] = s.osc.amps[k] * std::sin (angle) * 1.41421356f;
                        s.osc.amps[k] *= std::cos (angle) * 1.41421356f;
                        s.oscR.phs[k] = image.phase;
                    }
                }
                s.osc.synth (K, 1.0f);
                if (spatial) s.oscR.synth (K, 1.0f);
                s.osc.lastK = K;
            }
            else
            {
                // tracked inharmonic partials, re-pitched by ratio to the root
                const float* R0 = &d->pr[(size_t) f0i * ResynthData::P]; const float* R1 = &d->pr[(size_t) f1i * ResynthData::P];
                const float* A0 = &d->pa[(size_t) f0i * ResynthData::P]; const float* A1 = &d->pa[(size_t) f1i * ResynthData::P];
                const float rootScale = pitchToFreq (d->rootPitch) / rootHz;   // ratios are stored relative to the detected root
                for (int k = 0; k < ResynthData::P; ++k)
                {
                    float r = A0[k] > 0.0f && A1[k] > 0.0f ? R0[k] + (R1[k] - R0[k]) * ft : (A0[k] > 0.0f ? R0[k] : R1[k]);
                    float a = A0[k] + (A1[k] - A0[k]) * ft;
                    const auto image = d->fieldStereo.at (f0i, r * pitchToFreq (d->rootPitch));
                    r *= rootScale;
                    if (r > 0.0f && stretch != 0.0f) r *= std::pow (r, stretch * 0.15f);
                    r *= shift;
                    const float hz = r * fAbs;
                    if (r <= 0.0f || hz >= 0.47f * c.sr || hz < 15.0f || ended) a = 0.0f;
                    if (bright != 0.0f && r > 0.0f) a *= std::exp2 (bright / 6.02f * std::log2 (std::max (r, 0.05f)));
                    if (oddEven != 0.0f && r > 0.0f) a *= (((int) std::lround (r)) & 1) ? (oddEven > 0 ? 1.0f - oddEven : 1.0f) : (oddEven < 0 ? 1.0f + oddEven : 1.0f);
                    a *= tonal;
                    const float w = kTwoPi * std::min (hz, 0.47f * c.sr) / c.sr;
                    s.wr[k] = std::cos (w); s.wi[k] = std::sin (w);
                    s.ampInc[k] = (a - s.amp[k]) / 64.0f;
                    if (spatial)
                    {
                        const float angle = (image.pan + 1) * kPi * 0.25f;
                        const float right = a * std::sin (angle) * 1.41421356f;
                        s.incL[k] = (a * std::cos (angle) * 1.41421356f - s.gainL[k]) / 64;
                        s.incR[k] = (right * std::cos (image.phase) - s.gainR[k]) / 64;
                        s.incQ[k] = (right * std::sin (image.phase) - s.quad[k]) / 64;
                    }
                    const float m = std::sqrt (s.zr[k] * s.zr[k] + s.zi[k] * s.zi[k]);
                    if (m > 1.0e-6f) { s.zr[k] /= m; s.zi[k] /= m; } else { s.zr[k] = 1.0f; s.zi[k] = 0.0f; }
                }
            }
        }
        // noise: random-phase OLA, 1024 / hop 256
        if (noiseLvl > 0.0f && s.nHop-- <= 0)
        {
            s.nHop = 255;
            const float* NA = &d->noise[(size_t) f0i * ResynthData::B]; const float* NB = &d->noise[(size_t) f1i * ResynthData::B];
            const float* MA = nullptr; const float* MB = nullptr; float mt = 0;
            if (dB && morph > 0.0f)
            {
                const double pb = s.pos / (double) std::max (1, F - 1) * (double) (dB->numFrames - 1);
                const int q0 = std::clamp ((int) pb, 0, dB->numFrames - 1), q1 = std::min (q0 + 1, dB->numFrames - 1);
                MA = &dB->noise[(size_t) q0 * ResynthData::B]; MB = &dB->noise[(size_t) q1 * ResynthData::B]; mt = (float) (pb - q0);
            }
            for (int k = 1; k < 512; ++k)
            {
                const float hz = (float) k * c.sr / 1024.0f;
                const float bx = std::log (std::max (hz, 1.0f) / 80.0f) / std::log (200.0f) * (float) (ResynthData::B - 1);
                const int b0 = std::clamp ((int) bx, 0, ResynthData::B - 2); const float btt = clampf (bx - (float) b0, 0.0f, 1.0f);
                float m = (NA[b0] * (1 - btt) + NA[b0 + 1] * btt) * (1 - ft) + (NB[b0] * (1 - btt) + NB[b0 + 1] * btt) * ft;
                if (MA) { const float mb = (MA[b0] * (1 - btt) + MA[b0 + 1] * btt) * (1 - mt) + (MB[b0] * (1 - btt) + MB[b0 + 1] * btt) * mt; m += (mb - m) * morph; }
                namp[(size_t) k] = (ended || hz > 18000.0f) ? 0.0f : m;
            }
            for (int k = 0; k < 1024; ++k) nbuf[(size_t) k] = {};
            for (int k = 1; k < 512; ++k)
            {
                const auto z = std::polar (namp[(size_t) k] * 0.5f, s.rng.next01() * kTwoPi);
                // Pack the two real noise signals in one complex inverse FFT.
                auto left = z, right = std::complex<float> {};
                if (spatial)
                {
                    const auto image = d->fieldStereo.at (f0i, k * c.sr / 1024.f);
                    const float angle = (image.pan + 1) * kPi * 0.25f;
                    left *= std::cos (angle) * 1.41421356f;
                    right = z * std::polar (std::sin (angle) * 1.41421356f, image.phase + kPi * 0.5f);
                }
                nbuf[k] = left + right; nbuf[1024 - k] = std::conj (left - right);
            }
            fft1k.perform (nbuf.data(), true);
            for (int k = 0; k < 1024; ++k)
            {
                const float w = 0.5f - 0.5f * std::cos (kTwoPi * (float) k / 1024.0f);
                if (spatial) s.noiseR[(s.nPos + k) & 1023] += nbuf[k].imag() * w * 1.55f;
                s.noiseOut[(size_t) ((s.nPos + k) & 1023)] += nbuf[(size_t) k].real() * w * 1.55f;
            }
        }
        const float nz = s.noiseOut[(size_t) s.nPos] * noiseLvl;
        s.noiseOut[(size_t) s.nPos] = 0.0f;
        const float nr = spatial ? s.noiseR[s.nPos] * noiseLvl : nz;
        s.noiseR[s.nPos] = 0;
        s.nPos = (s.nPos + 1) & 1023;

        float l = nz, r = nr;
        if (! partials)
        {
            if (unisonCount == 1)
            {
                const float y = s.osc.read (s.osc.ph);
                l += y; r += spatial ? s.oscR.read (s.osc.ph) : y;
                advancePhase (s.osc.ph, f / c.sr);
            }
            else
            {
                // the crossfade counter of the shared table advances once per sample
                const int xf = s.osc.xfade;
                for (int u = 0; u < unisonCount; ++u)
                {
                    s.osc.xfade = xf; s.oscR.xfade = xf;
                    const float y = s.osc.read (s.uph[u]) * uniGain;
                    l += y * (1.0f - uPan[u]); r += (spatial ? s.oscR.read (s.uph[u]) * uniGain : y) * (1.0f + uPan[u]);
                    advancePhase (s.uph[u], f * uDet[u] / c.sr);
                }
            }
        }
        else
        {
            float pl = 0, pr = 0;
            for (int k = 0; k < ResynthData::P; ++k)
            {
                const float zr = s.zr[k] * s.wr[k] - s.zi[k] * s.wi[k];
                const float zi = s.zr[k] * s.wi[k] + s.zi[k] * s.wr[k];
                s.zr[k] = zr; s.zi[k] = zi;
                const float y = zi * s.amp[k];
                s.amp[k] += s.ampInc[k];
                if (spatial)
                {
                    const float pan = (k & 1 ? 0.5f : -0.5f) * stereo;
                    pl += zi * s.gainL[k] * (1 - pan);
                    pr += (zi * s.gainR[k] + zr * s.quad[k]) * (1 + pan);
                    s.gainL[k] += s.incL[k]; s.gainR[k] += s.incR[k]; s.quad[k] += s.incQ[k];
                }
                else if (k & 1) { pl += y * (1.0f - stereo * 0.5f); pr += y * (1.0f + stereo * 0.5f); }
                else       { pl += y * (1.0f + stereo * 0.5f); pr += y * (1.0f - stereo * 0.5f); }
            }
            l += pl; r += pr;
        }
        SG_OUT (0, 0)[i] = l * p (pLevel);
        SG_OUT (0, 1)[i] = r * p (pLevel);

        if (playMode != 2)
        {
            s.pos += (double) SG_IN (4, 0)[i] * (double) d->frameRate / (double) c.sr;
            if (playMode == 1)
            {
                const double len = regionHi - regionLo;
                if (s.pos >= regionHi) s.pos = regionLo + std::fmod (s.pos - regionLo, len);
                else if (s.pos < regionLo) s.pos = regionHi - std::fmod (regionLo - s.pos, len);
            }
            else s.pos = std::clamp (s.pos, 0.0, regionHi);
        }
    }
    head.store ((float) (s.pos / std::max (1, F - 1)), std::memory_order_relaxed);
}

void ResynthNode::loadAudioB (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right)
{
    if (mono.size() > (size_t) (sampleRate * 30.0f)) mono.resize ((size_t) (sampleRate * 30.0f));
    if (right.size() > mono.size()) right.resize (mono.size());
    auto d = ResynthData::analyze (std::move (mono), sampleRate, name, std::move (right));
    uiSharedB = std::shared_ptr<ResynthData> (new ResynthData (*d));
    pubB.publish (std::move (d));
}

void ResynthNode::clearB()
{
    uiSharedB.reset();
    pubB.publish (std::make_unique<ResynthData>());
}

void ResynthNode::saveExtra (ExtraData& d) const
{
    if (uiSharedB && uiSharedB->numFrames > 0)
    {
        d.arrays["monoB"] = uiSharedB->left.empty() ? uiSharedB->mono : uiSharedB->left;
        if (! uiSharedB->right.empty()) d.arrays["rightB"] = uiSharedB->right;
        d.arrays["sampleRateB"] = { uiSharedB->sampleRate };
        d.strings["nameB"] = uiSharedB->name;
    }
    if (! uiShared || uiShared->name == "Demo vowel") return;
    d.arrays["mono"] = uiShared->left.empty() ? uiShared->mono : uiShared->left;
    if (! uiShared->right.empty()) d.arrays["right"] = uiShared->right;
    d.arrays["sampleRate"] = { uiShared->sampleRate };
    d.strings["name"] = uiShared->name;
}

void ResynthNode::loadExtra (const ExtraData& d)
{
    auto mb = d.arrays.find ("monoB");
    if (mb != d.arrays.end() && ! mb->second.empty())
    {
        auto srb = d.arrays.find ("sampleRateB"); auto nb = d.strings.find ("nameB");
        loadAudioB (mb->second, srb != d.arrays.end() && ! srb->second.empty() ? srb->second[0] : 48000.0f, nb != d.strings.end() ? nb->second : "B", d.arrays.count ("rightB") ? d.arrays.at ("rightB") : std::vector<float>());
    }
    auto m = d.arrays.find ("mono");
    if (m == d.arrays.end() || m->second.empty()) return;
    auto sr_ = d.arrays.find ("sampleRate"); auto nm = d.strings.find ("name");
    loadAudio (m->second, sr_ != d.arrays.end() && ! sr_->second.empty() ? sr_->second[0] : 48000.0f, nm != d.strings.end() ? nm->second : "Sample", d.arrays.count ("right") ? d.arrays.at ("right") : std::vector<float>());
}

//==============================================================================
// SPECTRAL FILTER + REZ (STFT)
//==============================================================================
SpectralFilterNode::SpectralFilterNode (const NodeSpec& s) : Node (s)
{
    curves.ui[0].pts = { { 0, 1, 0 }, { 1, 1, 0 } };
    curves.ui[1].pts = { { 0, 0, 0 }, { 1, 0, 0 } };
    for (auto& c : curves.ui) c.sanitize();
    curves.publish (0); curves.publish (1);
    const int sizes[] = { 1024, 2048, 4096 };
    for (int i = 0; i < 3; ++i)
    {
        win[i].resize ((size_t) sizes[i]);
        for (int k = 0; k < sizes[i]; ++k) win[i][(size_t) k] = 0.5f - 0.5f * std::cos (kTwoPi * (float) k / (float) sizes[i]);
    }
}

void SpectralFilterNode::prepare (float s)
{
    Node::prepare (s);
    vs.assign (kMaxVoices, V {});
    for (auto& v : vs)
        for (auto& ch : v.ch)
        {
            ch.inRing.assign (4096, 0.0f); ch.outRing.assign (4096, 0.0f);
            ch.prevMag.assign (2049, 0.0f); ch.frozenMag.assign (2049, 0.0f); ch.synPhase.assign (2049, 0.0f);
        }
}

void SpectralFilterNode::setCurve (int i, const Curve& c)
{
    i = std::clamp (i, 0, 1);
    curves.ui[i] = c; curves.ui[i].sanitize(); curves.publish (i);
    if (i == 0) setParam (pMode, 7.0f);
    else setParam (pRezMode, 3.0f);
}

float SpectralFilterNode::gainAt (float hz, float cutPitch, float rezPitch, float rezAmt, const CurveTable* fc, const CurveTable* rc,
                                  const Curve* fcu, const Curve* rcu) const noexcept
{
    const int mode = pi (pMode), rm = pi (pRezMode);
    const float curveX = mode == 7 || rm == 3 ? clampf (std::log2 (std::max (hz, 1.0f) / 20.0f) / 9.965784285f, 0.0f, 1.0f) : 0.0f;
    const float fcHz = mode == 7 ? 1.0f : pitchToFreq (cutPitch);
    const float d = mode == 7 ? 0.0f : std::log2 (std::max (hz, 1.0f) / fcHz);
    const float width = std::max (0.05f, p (pWidth)), slope = p (pSlope);
    float g = 1.0f;
    switch (mode)
    {
        case 0: g = d <= 0 ? 1.0f : dbToGain (-slope * d); break;
        case 1: g = d >= 0 ? 1.0f : dbToGain (slope * d); break;
        case 2: { const float o = std::max (0.0f, std::abs (d) - width * 0.5f); g = dbToGain (-slope * o); break; }
        case 3: { const float x = d / (width * 0.5f); g = 1.0f - std::exp (-x * x); break; }
        case 4: g = std::pow (0.5f + 0.5f * std::cos (kTwoPi * hz / fcHz), 1.0f / width); break;
        case 5: g = 0.5f + 0.5f * std::cos (kTwoPi * d / width); break;
        case 6:
        {
            const float d2 = std::log2 (hz / (fcHz * 2.1f)), d3 = std::log2 (hz / (fcHz * 3.4f));
            const float w = width * 0.25f;
            g = 0.03f + std::exp (-(d / w) * (d / w)) + 0.7f * std::exp (-(d2 / w) * (d2 / w)) + 0.45f * std::exp (-(d3 / w) * (d3 / w));
            break;
        }
        default:
        {
            const float amount = spec.params[pCutoff].toNorm (cutPitch);
            const float y = fc ? fc->read (curveX) : (fcu ? fcu->eval (curveX) : 1.0f);
            g = lerpf (1.0f, y * y, amount);
            break;
        }
    }
    if (rm != 0 && rezAmt > 0.0f)
    {
        const float A = dbToGain (rezAmt) - 1.0f;
        const float rHz = rm == 3 ? 1.0f : pitchToFreq (rezPitch);
        const float rw = std::max (0.01f, p (pRezWidth));
        float bump = 0;
        if (rm == 1) { const float dr = std::log2 (std::max (hz, 1.0f) / rHz) / rw; bump = std::exp (-dr * dr); }
        else if (rm == 2)
        {
            const float h = hz / rHz;
            if (h >= 0.5f) { const float dist = (h - std::round (h)) / (rw * 0.5f); bump = std::exp (-dist * dist) / (1.0f + 0.02f * std::round (h)); }
        }
        else
        {
            bump = (rc ? rc->read (curveX) : (rcu ? rcu->eval (curveX) : 0.0f)) * spec.params[pRezFreq].toNorm (rezPitch);
        }
        g *= 1.0f + A * bump;
    }
    const float tilt = p (pTilt);
    if (tilt != 0.0f) g *= dbToGain (tilt * std::log2 (std::max (hz, 1.0f) / 1000.0f));
    return g;
}

float SpectralFilterNode::responseGain (float hz, float notePitch) const
{
    const float cut = p (pCutoff) + (pi (pMode) == 7 ? 0.0f : (notePitch - 60.0f) * p (pKey));
    const float rez = p (pRezFreq) + (pi (pRezMode) == 3 ? 0.0f : (notePitch - 60.0f) * p (pRezKey));
    return gainAt (hz, cut, rez, p (pRezAmt), nullptr, nullptr, &curves.ui[0], &curves.ui[1]);
}

void SpectralFilterNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& v = vs[(size_t) c.voice];
    const int N = fftSize();
    const int wi = N == 1024 ? 0 : (N == 2048 ? 1 : 2);
    if (v.n != N)
    {
        v.n = N; v.w = 0; v.hopCnt = 0; v.frozenValid = false;
        for (auto& ch : v.ch) { std::fill (ch.inRing.begin(), ch.inRing.end(), 0.0f); std::fill (ch.outRing.begin(), ch.outRing.end(), 0.0f); }
    }
    const int hop = N / 4;
    const float mix = p (pMix), outG = dbToGain (p (pOut));
    const auto drive = filterDrive (p (pDrive));
    const float smear = clampf (p (pSmear), 0.0f, 0.99f);
    const float* wnd = win[wi].data();
    static thread_local std::vector<std::complex<float>> buf (4096);
    static thread_local std::vector<float> gains (2049);
    const auto& fft = FFT::get (N);
    const CurveTable* fc = curves.cur[0]; const CurveTable* rc = curves.cur[1];
    for (int i = 0; i < c.n; ++i)
    {
        for (int chn = 0; chn < 2; ++chn)
        {
            auto& ch = v.ch[chn];
            const float dry = ch.inRing[(size_t) v.w];
            ch.inRing[(size_t) v.w] = drive.apply (SG_IN (0, chn)[i]);
            const float wet = ch.outRing[(size_t) v.w];
            ch.outRing[(size_t) v.w] = 0.0f;
            SG_OUT (0, chn)[i] = (dry * (1.0f - mix) + wet * mix) * outG;
        }
        v.w = (v.w + 1) % N;
        if (++v.hopCnt < hop) continue;
        v.hopCnt = 0;

        // per-frame filter curve (modulation sampled at frame time)
        const float note = SG_IN (4, 0)[i];
        const float cut = SG_IN (1, 0)[i] + (pi (pMode) == 7 ? 0.0f : (note - 60.0f) * p (pKey));
        const float rez = SG_IN (2, 0)[i] + (pi (pRezMode) == 3 ? 0.0f : (note - 60.0f) * p (pRezKey));
        const float rezAmt = std::max (0.0f, SG_IN (3, 0)[i]);
        for (int k = 1; k < N / 2; ++k) gains[(size_t) k] = gainAt ((float) k * c.sr / (float) N, cut, rez, rezAmt, fc, rc, nullptr, nullptr);
        gains[0] = 0.0f;
        const bool freeze = pi (pFreeze) == 1 || SG_IN (5, 0)[i] > 0.0f;

        for (int chn = 0; chn < 2; ++chn)
        {
            auto& ch = v.ch[chn];
            for (int k = 0; k < N; ++k) buf[(size_t) k] = { ch.inRing[(size_t) ((v.w + k) % N)] * wnd[k], 0.0f };
            fft.perform (buf.data(), false);
            for (int k = 1; k < N / 2; ++k)
            {
                auto z = buf[(size_t) k];
                float mag = std::abs (z);
                if (freeze && v.frozenValid)
                {
                    ch.synPhase[(size_t) k] += kTwoPi * (float) k * (float) hop / (float) N;
                    if (ch.synPhase[(size_t) k] > kTwoPi * 64.0f) ch.synPhase[(size_t) k] -= kTwoPi * 64.0f;
                    z = std::polar (ch.frozenMag[(size_t) k], ch.synPhase[(size_t) k]);
                    mag = ch.frozenMag[(size_t) k];
                }
                else
                {
                    ch.frozenMag[(size_t) k] = mag;
                    ch.synPhase[(size_t) k] = std::arg (z);
                }
                if (smear > 0.0f)
                {
                    const float sm = ch.prevMag[(size_t) k] * smear + mag * (1.0f - smear);
                    if (mag > 1.0e-12f) z *= sm / mag;
                    ch.prevMag[(size_t) k] = sm;
                }
                z *= gains[(size_t) k];
                buf[(size_t) k] = z;
                buf[(size_t) (N - k)] = std::conj (z);
            }
            buf[0] = {}; buf[(size_t) (N / 2)] = {};
            fft.perform (buf.data(), true);
            const float norm = 1.0f / ((float) N * 1.5f);
            for (int k = 0; k < N; ++k)
                ch.outRing[(size_t) ((v.w + k) % N)] += buf[(size_t) k].real() * wnd[k] * norm;
        }
        if (! freeze) v.frozenValid = true;
    }
}

//==============================================================================
// Wavetable tools
namespace wt
{
void analyzeFrame (const std::vector<float>& frame, std::vector<float>& mags, std::vector<float>& phases, int numHarm)
{
    std::vector<std::complex<float>> b (kFrame);
    for (int i = 0; i < kFrame; ++i) b[(size_t) i] = { i < (int) frame.size() ? frame[(size_t) i] : 0.0f, 0.0f };
    FFT::get (kFrame).perform (b.data(), false);
    mags.assign ((size_t) numHarm + 1, 0.0f); phases.assign ((size_t) numHarm + 1, 0.0f);
    for (int k = 1; k <= numHarm && k < kFrame / 2; ++k)
    {
        mags[(size_t) k] = 2.0f * std::abs (b[(size_t) k]) / (float) kFrame;
        phases[(size_t) k] = wrap01 ((std::arg (b[(size_t) k]) + kPi * 0.5f) / kTwoPi);
    }
}

std::vector<float> synthFrame (const std::vector<float>& mags, const std::vector<float>& phases, int numHarm)
{
    std::vector<float> a ((size_t) kFrame / 2 + 1, 0.0f), ph ((size_t) kFrame / 2 + 1, 0.0f), out ((size_t) kFrame);
    for (int k = 1; k <= numHarm && k < kFrame / 2 && k < (int) mags.size(); ++k)
    { a[(size_t) k] = mags[(size_t) k]; ph[(size_t) k] = (k < (int) phases.size() ? phases[(size_t) k] : 0.0f) * kTwoPi; }
    std::vector<std::complex<float>> scratch (kFrame);
    FFT::get (kFrame).synthHarmonics (a.data(), ph.data(), std::min (numHarm, kFrame / 2 - 1), out.data(), scratch.data());
    return out;
}

void normalize (std::vector<float>& f)
{
    float pk = 0; for (float v : f) pk = std::max (pk, std::abs (v));
    if (pk > 1e-9f) for (auto& v : f) v /= pk;
}

void removeDC (std::vector<float>& f)
{
    double m = 0; for (float v : f) m += v;
    m /= std::max<size_t> (1, f.size());
    for (auto& v : f) v -= (float) m;
}

void phaseAlign (std::vector<float>& f)
{
    std::vector<float> m, ph; analyzeFrame (f, m, ph, 2);
    const int shift = (int) std::lround (ph[1] * (float) kFrame) % kFrame;
    std::vector<float> o (f.size());
    for (int i = 0; i < kFrame; ++i) o[(size_t) i] = f[(size_t) ((i + shift) % kFrame)];
    f = o;
}

Frames morph (const std::vector<float>& a, const std::vector<float>& b, int numFrames, bool spectral)
{
    Frames out;
    std::vector<float> ma, pa, mb, pb;
    if (spectral) { analyzeFrame (a, ma, pa, 1023); analyzeFrame (b, mb, pb, 1023); }
    for (int f = 0; f < numFrames; ++f)
    {
        const float t = numFrames > 1 ? (float) f / (float) (numFrames - 1) : 0.0f;
        if (! spectral)
        {
            std::vector<float> fr ((size_t) kFrame);
            for (int i = 0; i < kFrame; ++i) fr[(size_t) i] = a[(size_t) i] * (1 - t) + b[(size_t) i] * t;
            out.push_back (fr);
        }
        else
        {
            std::vector<float> m (1024), p (1024);
            for (int k = 1; k < 1024; ++k)
            {
                m[(size_t) k] = ma[(size_t) k] * (1 - t) + mb[(size_t) k] * t;
                // shortest-path phase interpolation
                float d = pb[(size_t) k] - pa[(size_t) k]; d -= std::round (d);
                p[(size_t) k] = pa[(size_t) k] + d * t;
            }
            out.push_back (synthFrame (m, p, 1023));
        }
    }
    return out;
}

Frames fromBuiltin (int bank)
{
    Frames out;
    const auto& banks = builtinWaveBanks();
    if (bank < 0 || bank >= (int) banks.size()) return out;
    for (auto& t : banks[(size_t) bank]->frames)
    {
        std::vector<float> fr ((size_t) kFrame);
        for (int i = 0; i < kFrame; ++i) fr[(size_t) i] = t.read ((float) i / (float) kFrame, 0);
        out.push_back (std::move (fr));
    }
    return out;
}

Frames fromAudio (const std::vector<float>& mono, float sr, Import mode, int numFrames)
{
    Frames out;
    const int len = (int) mono.size();
    if (len < 64) return out;
    numFrames = std::clamp (numFrames, 1, 256);
    if (mode == Import::Fixed)
    {
        for (int s0 = 0; s0 + kFrame <= len && (int) out.size() < 256; s0 += kFrame) out.emplace_back (mono.begin() + s0, mono.begin() + s0 + kFrame);
        if (out.empty()) { std::vector<float> fr ((size_t) kFrame); for (int i = 0; i < kFrame; ++i) fr[(size_t) i] = mono[(size_t) (i * len / kFrame)]; out.push_back (fr); }
        return out;
    }
    auto d = ResynthData::analyze (std::vector<float> (mono), sr, "wt");
    // pick frames evenly across the non-silent region
    std::vector<int> idx;
    float maxH = 0;
    std::vector<float> energy ((size_t) d->numFrames, 0.0f);
    for (int f = 0; f < d->numFrames; ++f) { float e = 0; for (int h = 0; h < ResynthData::H; ++h) e += d->harm[(size_t) f * ResynthData::H + (size_t) h]; energy[(size_t) f] = e; maxH = std::max (maxH, e); }
    int a = 0, b = d->numFrames - 1;
    while (a < b && energy[(size_t) a] < maxH * 0.05f) ++a;
    while (b > a && energy[(size_t) b] < maxH * 0.05f) --b;
    for (int k = 0; k < numFrames; ++k) idx.push_back (a + (int) std::lround ((double) k / std::max (1, numFrames - 1) * (b - a)));

    for (int fi : idx)
    {
        std::vector<float> fr ((size_t) kFrame, 0.0f);
        if (mode == Import::PitchSync)
        {
            // one pitch period at the analysis frame centre, resampled to 2048 and seam-blended with the next period
            const float f0 = d->f0[(size_t) fi];
            const double T = (double) sr / std::max (20.0f, f0);
            const double c0 = (double) fi * 512.0 + 2048.0 - T;
            for (int i = 0; i < kFrame; ++i)
            {
                const double t = (double) i / kFrame;
                auto rd = [&] (double pos) {
                    const int i0 = (int) std::floor (pos); const float fr2 = (float) (pos - i0);
                    auto at = [&] (int j) { return (j >= 0 && j < len) ? mono[(size_t) j] : 0.0f; };
                    const float y0 = at (i0 - 1), y1 = at (i0), y2 = at (i0 + 1), y3 = at (i0 + 2);
                    return y1 + 0.5f * fr2 * (y2 - y0 + fr2 * (2 * y0 - 5 * y1 + 4 * y2 - y3 + fr2 * (3 * (y1 - y2) + y3 - y0))); };
                // crossfade period k with period k-1 so the cycle loops seamlessly
                fr[(size_t) i] = (float) ((1.0 - t) * rd (c0 + t * T) + t * rd (c0 + t * T - T));
            }
            phaseAlign (fr);
        }
        else
        {
            // harmonic resynthesis: band-limited, perfectly looping cycles (formant mode samples the spectral envelope at 55 Hz)
            std::vector<float> m (1024, 0.0f), ph (1024, 0.0f);
            if (mode == Import::Harmonic)
                for (int h = 1; h <= ResynthData::H; ++h) m[(size_t) h] = d->harm[(size_t) fi * ResynthData::H + (size_t) h - 1];
            else
                for (int h = 1; h < 300; ++h)
                {
                    const float hz = 55.0f * (float) h;
                    if (hz < 30.0f || hz > 18000.0f) continue;
                    const float ex = std::log (hz / 30.0f) / std::log (600.0f) * (float) (ResynthData::E - 1);
                    const int e0 = std::clamp ((int) ex, 0, ResynthData::E - 2); const float et = clampf (ex - (float) e0, 0.0f, 1.0f);
                    const float* E = &d->env[(size_t) fi * ResynthData::E];
                    m[(size_t) h] = E[e0] * (1 - et) + E[e0 + 1] * et;
                }
            fr = synthFrame (m, ph, mode == Import::Harmonic ? ResynthData::H : 299);
        }
        removeDC (fr);
        out.push_back (std::move (fr));
    }
    // common normalization keeps relative levels between frames
    float pk = 0; for (auto& f : out) for (float v : f) pk = std::max (pk, std::abs (v));
    if (pk > 1e-9f) for (auto& f : out) for (auto& v : f) v /= pk;
    return out;
}
} // namespace wt

//==============================================================================
void registerExtModules (Registry& r)
{
    { auto s = mk ("modal", "Modal", Category::Osc,
                   "Modal synthesis: a bank of up to 64 tuned resonators modelling 8 materials (string, beam, plate, membrane, bell, tube, marimba, glass). "
                   "Excite it with impulse, mallet, noise burst, bow or any audio on the Exciter input.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 2, 1),
                   choice ("Material", { "String", "Beam", "Plate", "Membrane", "Bell", "Tube", "Marimba", "Glass" }, 1),
                   prmInt ("Modes", 1, 64, 32), prm ("Decay", 0.02f, 30, 2.5f, "s", 0.35f), prm ("Damping", 0, 1, 0.4f),
                   prm ("Brightness", -1, 1, 0.2f), prm ("Inharmonic", -1, 1, 0), prm ("Position", 0, 1, 0.3f),
                   choice ("Exciter", { "Impulse", "Mallet", "Noise", "Bow", "External", "Drawn" }, 1), prm ("Hardness", 0, 1, 0.6f),
                   prm ("Exciter Lvl", 0, 2, 1), prm ("Stereo", 0, 1, 0.4f), prm ("Variation", 0, 1, 0.2f) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Exciter", SigType::Audio),
                pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Decay", SigType::Mod, 5),
                pin ("Position", SigType::Mod, 9), pin ("Brightness", SigType::Mod, 7), pin ("Damping", SigType::Mod, 6) };
      s.outs = { pout ("Out", SigType::Audio) }; s.editor = "modal";
      reg<ModalNode> (r, s); }

    { auto s = mk ("fm3", "FM3", Category::Osc,
                   "Alias-free 3-operator FM: 7 algorithms, phase / linear through-zero / exponential FM, 6 waveforms per operator, "
                   "per-op feedback and up to 4x oversampling with half-band decimation.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f), choice ("Note Reset", { "Free", "Reset" }, 1),
                   choice ("Algorithm", { "3>2>1", "(2+3)>1", "3>(1+2)", "2>1 + 3", "1 + 3>2", "1+2+3", "3>2>1 + 3>1" }),
                   choice ("FM Type", { "Phase (DX)", "Linear TZ", "Exponential" }), choice ("Oversampling", { "1x", "2x", "4x", "8x (alias-free)" }, 3) };
      const std::vector<std::string> waves = { "Sine", "Triangle", "Saw", "Square", "Half Sine", "Abs Sine", "Drawn" };
      const float defR[3] = { 1, 2, 3 }, defL[3] = { 1, 0.4f, 0.2f };
      for (int o = 0; o < 3; ++o)
      {
        const std::string op = "Op" + std::to_string (o + 1) + " ";
        s.params.push_back (prm (op + "Ratio", 0.125f, 32, defR[o], "x", 0.4f));
        s.params.push_back (prm (op + "Level", 0, 1, defL[o]));
        s.params.push_back (prm (op + "Feedback", 0, 1, 0));
        s.params.push_back (choice (op + "Wave", waves));
      }
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Sync", SigType::Gate),
                pin ("Op2 Level", SigType::Mod, 12), pin ("Op3 Level", SigType::Mod, 16), pin ("Feedback", SigType::Mod) };
      s.outs = { pout ("Out", SigType::Audio) };
      addFMPort (s);
      reg<FM3Node> (r, s); }

    { auto s = mk ("sampler", "Sampler", Category::Osc,
                   "Multi-mode sample player: key tracking with root note, start/end, forward or ping-pong loop with equal-power crossfade, "
                   "reverse, linear/cubic/8-tap sinc interpolation, declick envelope and through-zero FM. Drop an audio file on it or double-click. "
                   "WARP = Stretch: gapless, frameless time stretching (partials as oscillators + a psychoacoustic filterbank for noise and "
                   "attacks): pitch and time independent, Speed or Sync to the host tempo from the sample-accurate BPM detector, formants kept "
                   "on request, attacks stay sharp. At 1:1 it plays the file itself, bit for bit. "
                   "ENGINES: Sample, Fragments (granular) and Cycles (single cycles as a wavetable). SLICE to keys by onsets, beat grid or equal parts. "
                   "CHARACTER: clean or vintage repitch (SP 12-bit, 8-bit, tape). Root key detection, loop release, bell filter.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 2, 1), prmInt ("Root", 0, 127, 60),
                   prm ("Start", 0, 1, 0), prm ("End", 0, 1, 1), choice ("Loop", { "Off", "Forward", "Ping-Pong" }),
                   prm ("Loop Start", 0, 1, 0), prm ("Loop End", 0, 1, 1), prm ("Crossfade", 0, 0.5f, 0.05f),
                   choice ("Playback Direction", { "Forward", "Reverse", "Random" }), choice ("Key Track", { "Off", "On" }, 1), choice ("Interp", { "Linear", "Cubic", "Sinc 8" }, 2),
                   prm ("Velocity", 0, 1, 0.5f), prm ("Attack", 0.1f, 2000, 1, "ms", 0.4f), prm ("Release", 1, 10000, 150, "ms", 0.4f) };
      s.params[6].defV = 0.0f;
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
                pin ("Start", SigType::Mod, 4), pin ("Pitch Mod", SigType::Mod) };
      s.outs = { pout ("Out", SigType::Audio) };
      addFMPort (s);                                   // FM Amt = 16, FM Mode = 17 (as before)
      // v16.5 warp: frameless time stretch - appended after FM, so older patches keep every parameter index
      for (auto& w : { choice ("Warp", { "Off (Repitch)", "Stretch", "Granular", "One Shot (Spectral)" }, 1), prm ("Speed", 0.125f, 8.0f, 1.0f, "x", 0.35f),
                       choice ("Sync", { "Off", "Host Tempo" }, 0), prm ("Sample BPM", 0, 300, 0, "BPM"),
                       choice ("Formants", { "Shift", "Keep" }, 0), prm ("Transients", 0, 1, 1) })
          s.params.push_back (w);
      s.ins.push_back (pin ("Speed", SigType::Mod, SamplerNode::pSpeed));
      // v16.6: Sample playback engines, slicing, vintage repitch, release loop, bell filter (appended: indices stay)
      for (auto& w : { choice ("Engine", { "Sample", "Fragments", "Cycles" }, 0),
                       choice ("Character", { "Clean", "SP 12-bit 26k", "Lo-Fi 8-bit 22k", "Tape" }, 0),
                       choice ("Slice", { "Off", "Onsets", "1/16 Grid", "1/8 Grid", "Equal" }, 0), prmInt ("Slices", 1, 128, 16), prmInt ("Slice Key", 0, 127, 36),
                       choice ("Loop Release", { "Keep looping", "Play to end" }, 0),
                       prm ("Grain Size", 5, 500, 80, "ms", 0.45f), prm ("Density", 1, 120, 24, "/s", 0.5f), prm ("Spray", 0, 1, 0.1f),
                       prm ("Scan", -2, 2, 0, "x"), prm ("Spread", 0, 1, 0.2f), prmInt ("Cycles", 1, 16, 1),
                       prm ("Bell Freq", 20, 20000, 1000, "Hz", 0.3f), prm ("Bell Gain", -24, 24, 0, "dB"), prm ("Bell Q", 0.1f, 10, 0.9f, "", 0.4f) })
          s.params.push_back (w);
      s.ins.push_back (pin ("Scan", SigType::Mod, SamplerNode::pScan));
      // v48 formant engine: shift the spectral envelope independently of the pitch, and how strongly it is applied
      s.params.push_back (prm ("Formant Shift", -12, 12, 0, "st"));
      s.params.push_back (prm ("Formant Amt", 0, 1, 1));
      s.ins.push_back (pin ("Formant", SigType::Mod, SamplerNode::pFormantShift));
      // v58 Granular playback mode (Warp = Granular): grains played by the spectral engine
      s.params.push_back (prm ("Grain Pitch Rand", 0, 24, 0, "st"));
      s.params.push_back (choice ("Grain Quant", { "Off", "Semitones", "Octaves", "Oct + 5th" }));
      s.params.push_back (choice ("Freeze", { "Off", "On" }));
      // v29.27 One Shot hold: how much of the held sound is the partials + noise resynthesis, and its slow motion
      s.params.push_back (prm ("Hold Resynth", 0, 1, 1));
      s.params.push_back (prm ("Hold Motion", 0, 1, 0.3f));
      // v29.28: where the hold starts (0 = automatic) and Loom-style shaping of the held partials
      s.params.push_back (prm ("Hold Point", 0, 0.95f, 0));
      s.params.push_back (prmInt ("Hold Partials", 8, holdmodel::kP, holdmodel::kP));
      s.params.push_back (prm ("Hold Tilt", -12, 12, 0, "dB/oct"));
      s.params.push_back (prm ("Hold Odd/Even", -1, 1, 0));
      s.params.push_back (prm ("Hold Stretch", -1, 1, 0));
      s.editor = "sampler";
      reg<SamplerNode> (r, s);
      s.id="melodya"; s.name="MELODYA"; s.cat=Category::Spectral;
      s.help="Drop audio, drag notes vertically, Shift-drag for cents. Apply before playback or export.";
      reg<SamplerNode> (r, s); }

    { auto s = mk ("resynth", "Resynth", Category::Spectral,
                   "Resynthesis engine: pitch-tracked analysis into 128 harmonics + spectral envelope + noise residual AND 48 tracked inharmonic partials. "
                   "Harmonic mode: formant preserve/shift, A/B spectral morph (load a second sample), odd/even, harmonic shift, 8-voice unison. "
                   "Partials mode: inharmonic resynthesis (bells, metals) with stretch. Time-scan / loop / freeze, blur, brightness, pitch tracking. Double-click to load audio.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 2, 1),
                   prmInt ("Root", 0, 128, 0), prm ("Position", 0, 1, 0), prm ("Speed", -4, 4, 1, "x"),
                   choice ("Playback", { "One-shot", "Loop", "Scan" }, 1), prmInt ("Harmonics", 1, ResynthData::H, ResynthData::H),
                   prm ("Tonal", 0, 2, 1), prm ("Noise", 0, 2, 1), choice ("Formant", { "Shift with pitch", "Preserve" }, 1),
                   prm ("Formant Shift", -24, 24, 0, "st"), prm ("Blur", 0, 1, 0), prm ("Brightness", -12, 12, 0, "dB/oct"),
                   prm ("Pitch Track", 0, 1, 0) };
      s.params[3].name = "Root (0=auto)";
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
                pin ("Position", SigType::Mod, 4), pin ("Formant", SigType::Mod, 11), pin ("Speed", SigType::Mod, 5) };
      s.outs = { pout ("Out", SigType::Audio) };
      addFMPort (s);
      s.params.push_back (choice ("Mode", { "Harmonic", "Partials (inharmonic)", "OG Model" }));
      s.params.push_back (prm ("Morph A/B", 0, 1, 0));
      s.params.push_back (prm ("Stretch", -1, 1, 0));
      s.params.push_back (prm ("Odd/Even", -1, 1, 0));
      s.params.push_back (prmInt ("Harm Shift", 0, 32, 0));
      s.params.push_back (prmInt ("Unison", 1, 8, 1));
      s.params.push_back (prm ("Detune", 0, 1, 0.3f));
      s.params.push_back (prm ("Stereo", 0, 1, 0.6f));
      // v14: loop region (Loop playback wraps inside it, One-shot stops at its end); 0..1 = whole sample as before
      s.params.push_back (prm ("Loop Start", 0, 1, 0)); s.params.push_back (prm ("Loop End", 0, 1, 1));
      s.ins.push_back (pin ("Morph", SigType::Mod, ResynthNode::pMorph));
      s.editor = "resynth";
      s.hidden = true;            // v16.10: replaced by Resynth X (old patches are converted when they load)
      reg<ResynthNode> (r, s); }

    { auto s = mk ("spectral_filter", "Spectral Filter", Category::Filter,
                   "Spectral filter + rez in one module (STFT). 8 filter shapes incl. a drawable custom curve, plus a resonance "
                   "stage (peak, harmonic comb that tracks the note, or drawable). Spectral smear, freeze, tilt. Latency = FFT size.");
      s.params = { choice ("Filter", { "Low Pass", "High Pass", "Band Pass", "Band Reject", "Comb", "Phaser", "Formant", "Custom" }, 7),
                   prm ("Cutoff", -36, 136, 136, "pitchHz"), prm ("Width", 0.1f, 6, 1, "oct"), prm ("Slope", 3, 96, 24, "dB/oct", 0.6f),
                   prm ("Key Track", 0, 1, 0), choice ("Rez", { "Off", "Peak", "Harmonic", "Custom" }, 3),
                   prm ("Rez Freq", 10, 136, 136, "pitchHz"), prm ("Rez Amount", 0, 36, 12, "dB"), prm ("Rez Width", 0.02f, 2, 0.15f, "oct", 0.5f),
                   prm ("Rez Key", 0, 1, 1), prm ("Tilt", -12, 12, 0, "dB/oct"), prm ("Smear", 0, 0.99f, 0), choice ("Freeze", { "Off", "On" }),
                   prm ("Mix", 0, 1, 1), choice ("FFT Size", { "1024", "2048", "4096" }, 1), prm ("Output", -24, 24, 0, "dB"),
                   prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 1), pin ("Rez Freq", SigType::Pitch, 6), pin ("Rez Amt", SigType::Mod, 7),
                pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Freeze", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.editor = "specfilter";
      reg<SpectralFilterNode> (r, s); }
}

} // namespace sg
