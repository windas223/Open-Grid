// =============================================================================
//  Spectra Grid - granular engine (live buffer or loaded sample)
// =============================================================================
#include "SGGranular.h"
#include "SGCurve.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

// params (v49: Skew, Rand Quant and Quality come after the FM pair that addFMPort appends)
enum GP { gSource, gPos, gSpray, gSize, gDensity, gPitch, gPitchRand, gPan, gReverse, gWindow, gFreeze, gKeyTrack, gMix, gLevel, gScan, gJitter,
          gMode, gStereoPitch, gPanMode, gFmAmt, gFmMode, gSkew, gRandQuant, gQuality };
// ports: 0 In, 1 Pitch, 2 Position, 3 Size, 4 Density, 5 Pitch(st), 6 Trigger, 7 Freeze

namespace
{
// ---- band-limited interpolation: 16-tap Kaiser-windowed sinc, 256 phases (+ slopes), 8 cut-offs for rates 1..2 ----
constexpr int kTaps = 16, kPh = 256, kCuts = 8;
struct SincBank
{
    std::vector<float> t, d;     // [cut][phase][tap]
    SincBank() : t ((size_t) kCuts * (kPh + 1) * kTaps), d ((size_t) kCuts * (kPh + 1) * kTaps)
    {
        auto bessel0 = [] (double x) { double s = 1, term = 1; for (int k = 1; k < 30; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); s += term; } return s; };
        const double beta = 7.5, i0b = bessel0 (beta);
        for (int c = 0; c < kCuts; ++c)
        {
            const double fc = 0.94 / (1.0 + (double) c / 7.0);
            for (int ph = 0; ph <= kPh; ++ph)
            {
                const double f = (double) ph / kPh;
                double h[kTaps], sum = 0;
                for (int k = 0; k < kTaps; ++k)
                {
                    const double x = (double) (k - 7) - f;
                    const double sx = std::abs (x) < 1e-9 ? 1.0 : std::sin (3.14159265358979 * fc * x) / (3.14159265358979 * fc * x);
                    const double r = x / 8.5;
                    const double w = std::abs (r) >= 1.0 ? 0.0 : bessel0 (beta * std::sqrt (1.0 - r * r)) / i0b;
                    h[k] = fc * sx * w; sum += h[k];
                }
                for (int k = 0; k < kTaps; ++k) t[((size_t) c * (kPh + 1) + (size_t) ph) * kTaps + (size_t) k] = (float) (h[k] / sum);
            }
            for (int ph = 0; ph < kPh; ++ph)
                for (int k = 0; k < kTaps; ++k)
                {
                    const size_t i = ((size_t) c * (kPh + 1) + (size_t) ph) * kTaps + (size_t) k;
                    d[i] = t[i + kTaps] - t[i];
                }
        }
    }
    static const SincBank& get() { static const SincBank b; return b; }
};

inline int cutFor (double r) noexcept { return r <= 1.0 ? 0 : std::min (kCuts - 1, (int) std::ceil (7.0 * (r - 1.0) - 1e-6)); }

// base points at logical sample 0; rp in [0, len); guards of >= 8 samples on both sides
inline float readSinc (const SincBank& sb, const float* base, double rp, int cut) noexcept
{
    const double fl = std::floor (rp);
    const int i0 = (int) fl;
    const float pf = (float) (rp - fl) * (float) kPh;
    const int p0 = std::min (kPh - 1, (int) pf);
    const float fr = pf - (float) p0;
    const size_t o = ((size_t) cut * (kPh + 1) + (size_t) p0) * kTaps;
    const float* t = sb.t.data() + o; const float* dd = sb.d.data() + o;
    const float* x = base + i0 - 7;
    float acc = 0.0f;
    for (int k = 0; k < kTaps; ++k) acc += x[k] * (t[k] + fr * dd[k]);
    return acc;
}
inline float readHermite (const float* b, double rp) noexcept
{
    const int i0 = (int) rp; const float fr = (float) (rp - i0);
    const float xm = b[i0 - 1], x0 = b[i0], x1 = b[i0 + 1], x2 = b[i0 + 2];
    const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * fr + c2) * fr + c1) * fr + x0;
}
inline double wrapPos (double rp, double len) noexcept
{
    if (rp >= 0.0 && rp < len && std::isfinite (len)) return rp;
    if (!std::isfinite (rp) || !std::isfinite (len) || len <= 0.0) return 0.0;
    const double wrapped = std::fmod (rp, len);
    const double position = wrapped < 0.0 ? wrapped + len : wrapped;
    return position < len ? position : 0.0;
}

// ---- grain windows as tables (linear interpolation), with mean / mean-square for the overlap gain ----
constexpr int kWinTypes = 9, kWinN = 1024;
float windowFormula (int type, float t) noexcept
{
    constexpr float pi = 3.14159265358979f;
    switch (type)
    {
        case 1: return 1.0f - std::abs (2.0f * t - 1.0f);
        case 2: { const float a = 0.25f; if (t < a) return 0.5f - 0.5f * std::cos (pi * t / a); if (t > 1 - a) return 0.5f - 0.5f * std::cos (pi * (1 - t) / a); return 1.0f; }
        case 3: { const float x = (t - 0.5f) / 0.16f; const float e = std::exp (-0.5f * x * x), e0 = std::exp (-0.5f * (0.5f / 0.16f) * (0.5f / 0.16f)); return std::max (0.0f, (e - e0) / (1.0f - e0)); }
        case 4: { const float a = t < 0.03f ? t / 0.03f : std::exp (-(t - 0.03f) * 5.0f); return t > 0.92f ? a * (1.0f - t) / 0.08f : a; }
        case 5: return t < 0.97f ? t / 0.97f : (1.0f - t) / 0.03f;
        case 6: return t < 0.03f ? t / 0.03f : (1.0f - t) / 0.97f;
        case 7: { const float a = t < 0.97f ? t / 0.97f : (1.0f - t) / 0.03f; return std::sin (0.5f * pi * a); }
        case 8: { const float a = t < 0.03f ? t / 0.03f : (1.0f - t) / 0.97f; return std::sin (0.5f * pi * a); }
        default: return 0.5f - 0.5f * std::cos (2.0f * pi * t);
    }
}
struct WinBank
{
    float w[kWinTypes][kWinN + 2] {};
    float mean[kWinTypes] {}, meanSq[kWinTypes] {};
    WinBank()
    {
        for (int ty = 0; ty < kWinTypes; ++ty)
        {
            double m = 0, m2 = 0;
            for (int i = 0; i <= kWinN; ++i) { const float v = windowFormula (ty, (float) i / kWinN); w[ty][i] = v; if (i < kWinN) { m += v; m2 += (double) v * v; } }
            w[ty][0] = 0.0f; w[ty][kWinN] = 0.0f; w[ty][kWinN + 1] = 0.0f;   // every window starts and ends at 0: no clicks
            mean[ty] = (float) (m / kWinN); meanSq[ty] = (float) (m2 / kWinN);
        }
    }
    // skew moves the window's peak (-1: at the start, +1: at the end) without changing its length
    inline float at (int ty, float skew, float t) const noexcept
    {
        if (skew != 0.0f)
        {
            const float pk = 0.5f + 0.45f * skew;
            t = t < pk ? 0.5f * t / pk : 0.5f + 0.5f * (t - pk) / (1.0f - pk);
        }
        const float x = clampf (t, 0.0f, 1.0f) * (float) kWinN;
        const int i = std::min (kWinN - 1, (int) x);
        const float fr = x - (float) i;
        return w[ty][i] + fr * (w[ty][i + 1] - w[ty][i]);
    }
    static const WinBank& get() { static const WinBank b; return b; }
};

// fill kPad guard samples on both sides from the circular content (data holds kPad + len + kPad)
void fillGuards (std::vector<float>& v, int len)
{
    constexpr int P = 16;
    if (len <= 0 || v.size() < size_t (len) + 2 * P) return;
    for (int i = 0; i < P; ++i)
    {
        v[(size_t) i] = v[(size_t) (P + ((i - P) % len + len) % len)];
        v[(size_t) (P + len + i)] = v[(size_t) (P + (i % len))];
    }
}
} // namespace

std::atomic<const Node*> GranularNode::previewSolo { nullptr };
namespace { std::atomic<uint64_t> gGranularIds { 1 }; }

GranularNode::~GranularNode()
{
    const Node* expected = this;
    GranularNode::previewSolo.compare_exchange_strong (expected, nullptr);
    if (job) { job->cancel.store (true); if (job->th.joinable()) job->th.join(); }
}

void GranularNode::collectGarbage()
{
    samplePub.collect(); warpPub.collect(); mipPub.collect(); stPub.collect();
    if (job && job->done.load())
    {
        if (job->th.joinable()) job->th.join();
        if (job->result && uiData && job->result->id == uiData->id) { stPub.publish (std::move (job->result)); stState.store (2); }
        else if (stState.load() == 1) stState.store (0);
        job.reset();
    }
    // the spectral analysis runs only when Stretch mode is used (it costs about 2 MB per second of audio)
    if (pi (gMode) == 2 && ! job && uiData && uiData->length() >= 64 && uiData->id != analysedId)
    {
        job = std::make_unique<Job>();
        job->id = uiData->id; analysedId = uiData->id; stState.store (1);
        auto src = uiData; Job* jb = job.get();
        jb->th = std::thread ([jb, src]
        {
            const float* l = src->ch[0].data();
            const float* r = src->ch[1].empty() ? l : src->ch[1].data();
            auto a = stretch::Analysis::analyze (l, r, src->length(), src->sampleRate, &jb->cancel, 3600.0);
            if (a && ! jb->cancel.load())
            {
                auto pk = std::make_unique<StretchPack>();
                pk->a = std::move (a); pk->players.resize (kMaxVoices); pk->id = src->id;
                jb->result = std::move (pk);
            }
            jb->done.store (true);
        });
    }
}

// v57 Stretch mode: the grains are played by the Sampler's spectral engine (sinusoids + residual filterbank). The
// player runs through the sample at Scan speed (0 = a spectral freeze: the sound holds, still alive); each grain
// event (Density) jumps to Position + Spray with a crossfade of Size, and may pick a new pitch (Pitch Rand, Rand
// Quant). Pitch, Key Track and the Pitch input transpose without changing the speed.
void GranularNode::processStretch (const Ctx& c, const float* const* in, float* const* out, VoiceState& s)
{
    auto& pl = stp->players[(size_t) c.voice];
    const auto& A = *stp->a;
    const int len = std::min (sample->length(), A.length);
    const float* dl = sample->ch[0].data();
    const float* dr = sample->ch[1].empty() ? dl : sample->ch[1].data();
    const double srRatio = (double) sample->sampleRate / (double) c.sr;
    const bool preview = previewPlaying.load (std::memory_order_relaxed);
    const bool freeze = pi (gFreeze) == 1 || SG_IN (7, 0)[0] > 0.0f;
    double scan = preview ? (double) previewSpeed.load (std::memory_order_relaxed) * (double) len / (double) sample->sampleRate : (double) std::abs (p (gScan));
    if (freeze) scan = 0.0;
    stretch::Player::Settings st;
    st.startS = 0; st.endS = len - 1; st.loopMode = 1; st.loopS = 0; st.loopE = len - 1;
    st.xfade = 0.03 * sample->sampleRate; st.outRate = c.sr; st.unitySpeed = st.unityPitch = srRatio;
    st.transients = scan < 0.05 ? 0.0f : 1.0f;                 // a freeze must not jump on to the next attack
    const float spray = p (gSpray), pitchRand = p (gPitchRand), jitter = p (gJitter), lvl = p (gLevel);
    float mix = p (gMix);
    if ((connectedIns.load (std::memory_order_relaxed) & 1u) == 0) mix = 1.0f;
    const int quant = pi (gRandQuant);
    const bool keyTrack = pi (gKeyTrack) == 1;
    const double base = (double) clampf (SG_IN (2, 0)[0], 0.0f, 1.0f) * (len - 1);
    if (! s.stOn)
    {
        pl.reset (A, st, std::clamp (base, 0.0, (double) len - 2.0), 1);
        s.stOn = true; s.stScan = 0; s.stUntil = 0;
    }
    float tl[stretch::Player::kTick], tr[stretch::Player::kTick];
    for (int i0 = 0; i0 < c.n;)
    {
        const int m = std::min (c.n - i0, stretch::Player::kTick);
        // grain events
        const float density = clampf (SG_IN (4, 0)[i0], 0.1f, 1000.0f);
        const float sizeMs = clampf (SG_IN (3, 0)[i0], 2.0f, 2000.0f);
        s.stUntil -= m;
        const double virt = std::fmod (base + s.stScan + 4.0 * len, (double) len);
        if (s.stUntil <= 0.0)
        {
            const double interval = (double) c.sr / density;
            s.stUntil += interval * (1.0 + jitter * s.rng.nextBi() * 0.9);
            if (s.stUntil < 1.0) s.stUntil = 1.0;
            if (spray > 0.001f || pitchRand > 0.01f)
            {
                double target = virt + (double) spray * s.rng.nextBi() * 0.5 * len;
                target = std::fmod (target + 4.0 * len, (double) len);
                float rnd = pitchRand * s.rng.nextBi();
                if (quant == 1) rnd = std::round (rnd);
                else if (quant == 2) rnd = 12.0f * std::round (rnd / 12.0f);
                else if (quant == 3) { const float c1 = 12.0f * std::round (rnd / 12.0f), c2 = 12.0f * std::round ((rnd - 7.0f) / 12.0f) + 7.0f; rnd = std::abs (c1 - rnd) <= std::abs (c2 - rnd) ? c1 : c2; }
                s.stSemis = rnd;
                const int xf = std::max (32, (int) std::min (sizeMs * 0.001 * c.sr, 0.9 * interval));
                pl.jumpCrossfade (A, std::min (target, (double) len - 2.0), xf);
            }
        }
        else if (! pl.crossfading() && spray <= 0.001f)
        {
            // Position moved (knob, modulation): follow it with a short crossfade
            double d = std::abs (pl.position() - virt); d = std::min (d, (double) len - d);
            if (d > 0.08 * sample->sampleRate) pl.jumpCrossfade (A, std::min (virt, (double) len - 2.0), (int) (0.03 * c.sr));
        }
        float semis = SG_IN (5, 0)[i0] + s.stSemis;
        if (keyTrack) semis += SG_IN (1, 0)[i0] - 60.0f;
        st.speed = scan * srRatio;
        st.pitch = std::exp2 ((double) semis / 12.0) * srRatio;
        pl.render (A, st, tl, tr, m, dl, dr, len);
        for (int t = 0; t < m; ++t)
        {
            const int i = i0 + t;
            SG_OUT (0, 0)[i] = (SG_IN (0, 0)[i] * (1.0f - mix) + tl[t] * mix) * lvl;
            SG_OUT (0, 1)[i] = (SG_IN (0, 1)[i] * (1.0f - mix) + tr[t] * mix) * lvl;
        }
        s.stScan += scan * m * srRatio;
        i0 += m;
    }
    if (preview && ! previewLoop.load (std::memory_order_relaxed) && base + s.stScan >= len - 1)
        previewPlaying.store (false, std::memory_order_release);
    if (c.voice == 0 || c.vi->index == c.voice)
        playhead.store ((float) (std::fmod (base + s.stScan, (double) len) / std::max (1, len - 1)));
}

std::shared_ptr<GranularNode::Mips> GranularNode::buildMips (const SampleData& d)
{
    auto m = std::make_shared<Mips>();
    const int n0 = d.length();
    if (n0 < 16) return m;
    for (int ch = 0; ch < 2; ++ch)
    {
        const auto& src = d.ch[ch].empty() ? d.ch[0] : d.ch[ch];
        m->ch[0][ch].assign ((size_t) (n0 + 2 * kPad), 0.0f);
        std::copy (src.begin(), src.begin() + n0, m->ch[0][ch].begin() + kPad);
        fillGuards (m->ch[0][ch], n0);
    }
    m->len[0] = n0; m->levels = 1;
    // half-band decimation (63-tap Blackman sinc at a quarter of the input rate), circular
    constexpr int H = 31;
    double h[2 * H + 1]; double hs = 0;
    for (int k = -H; k <= H; ++k)
    {
        const double x = 0.5 * k, sx = k == 0 ? 1.0 : std::sin (3.14159265358979 * x) / (3.14159265358979 * x);
        const double w = 0.42 + 0.5 * std::cos (3.14159265358979 * k / (H + 1)) + 0.08 * std::cos (2.0 * 3.14159265358979 * k / (H + 1));
        h[k + H] = 0.5 * sx * w; hs += h[k + H];
    }
    for (auto& v : h) v /= hs;
    for (int L = 1; L < kLevels; ++L)
    {
        const int pl = m->len[L - 1], nl = pl / 2;
        if (nl < 64) break;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* s = m->ch[L - 1][ch].data() + kPad;
            auto& out = m->ch[L][ch];
            out.assign ((size_t) (nl + 2 * kPad), 0.0f);
            // circularly extended copy, then only the non-zero taps of the half-band (centre + odd offsets)
            std::vector<float> ext ((size_t) (pl + 2 * H + 2));
            for (int j = 0; j < pl + 2 * H + 2; ++j) ext[(size_t) j] = s[((j - H) % pl + pl) % pl];
            float hf[H + 1]; for (int k = 0; k <= H; ++k) hf[k] = (float) h[k + H];
            for (int i = 0; i < nl; ++i)
            {
                const float* e = ext.data() + 2 * i + H;
                float acc = hf[0] * e[0];
                for (int k = 1; k <= H; k += 2) acc += hf[k] * (e[k] + e[-k]);
                out[(size_t) (kPad + i)] = acc;
            }
            fillGuards (out, nl);
        }
        m->len[L] = nl; m->levels = L + 1;
    }
    return m;
}

void GranularNode::prepare (float s)
{
    FMSlot fs; fs.bind (spec); fmPort = fs.port; fmAmtP = fs.amt; fmModeP = fs.mode;
    Node::prepare (s);
    (void) SincBank::get(); (void) WinBank::get();      // build the tables off the audio thread
    liveLen = (int) (s * 2.5f);
    vs.clear();
    reserveVoices (voiceReserve);
}

void GranularNode::reserveVoices (int n)
{
    const int len = liveLen;
    vs.ensure (n, [len] (VoiceState& st, int v)
    {
        for (auto& b : st.buf) b.assign ((size_t) (len + 2 * kPad), 0.0f);
        st.rng = Rng (0xC0FFEEu + (uint32_t) v * 977u);
    });
}

void GranularNode::noteOn (int v, const VoiceInfo&)
{
    auto* sp_ = vs.get (v);
    if (sp_ == nullptr) return;
    auto& s = *sp_;
    s.untilNext = 0; s.scan = 0; s.stOn = false; s.stScan = 0; s.stUntil = 0; s.stSemis = 0;
    // v49: grains of the previous note fade out over 4 ms instead of being cut (the old cut clicked)
    if (pi (gSource) == 1 || previewPlaying.load (std::memory_order_relaxed))
        for (auto& g : s.grains)
            if (g.active && g.fade < 0) { g.fade = 0; g.fadeLen = std::max (8, (int) (0.004f * sr)); }
}

float GranularNode::window (int type, float t) noexcept { return WinBank::get().at (std::clamp (type, 0, kWinTypes - 1), 0.0f, t); }

void GranularNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto* sp_ = vs.get (c.voice);
    if (sp_ == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
    auto& s = *sp_;
    if (const auto* solo = previewSolo.load (std::memory_order_relaxed); solo != nullptr && solo != this)
    {   // another sample player is being previewed: stay silent (the input still passes for effects use)
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * (1.0f - p (gMix));
        return;
    }
    if (pi (gMode) == 2)
    {
        const bool srcOk = (pi (gSource) == 1 || previewPlaying.load (std::memory_order_relaxed)) && sample != nullptr && sample->length() > 64;
        if (srcOk && stp != nullptr && stp->a != nullptr && stp->id == sample->id && c.voice < (int) stp->players.size()) { processStretch (c, in, out, s); return; }
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * (1.0f - p (gMix));   // analysing
        return;
    }
    const auto& SB = SincBank::get();
    const auto& WB = WinBank::get();
    const bool preview = previewPlaying.load (std::memory_order_relaxed);
    const bool useSample = (pi (gSource) == 1 || preview) && sample != nullptr && sample->length() > 16
                           && mips != nullptr && mips->levels > 0 && mips->len[0] == sample->length();
    if (useSample)
    {
        const auto serial = seekSerial.load (std::memory_order_acquire);
        if (serial != s.seenSeekSerial)
        {
            const double wanted = seekPosition.load (std::memory_order_relaxed);
            s.scan = wanted - (double) p (gPos);
            s.scan -= std::floor (s.scan);
            s.seenSeekSerial = serial;
        }
    }
    const bool freezeP = pi (gFreeze) == 1;
    const bool keyTrack = pi (gKeyTrack) == 1;
    const int win = std::clamp (pi (gWindow), 0, kWinTypes - 1);
    const float skew = std::clamp (p (gSkew), -1.0f, 1.0f);
    const int quant = pi (gRandQuant);
    const bool hq = pi (gQuality) == 0;
    const float spray = p (gSpray), pitchRand = p (gPitchRand), panSpread = p (gPan), revProb = p (gReverse);
    float mix = p (gMix);
    if (useSample && (connectedIns.load (std::memory_order_relaxed) & 1u) == 0) mix = 1.0f;
    const float lvl = p (gLevel), jitter = p (gJitter);
    const bool classic = pi (gMode) == 0;
    const float stereoPitch = p (gStereoPitch);
    const bool alternatePan = pi (gPanMode) == 1;
    const int srcLen = useSample ? mips->len[0] : liveLen;
    const float srcSr = useSample ? sample->sampleRate : c.sr;
    const int frameSize = kSpectralFrame;
    const auto& fft = FFT::get (frameSize);
    auto baseOf = [&] (int level, int ch) -> const float*
    {
        if (useSample) return mips->ch[level][ch].data() + kPad;
        return s.buf[ch].data() + kPad;
    };

    for (int i = 0; i < c.n; ++i)
    {
        const float inL = SG_IN (0, 0)[i], inR = SG_IN (0, 1)[i];
        const bool freeze = freezeP || SG_IN (7, 0)[i] > 0.0f;
        if (! useSample && ! freeze)
        {   // circular live buffer with mirrored guards, so the sinc reader never has to wrap
            const int w = s.write;
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& b = s.buf[ch]; const float x = ch == 0 ? inL : inR;
                b[(size_t) (kPad + w)] = x;
                if (w < kPad) b[(size_t) (kPad + liveLen + w)] = x;
                if (w >= liveLen - kPad) b[(size_t) (w - liveLen + kPad)] = x;
            }
            if (++s.write >= liveLen) s.write = 0;
        }

        // ---- spawn (sub-sample accurate: a grain due between two samples starts with that fractional age) ----
        const float density = clampf (SG_IN (4, 0)[i], 0.1f, 1000.0f);
        const float sizeMs = clampf (SG_IN (3, 0)[i], 2.0f, 2000.0f);
        const float trig = SG_IN (6, 0)[i];
        bool spawn = false; double startAge = 0.0;
        if (trig > 0.0f && s.prevTrig <= 0.0f) spawn = true;
        s.prevTrig = trig;
        s.untilNext -= 1.0;
        if (s.untilNext <= 0.0)
        {
            spawn = true;
            startAge = std::clamp (-s.untilNext, 0.0, 1.0);
            const double interval = (double) c.sr / density;
            s.untilNext = std::max (1.0, s.untilNext + interval * (1.0 + jitter * s.rng.nextBi() * 0.9));
        }
        if (spawn)
        {
            Grain* gp = nullptr;
            for (auto& g : s.grains) if (! g.active) { gp = &g; break; }
            int specSlot = -1;
            if (gp != nullptr && ! classic)
            {
                for (int k = 0; k < kSpecPool; ++k) if (! s.spec[k].used) { specSlot = k; break; }
                if (specSlot < 0) gp = nullptr;
            }
            if (gp != nullptr)
            {
                auto& g = *gp;
                float rnd = pitchRand * s.rng.nextBi();
                if (quant == 1) rnd = std::round (rnd);
                else if (quant == 2) rnd = 12.0f * std::round (rnd / 12.0f);
                else if (quant == 3)
                {
                    const float c1 = 12.0f * std::round (rnd / 12.0f), c2 = 12.0f * std::round ((rnd - 7.0f) / 12.0f) + 7.0f;
                    rnd = std::abs (c1 - rnd) <= std::abs (c2 - rnd) ? c1 : c2;
                }
                float semis = SG_IN (5, 0)[i] + rnd;
                if (keyTrack) semis += SG_IN (1, 0)[i] - 60.0f;
                if (fmPort >= 0 && p (fmAmtP) != 0.0f)
                {
                    const float fmRatio = fmFreq (1.0f, SG_IN (fmPort, 0)[i], p (fmAmtP), pi (fmModeP));
                    semis += 12.0f * std::log2 (std::max (0.001f, fmRatio));
                }
                const double rate = std::exp2 ((double) semis / 12.0) * (double) (srcSr / c.sr);
                const double spL = std::exp2 (-stereoPitch / 12.0), spR = std::exp2 (stereoPitch / 12.0);
                g.len = std::max (16, (int) (sizeMs * 0.001f * c.sr));
                if (! classic) g.len = std::min (g.len, frameSize);
                const float pos = clampf (SG_IN (2, 0)[i] + spray * s.rng.nextBi() * 0.5f, 0.0f, 1.0f);
                double start;
                if (useSample)
                {
                    double scanned = std::fmod ((double) pos + s.scan, 1.0);
                    if (scanned < 0.0) scanned += 1.0;
                    static const std::vector<SampleData::WarpMarker> noMarkers;
                    const auto& markers = warpMap != nullptr ? warpMap->markers : noMarkers;
                    double sourceAt = scanned;
                    if (! markers.empty())
                    {
                        const auto hi = std::lower_bound (markers.begin(), markers.end(), scanned,
                            [] (const SampleData::WarpMarker& marker, double t) { return marker.target < t; });
                        const double target0 = hi == markers.begin() ? 0.0 : (hi == markers.end() ? markers.back().target : (hi - 1)->target);
                        const double source0 = hi == markers.begin() ? 0.0 : (hi == markers.end() ? markers.back().source : (hi - 1)->source);
                        const double target1 = hi == markers.end() ? 1.0 : hi->target;
                        const double source1 = hi == markers.end() ? 1.0 : hi->source;
                        const double u = (scanned - target0) / std::max (1.0e-9, target1 - target0);
                        sourceAt = source0 + std::clamp (u, 0.0, 1.0) * (source1 - source0);
                    }
                    start = sourceAt * (double) (srcLen - 1);
                    // a grain centred on its position (not starting at it) keeps attacks where you put them
                    if (classic) start -= 0.5 * (double) g.len * rate;
                }
                else
                {
                    // v57: a grain may not read past the write head (long grains pitched up in Live mode read
                    // through it: clicks and garbage) - it is shortened instead
                    const double maxRate = std::max (1.0, rate * std::max (spL, spR));
                    if (classic) g.len = std::max (16, std::min (g.len, (int) (0.8 * liveLen / maxRate)));
                    const double need = classic ? (double) g.len * std::max (0.0, rate * std::max (spL, spR) - 1.0) + 16.0 : (double) frameSize;
                    const double maxBack = (double) liveLen - need - 256.0;
                    const double back = 64.0 + (double) pos * std::max (0.0, maxBack - 64.0);
                    start = (double) s.write - need - back;
                }
                start = wrapPos (start, (double) srcLen);
                g.classic = classic;
                const double rL = rate * spL, rR = rate * spR;
                // mip level: the source is read at a rate below 2 at that level, the sinc cut-off covers the rest
                int level = 0;
                if (useSample && hq) { const double mr = std::max (rL, rR); while (level + 1 < mips->levels && mr / (double) (1 << level) >= 2.0) ++level; }
                const double scale = 1.0 / (double) (1 << level);
                g.level = level;
                g.start = start * scale;
                g.rate[0] = rL * scale; g.rate[1] = rR * scale;
                g.cut[0] = cutFor (g.rate[0]); g.cut[1] = cutFor (g.rate[1]);
                g.frameOffset = (frameSize - g.len) / 2;
                g.spec = -1;
                if (! classic)
                {
                    g.spec = specSlot; s.spec[specSlot].used = true;
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        const float* b = baseOf (0, ch);
                        auto& spectrum = s.fft[ch];
                        for (int n = 0; n < frameSize; ++n)
                        {
                            const double rp = wrapPos (start + n, (double) srcLen);
                            const int ix = (int) rp; const float frac = (float) (rp - ix);
                            const float x = b[ix] + (b[ix + 1] - b[ix]) * frac;
                            const float w = 0.5f - 0.5f * std::cos (kTwoPi * (float) n / (float) frameSize);
                            spectrum[(size_t) n] = { x * w, 0.0f };
                        }
                        fft.perform (spectrum.data(), false);
                        auto& mapped = s.mapped[ch];
                        mapped.fill ({});
                        auto& rendered = s.spec[specSlot].audio[ch];
                        const double chRate = (ch == 0 ? rL : rR) * (double) (c.sr / srcSr);
                        for (int k = 1; k < frameSize / 2; ++k)
                        {
                            const float target = (float) k * (float) chRate;
                            const int dest = (int) target;
                            if (dest <= 0 || dest >= frameSize / 2) continue;
                            const float frac = target - (float) dest;
                            const auto z = spectrum[(size_t) k];
                            mapped[(size_t) dest] += z * (1.0f - frac);
                            if (dest + 1 < frameSize / 2) mapped[(size_t) (dest + 1)] += z * frac;
                        }
                        for (int k = 1; k < frameSize / 2; ++k) mapped[(size_t) (frameSize - k)] = std::conj (mapped[(size_t) k]);
                        mapped[0] = { 0.0f, 0.0f };
                        mapped[(size_t) frameSize / 2] = { mapped[(size_t) (frameSize / 2)].real(), 0.0f };
                        fft.perform (mapped.data(), true);
                        for (int n = 0; n < frameSize; ++n) rendered[(size_t) n] = mapped[(size_t) n].real() / (float) frameSize;
                    }
                }
                g.age = startAge; g.window = win; g.skew = skew; g.reverse = s.rng.next01() < revProb;
                g.fade = -1;
                const float pan = alternatePan ? panSpread * ((s.spawned & 1u) ? 1.0f : -1.0f) : panSpread * s.rng.nextBi();
                ++s.spawned;
                g.gl = std::sqrt (0.5f * (1.0f - pan)) * 1.41421f; g.gr = std::sqrt (0.5f * (1.0f + pan)) * 1.41421f;
                // overlap gain: coherent grains (same spot, same pitch) add in amplitude, scattered ones in power;
                // blend between the two by how coherent the cloud is, never boost a lone grain
                // v57: never more than the grains that can actually sound (at most 128 / 24): with huge Size x Density
                // the gain was set for thousands of grains and the cloud went 10 dB too quiet
                const float overlap = std::min (density * (float) g.len / c.sr, (float) (classic ? kMaxGrains : kSpecPool));
                // grains are coherent only when they read the same material in phase: no spray (a few ms at most),
                // no pitch scatter and a read rate matching how fast the position moves (scan speed / live delay)
                const double srcSpanS = (double) srcLen / (double) srcSr;
                const float sprayMs = spray * 0.5f * (float) srcSpanS * 1000.0f;
                const double moveRate = useSample ? (double) p (gScan) * (double) (srcSr / c.sr) : 1.0;
                const float coh = clampf (1.0f - sprayMs / 3.0f, 0.0f, 1.0f) * (pitchRand < 0.05f && stereoPitch < 0.05f ? 1.0f : 0.0f)
                                  * clampf (1.0f - 20.0f * (float) std::abs (moveRate - rate), 0.0f, 1.0f);
                const float gCoh = 1.0f / std::max (1.0f, overlap * WB.mean[win]);
                const float gInc = 1.0f / std::sqrt (std::max (1.0f, overlap * WB.meanSq[win] * 2.67f));
                g.amp = std::exp (coh * std::log (gCoh) + (1.0f - coh) * std::log (gInc));
                g.active = true;
            }
        }

        // ---- render ----
        float l = 0, r = 0;
        for (auto& g : s.grains)
        {
            if (! g.active) continue;
            const float t = (float) (g.age / (double) g.len);
            float w = WB.at (g.window, g.skew, t) * g.amp;
            if (g.fade >= 0) { w *= 1.0f - (float) g.fade / (float) g.fadeLen; if (++g.fade >= g.fadeLen) { g.age = g.len; } }
            if (g.classic)
            {
                const double a = g.reverse ? (double) g.len - 1.0 - g.age : g.age;
                const double lenL = useSample ? (double) mips->len[g.level] : (double) liveLen;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const double rp = wrapPos (g.start + a * g.rate[ch], lenL);
                    const float* b = baseOf (g.level, ch);
                    const float y = hq ? readSinc (SB, b, rp, g.cut[ch]) : readHermite (b, rp);
                    if (ch == 0) l += y * w * g.gl; else r += y * w * g.gr;
                }
            }
            else if (g.spec >= 0)
            {
                const int ai = (int) g.age;
                const int fi = std::clamp (g.frameOffset + (g.reverse ? g.len - 1 - ai : ai), 0, frameSize - 1);
                l += s.spec[g.spec].audio[0][(size_t) fi] * w * g.gl;
                r += s.spec[g.spec].audio[1][(size_t) fi] * w * g.gr;
            }
            g.age += 1.0;
            if (g.age >= (double) g.len)
            {
                g.active = false;
                if (g.spec >= 0) { s.spec[g.spec].used = false; g.spec = -1; }
            }
        }
        SG_OUT (0, 0)[i] = (inL * (1.0f - mix) + l * mix) * lvl;
        SG_OUT (0, 1)[i] = (inR * (1.0f - mix) + r * mix) * lvl;
    }
    if (useSample)
    {
        const float base = p (gPos);
        const double durS = std::max (0.01, (double) srcLen / (double) srcSr);
        if (preview)
        {
            s.scan += (double) previewSpeed.load (std::memory_order_relaxed) * (double) c.n / (double) c.sr;
            if (! previewLoop.load (std::memory_order_relaxed) && (double) base + s.scan >= 1.0)
            {
                s.scan = std::max (0.0, 1.0 - (double) base);
                previewPlaying.store (false, std::memory_order_release);
            }
            else if (previewLoop.load (std::memory_order_relaxed)) s.scan -= std::floor (s.scan);
        }
        else
        {
            // v49: Scan is the playback speed through the sample (1 = original speed, 0 = frozen, negative = backwards)
            s.scan += (double) p (gScan) * (double) c.n / (double) c.sr / durS;
            s.scan -= std::floor (s.scan);
        }
        if (c.voice == 0 || c.vi->index == c.voice)
            playhead.store (preview && ! previewLoop.load (std::memory_order_relaxed)
                                ? std::clamp (base + (float) s.scan, 0.0f, 1.0f)
                                : (float) std::fmod (base + s.scan, 1.0));
    }
}

void GranularNode::setSample (std::vector<float> left, std::vector<float> right, float sampleRate, const std::string& name)
{
    auto d = std::make_shared<SampleData>();
    d->ch[0] = std::move (left); d->ch[1] = std::move (right); d->sampleRate = sampleRate; d->name = name;
    d->id = gGranularIds.fetch_add (1);
    uiMarkers.clear();
    uiData = d;
    auto pub = std::make_unique<SampleData> (*d);
    auto mp = buildMips (*d);
    mipPub.publish (std::make_unique<Mips> (std::move (*mp)));
    samplePub.publish (std::move (pub));
    auto warp = std::make_unique<WarpMap>();
    warpPub.publish (std::move (warp));
}

void GranularNode::setWarpMarkers (std::vector<SampleData::WarpMarker> markers)
{
    if (! uiData) return;
    if (markers.size() > 256) markers.resize (256);
    std::sort (markers.begin(), markers.end(), [] (const auto& a, const auto& b) { return a.target < b.target; });
    constexpr float gap = 1.0f / 65536.0f;
    float lastSource = 0.0f, lastTarget = 0.0f;
    for (size_t i = 0; i < markers.size(); ++i)
    {
        const float remaining = (float) (markers.size() - i);
        markers[i].target = std::clamp (markers[i].target, lastTarget + gap, 1.0f - gap * remaining);
        markers[i].source = std::clamp (markers[i].source, lastSource + gap, 1.0f - gap * remaining);
        lastSource = markers[i].source; lastTarget = markers[i].target;
    }
    uiMarkers = std::move (markers);
    auto pub = std::make_unique<WarpMap>();
    pub->markers = uiMarkers;
    warpPub.publish (std::move (pub));
}

void GranularNode::saveExtra (ExtraData& d) const
{
    if (! uiData || uiData->length() == 0) return;
    // stored at most 30 s to keep presets reasonable
    const size_t n = std::min ((size_t) uiData->length(), (size_t) (uiData->sampleRate * 30.0f));
    d.arrays["sampleL"].assign (uiData->ch[0].begin(), uiData->ch[0].begin() + (long) n);
    if (! uiData->ch[1].empty()) d.arrays["sampleR"].assign (uiData->ch[1].begin(), uiData->ch[1].begin() + (long) n);
    d.arrays["sampleRate"] = { uiData->sampleRate };
    d.strings["sampleName"] = uiData->name;
    auto& markers = d.arrays["warpMarkers"];
    markers.reserve (uiMarkers.size() * 2);
    for (const auto& m : uiMarkers) { markers.push_back (m.source); markers.push_back (m.target); }
}

void GranularNode::loadExtra (const ExtraData& d)
{
    auto l = d.arrays.find ("sampleL");
    if (l == d.arrays.end()) return;
    auto r = d.arrays.find ("sampleR");
    auto sr_ = d.arrays.find ("sampleRate");
    auto nm = d.strings.find ("sampleName");
    setSample (l->second, r != d.arrays.end() ? r->second : l->second,
               sr_ != d.arrays.end() && ! sr_->second.empty() ? sr_->second[0] : 48000.0f,
               nm != d.strings.end() ? nm->second : "Sample");
    if (const auto it = d.arrays.find ("warpMarkers"); it != d.arrays.end())
    {
        std::vector<SampleData::WarpMarker> markers;
        for (size_t i = 0; i + 1 < it->second.size(); i += 2) markers.push_back ({ it->second[i], it->second[i + 1] });
        setWarpMarkers (std::move (markers));
    }
}

void registerGranularModules (Registry& r)
{
    NodeSpec s;
    s.id = "granular"; s.name = "Granular"; s.cat = Category::Granular;
    s.help = "Granular engine (v49 rewrite) with up to 128 grains per voice. Grains are read with a 16-tap band-limited sinc from a mip-mapped copy of the sample (no aliasing when pitched up, no dulling when pitched down; Quality = Eco uses cheaper Hermite reads), start between samples (no timing grit at high density), use click-free table windows with Skew, and are levelled by how coherent the cloud is, so dense clouds stay as loud as sparse ones. Scan is the playback speed through the sample (1 = original speed). Rand Quant snaps Pitch Rand to semitones, octaves or octaves + fifths. Previously: up to 64 grains per voice, two grain types. Classic: time-domain grains of any size (2 ms - 2 s) read with Hermite interpolation, pitch by playback rate. Spectral: each grain is one FFT frame, pitch-shifted by spectral-bin remapping so pitch and time stay independent (grains up to 2048 samples). Avenger-style controls: Position, Spray (random position), Size, Density, Pitch Rand, Reverse (grain direction probability), 9 grain windows (Hann, Triangle, Trapezoid, Gauss, Perc, Ramp Up / Down and rounded), Stereo Pitch (left / right detuned in opposite directions, up to an octave), Pan Spread with Random or Alternate panning, Scan, Jitter and Freeze. Live mode grains a rolling 2.5 s input buffer; Sample mode grains a loaded audio file (drag and drop) with a zoomable waveform, preview and warp anchors.";
    s.params = { choice ("Source", { "Live In", "Sample" }), prm ("Position", 0, 1, 0.2f), prm ("Spray", 0, 1, 0.1f),
                 prm ("Size", 2, 2000, 80, "ms", 0.4f), prm ("Density", 0.1f, 500, 20, "/s", 0.35f), prm ("Pitch", -24, 24, 0, "st"),
                 prm ("Pitch Rand", 0, 24, 0, "st"), prm ("Pan Spread", 0, 1, 0.5f), prm ("Reverse", 0, 1, 0),
                 choice ("Window", { "Hann", "Triangle", "Trapezoid", "Gauss", "Perc", "Ramp Up", "Ramp Down", "Ramp Up Round", "Ramp Down Round" }), choice ("Freeze", { "Off", "On" }),
                 choice ("Key Track", { "Off", "On" }, 1), prm ("Mix", 0, 1, 1), prm ("Level", 0, 2, 1), prm ("Scan", -2, 2, 1, "x"), prm ("Jitter", 0, 1, 0.3f),
                 choice ("Mode", { "Classic", "Spectral", "Stretch" }), prm ("Stereo Pitch", 0, 12, 0, "st"), choice ("Pan Mode", { "Random", "Alternate" }) };
    s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Position", SigType::Mod, gPos),
              pin ("Size", SigType::Mod, gSize), pin ("Density", SigType::Mod, gDensity), pin ("Pitch St", SigType::Mod, gPitch),
              pin ("Trigger", SigType::Gate), pin ("Freeze", SigType::Gate) };
    s.outs = { pout ("Out", SigType::Audio) };
    s.defaultGlobal = true;
    s.editor = "sample";
    addFMPort (s);
    // v49 (appended after the FM pair so stored patches keep their indices)
    s.params.push_back (prm ("Skew", -1, 1, 0));
    s.params.push_back (choice ("Rand Quant", { "Off", "Semitones", "Octaves", "Oct + 5th" }));
    s.params.push_back (choice ("Quality", { "HQ Sinc", "Eco" }));
    s.hidden = true;           // v58: replaced by the Sampler's Granular playback mode (old patches still load)
    reg<GranularNode> (r, s);
}

} // namespace sg
