// =============================================================================
//  Spectra Grid - Sequencer / arpeggiator, Cross Mod, AM, Ring Mod
// =============================================================================
#include "SGSequencer.h"
#include "SGMusicalScale.h"
#include "SGGenerative.h"
#include "SGChronoflow.h"
#include "SGOscTools.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

const float kGridBeats[] = { 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f, 0.0625f };
const float kSpeeds[] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
const std::vector<std::vector<int>> kChords = { { 0 }, { 0, 12 }, { 0, 7 }, { 0, 4, 7 }, { 0, 3, 7 }, { 0, 5, 7 }, { 0, 4, 7, 11 }, { 0, 3, 7, 10 }, { 0, 7, 12 } };
}

//==============================================================================
std::vector<float> SeqPattern::flatten() const
{
    std::vector<float> f { -21.f, lengthBeats };
    f.reserve (1 + notes.size() * 17);
    for (auto& n : notes) { f.push_back (n.start); f.push_back (n.len); f.push_back ((float) n.pitch); f.push_back (n.vel); f.push_back (n.prob); f.push_back ((float) n.ratchet); f.push_back ((float) ((n.slide ? 1 : 0) | (n.muted ? 2 : 0))); f.insert(f.end(),{float(n.every),float(n.phase),float(n.condition),n.pitchMid,n.pitchEnd,n.velocitySpread,n.timingSpread,n.lengthSpread,n.repeatGate,float(n.pitchOctaves)}); }
    return f;
}

SeqPattern SeqPattern::fromFlat (const std::vector<float>& f)
{
    SeqPattern p;
    if (f.empty()) return p;
    const bool latest=f[0]==-21.f; const bool modern=latest||f[0]==-20.f; if(modern && f.size()<2) return p;
    p.lengthBeats = std::max (0.25f, f[modern?1:0]);
    const size_t stride=latest?17:modern?13:7;
    for (size_t i = modern?2:1; i + stride-1 < f.size(); i += stride)
    {
        const int flags = std::isfinite (f[i + 6]) ? (int) std::clamp (f[i + 6], 0.0f, 3.0f) : 0;
        p.notes.push_back ({ f[i], f[i + 1], (int) f[i + 2], f[i + 3], f[i + 4], std::max (1, (int) f[i + 5]), (flags & 1) != 0, (flags & 2) != 0 });
        if(modern) { auto& n=p.notes.back(); auto v=[&](int k,float lo,float hi){return std::isfinite(f[i+k])?std::clamp(f[i+k],lo,hi):0.f;}; n.every=std::max(1,int(v(7,1,32))); n.phase=int(v(8,0,31)); n.condition=int(v(9,0,2)); n.pitchMid=v(10,-24,24); n.pitchEnd=v(11,-24,24); n.velocitySpread=v(12,0,1); if(latest){n.timingSpread=v(13,0,1);n.lengthSpread=v(14,0,1);n.repeatGate=v(15,.05f,1);n.pitchOctaves=int(v(16,0,1));} }
    }
    p.sortNotes();
    return p;
}

std::vector<std::string> SequencerNode::gridNames() { return { "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T", "1/32T", "1/64" }; }

SeqPattern SequencerNode::demoPattern()
{
    SeqPattern p; p.lengthBeats = 4.0f;
    const int mel[16] = { 48, 60, 55, 63, 48, 60, 58, 67, 48, 60, 55, 63, 51, 58, 62, 70 };
    for (int i = 0; i < 16; ++i)
    {
        SeqNote n; n.start = (float) i * 0.25f; n.len = (i % 4 == 3) ? 0.2f : 0.12f; n.pitch = mel[i];
        n.vel = (i % 4 == 0) ? 1.0f : 0.65f; n.prob = (i == 7 || i == 13) ? 0.6f : 1.0f; n.ratchet = (i == 15) ? 3 : 1;
        n.slide = (i == 5);
        p.notes.push_back (n);
    }
    return p;
}

SequencerNode::SequencerNode (const NodeSpec& s) : Node (s)
{
    ui = demoPattern();
    pub.publish (std::make_unique<SeqPattern> (ui));
}

void SequencerNode::prepare (float s)
{
    Node::prepare (s);
    active.clear(); active.reserve (256);
    pending.clear(); pending.reserve (256);
    freeBeat = hostOrigin = lastEndBeat = 0.0;
    lastPlayMode = lastOutputMode = -1;
    lastStep = -1;
    wasRunning = hasStep = previousClock = previousReset = false;
    dirStep = brownStep = elapsedClock = trigSamples = endTrig = 0;
    outPitch = 60.0f;
    outVel = 0.0f;
    head.store (-1.0f, std::memory_order_relaxed);
}

float SequencerNode::gridBeats() const noexcept { return kGridBeats[std::clamp (pi (pGrid), 0, 7)]; }

void SequencerNode::setPattern (const SeqPattern& p)
{
    ui = p; ui.sortNotes();
    pub.publish (std::make_unique<SeqPattern> (ui));
    ++uiRevision;
}

int SequencerNode::quantize (int pitch) const noexcept
{
    return musicalscale::quantizeMidi(pitch,pi(pScale),pi(pRoot));
}

void SequencerNode::noteOnOut (int pitch, float vel, int samplesUntilOff, const Ctx& c, int offset, float mid, float end)
{
    pitch = std::clamp (pitch, 0, 127);
    const int mode = pi (pOutput);
    const uint8_t v = (uint8_t) std::clamp ((int) std::lround (vel * 127.0f), 1, 127);
    // retrigger: cut a still-sounding identical pitch first
    for (auto it = active.begin(); it != active.end();)
        if (it->pitch == pitch) { if (mode < 2 && c.gi->midiOut) c.gi->midiOut->push ({ c.gi->blockOffset + offset, 0x80, (uint8_t) pitch, 0, (uint8_t) (mode == 0 ? 3 : 1) }); it = active.erase (it); }
        else ++it;
    if (active.size() >= 250) return;
    if (mode < 2 && c.gi->midiOut) c.gi->midiOut->push ({ c.gi->blockOffset + offset, 0x90, (uint8_t) pitch, v, (uint8_t) (mode == 0 ? 3 : 1) });
    if (active.size() < 250) active.push_back ({ pitch, std::max (1, samplesUntilOff) });
    bendMid=mid; bendEnd=end; bendAge=0; bendLength=std::max(1,samplesUntilOff);
    outPitch = (float) pitch; outVel = vel; trigSamples = (int) (0.002f * c.sr) + 1;
}

void SequencerNode::allOff (const Ctx& c, int offset)
{
    const int mode = lastOutputMode >= 0 ? lastOutputMode : pi (pOutput);
    for (auto& a : active) if (mode < 2 && c.gi->midiOut) c.gi->midiOut->push ({ c.gi->blockOffset + offset, 0x80, (uint8_t) a.pitch, 0, (uint8_t) (mode == 0 ? 3 : 1) });
    active.clear(); pending.clear();
    trigSamples = endTrig = 0;
    outVel = 0.0f;
    hasStep = false; previousPlayed=false; bendMid=bendEnd=0;
}

void SequencerNode::stepEvent (int src, double delaySamples, const Ctx& c, int baseKey, double bps, long long cycle)
{
    if (pattern == nullptr) return;
    const float g = gridBeats();
    const float s0 = (float) src * g, s1 = s0 + g;
    const int mode = pi (pPlay);
    const float density = p (pDensity), gateScale = p (pGate), velScale = p (pVelScale);
    const float humT = p (pHumTime), humV = p (pHumVel), octJump = p (pOctJump);
    const auto& chord = kChords[(size_t) std::clamp (pi (pChord), 0, (int) kChords.size() - 1)];
    const float strumSamples = p (pStrum) * 0.001f * c.sr;
    const int numHeld = std::clamp (c.gi->numHeld, 0, (int) heldScratch.size());
    std::copy_n (c.gi->heldNotes, numHeld, heldScratch.begin());
    std::sort (heldScratch.begin(), heldScratch.begin() + numHeld);
    auto first = std::lower_bound (pattern->notes.begin(), pattern->notes.end(), s0,
                                  [] (const SeqNote& n, float beat) { return n.start < beat; });
    const float end = std::min (s1, pattern->lengthBeats);
    for (auto it = first; it != pattern->notes.end() && it->start < end; ++it)
    {
        const auto& n = *it;
        if (n.muted) continue;
        const auto key=gen::hash(uint32_t(pi(pSeed)) ^ gen::hash(uint32_t(cycle)) ^ gen::hash(uint32_t(it-pattern->notes.begin())));
        const bool play=gen::occurs(n.every,n.phase,cycle) && (n.condition==0 || (n.condition==1)==previousPlayed) && gen::unit(key)<n.prob*density;
        previousPlayed=play; if(!play) continue;
        int pitch = n.pitch;
        if (mode == 3)
        {
            if (numHeld == 0) continue;
            const int deg = n.pitch - 60, cnt = numHeld;
            const int idx = ((deg % cnt) + cnt) % cnt, oct = (deg - idx) / cnt;
            pitch = heldScratch[(size_t) idx] + 12 * oct;
        }
        else if (mode == 2 || pi (pKeyFollow) == 1) pitch += baseKey - 60;
        pitch += pi (pTranspose);
        if (octJump > 0.0f && rng.next01() < octJump * 0.5f) pitch += rng.next01() < 0.5f ? 12 : -12;
        if(n.pitchOctaves && gen::unit(key+7)<.25f) pitch+=12;
        pitch = quantize (pitch);
        float vel = clampf (n.vel * velScale * (1.f+n.velocitySpread*(2*gen::unit(key+1)-1)) * (1.0f + humV * 0.3f * rng.nextBi()), 0.02f, 1.0f);
        const double offBeats = (double) (n.start - s0);
        double delay = delaySamples + offBeats / bps + (double) humT * 0.012 * c.sr * rng.next01();
        delay += n.timingSpread * gen::unit(key+3)*.03*c.sr;
        double lenS = (double) n.len * gateScale / bps * (1+n.lengthSpread*(gen::unit(key+4)-.5f));
        if (n.slide) lenS += (double) g * 0.5 / bps;
        const int r = std::clamp (n.ratchet, 1, 128);
        for (int k = 0; k < r; ++k)
        {
            const double sub = lenS / (double) r;
            const float rv = vel * std::pow (p (pRatchetDecay), (float) k);
            for (size_t ci = 0; ci < chord.size(); ++ci)
                if (pending.size() < 250)
                    pending.push_back ({ quantize (pitch + chord[ci]), rv,
                                         (int) std::clamp (delay + (double) k * sub + (double) ci * strumSamples, 0.0, 1.0e9),
                                         (int) std::clamp (r > 1 ? sub * n.repeatGate : sub, 8.0, 1.0e9), n.pitchMid,n.pitchEnd });
        }
    }
}

void SequencerNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    if (c.n <= 0) return;
    const auto& g = *c.gi;
    const double bpm = std::isfinite (g.bpm) ? std::clamp (g.bpm, 1.0, 1000.0) : 120.0;
    const double speed = kSpeeds[std::clamp (pi (pSpeed), 0, 4)];
    const double bps = bpm * speed / (60.0 * c.sr);
    const int mode = pi (pPlay), outputMode = pi (pOutput), direction = pi (pDirection);
    const bool external = mode == 4;
    const auto wires = connectedIns.load (std::memory_order_relaxed);
    const bool armed = external ? (wires & 2u) != 0 : (wires & 1u) != 0;
    const bool oneShot = pi (pRepeat) == 1;
    const int pulseLength = (int) (0.002 * c.sr) + 1;
    const double hostBeat = std::isfinite (g.ppq) ? std::clamp (g.ppq, -1.0e9, 1.0e9) * speed : 0.0;
    const double grid = gridBeats();
    const double length = pattern ? std::max (0.25, (double) pattern->lengthBeats) : 4.0;
    const int steps = (int) std::clamp (std::ceil (length / grid - 1.0e-5), 1.0, (double) (INT32_MAX / 2));
    if (mode != lastPlayMode || outputMode != lastOutputMode)
    {
        allOff (c);
        wasRunning = false;
        freeBeat = hostOrigin = 0.0;
        lastPlayMode = mode;
        lastOutputMode = outputMode;
    }
    else if (mode == 0 && wasRunning && std::abs (hostBeat - lastEndBeat) > grid * 0.5)
    {
        allOff (c);
        wasRunning = false;
        hostOrigin = 0.0;
    }
    lastEndBeat = hostBeat + bps * c.n;

    const auto schedule = [&] (long long position, double rate)
    {
        if (oneShot && position >= steps) { lastStep = position; return; }
        const int k = (int) ((position % steps + steps) % steps);
        int src = k;
        switch (direction)
        {
            case 1: src = steps - 1 - k; break;
            case 2:
            {
                const int period = std::max (1, 2 * steps - 2);
                const int m = (int) ((position % period + period) % period);
                src = m < steps ? m : period - m;
                break;
            }
            case 3: src = (int) (rng.next01() * (float) steps) % steps; break;
            case 4:
                brownStep = ((brownStep + (int) std::lround (rng.nextBi() * 1.4f)) % steps + steps) % steps;
                src = brownStep;
                break;
        }
        if (k == 0) endTrig = pulseLength;
        const int baseKey = g.numHeld > 0 ? g.heldNotes[g.numHeld - 1] : g.lastKey;
        const double delay = ! external && (position & 1) ? (double) p (pSwing) * grid * 0.5 / rate : 0.0;
        stepEvent (src, delay, c, baseKey, rate, position / steps);
        dirStep = src;
        lastStep = position;
    };

    float playhead = -1.0f;
    for (int i = 0; i < c.n; ++i)
    {
        const bool run = armed && (!(wires & 1u) || SG_IN (0, 0)[i] > 0.0f) && (mode == 0 ? g.playing : mode == 2 || mode == 3 ? g.numHeld > 0 : true);
        const bool clock = SG_IN (1, 0)[i] > 0.0f;
        const bool reset = SG_IN (2, 0)[i] > 0.0f;
        const bool restart = reset && ! previousReset;
        const double beat = hostBeat + bps * i;
        if ((wasRunning && ! run) || restart)
        {
            allOff (c, i);
            wasRunning = false;
        }
        if (restart)
        {
            freeBeat = 0.0;
            hostOrigin = beat;
        }
        if (run && ! wasRunning)
        {
            hasStep = false;
            lastStep = -1;
            dirStep = brownStep = 0;
            elapsedClock = 0;
            if (mode != 0) freeBeat = 0.0;
        }
        wasRunning = run;
        if (run)
        {
            if (external)
            {
                if (clock && ! previousClock)
                {
                    const double clockRate = hasStep ? grid / std::max (1, elapsedClock) : bps;
                    schedule (lastStep + 1, clockRate);
                    hasStep = true;
                    elapsedClock = 0;
                }
                elapsedClock = std::min (elapsedClock + 1, 1000000000);
                playhead = hasStep && (! oneShot || lastStep < steps) ? (float) (dirStep * grid) : -1.0f;
            }
            else
            {
                const double elapsed = mode == 0 ? beat - hostOrigin : freeBeat;
                const double cycle = std::floor (elapsed / length);
                const double position = (elapsed - cycle * length) / grid;
                const auto step = (long long) cycle * steps + (int) std::clamp (position, 0.0, (double) (steps - 1));
                if (! hasStep || step != lastStep) schedule (step, bps);
                hasStep = true;
                freeBeat += bps;
                playhead = oneShot && step >= steps ? -1.0f : (float) ((dirStep + position - std::floor (position)) * grid);
            }
        }
        else playhead = -1.0f;
        previousClock = clock;
        previousReset = reset;

        for (size_t j = 0; j < active.size();)
        {
            auto& note = active[j];
            if (note.samplesLeft-- <= 0)
            {
                if (outputMode < 2 && g.midiOut)
                    g.midiOut->push ({ g.blockOffset + i, 0x80, (uint8_t) note.pitch, 0, (uint8_t) (outputMode == 0 ? 3 : 1) });
                active.erase (active.begin() + j);
            }
            else ++j;
        }
        for (size_t j = 0; j < pending.size();)
        {
            auto& note = pending[j];
            if (note.delay-- <= 0)
            {
                noteOnOut (note.pitch, note.vel, note.len - 1, c, i,note.mid,note.end);
                pending.erase (pending.begin() + j);
            }
            else ++j;
        }
        if (!run || !hasStep)
        {
            for (int j=0; j<6; ++j) SG_OUT(j, 0)[i] = 0.f;
            continue;
        }
        SG_OUT (0, 0)[i] = std::clamp(outPitch+gen::curve(float(bendAge)/bendLength,bendMid,bendEnd),0.f,127.f);
        if(bendAge<bendLength) ++bendAge;
        SG_OUT (1, 0)[i] = active.empty() ? 0.0f : 1.0f;
        SG_OUT (2, 0)[i] = active.empty() ? 0.0f : outVel;
        SG_OUT (3, 0)[i] = trigSamples > 0 ? 1.0f : 0.0f;
        SG_OUT (4, 0)[i] = (float) dirStep / (float) steps;
        SG_OUT (5, 0)[i] = endTrig > 0 ? 1.0f : 0.0f;
        if (trigSamples > 0) --trigSamples;
        if (endTrig > 0) --endTrig;
    }
    head.store (playhead, std::memory_order_relaxed);
    for (int port = 0; port < 6; ++port) copyToRight (out, port, c.n);
    displayValue.store (outPitch, std::memory_order_relaxed);
}

void SequencerNode::saveExtra (ExtraData& d) const { d.arrays["pattern"] = ui.flatten(); }
void SequencerNode::loadExtra (const ExtraData& d)
{
    auto it = d.arrays.find ("pattern");
    if (it != d.arrays.end()) setPattern (SeqPattern::fromFlat (it->second));
}

//==============================================================================
namespace
{
inline float oscWave (int w, float ph, float dt) noexcept
{
    switch (w)
    {
        case 0: return std::sin (ph * kTwoPi);
        case 1: return 1.0f - 4.0f * std::abs (ph - 0.5f);
        case 2: return 2.0f * ph - 1.0f - polyBlep (ph, dt);
        default: return (ph < 0.5f ? 1.0f : -1.0f) + polyBlep (ph, dt) - polyBlep (wrap01 (ph + 0.5f), dt);
    }
}

// Two cross-coupled oscillators. Both directions use the previous oversampled
// tick, giving a symmetric causal feedback loop without a graph-level delay.
struct CrossModNode : Node, DrawnWaveTarget
{
    enum Mode { fmAToB, fmBToA, crossFM, crossPM, ring, am, hardSync, syncFM };
    enum { aToB = 12, bToA, drawTarget };
    static constexpr int kDrawnWave = 4, oversample = 4;
    struct Osc
    {
        double phase = 0.0, previousOffset = 0.0;
        float feedback = 0.0f, bias = 0.0f;
    };
    struct Voice
    {
        Osc osc[2];
        float prevSync = 0.0f;
        Decimator2x first[3], second[3];
        BlepBuffer blep[3];
    };
    Voice voices[kMaxVoices] {};
    FMSlot fm;
    DrawnWave drawn[2];

    explicit CrossModNode (const NodeSpec& s) : Node (s) { fm.bind (s); MinBlep::warm(); }
    void setDrawnCycle (const std::vector<float>& cycle) override
    {
        const int target = std::clamp (pi (drawTarget), 0, 1);
        drawn[target].setCycle (cycle);
        setParam (3 + target, (float) kDrawnWave);
    }
    void beginBlock (const GlobalInfo&) override { for (auto& bank : drawn) bank.begin(); }
    void collectGarbage() override { for (auto& bank : drawn) bank.collect(); }
    void saveExtra (ExtraData& d) const override
    {
        drawn[0].save (d, "xmodDrawn");
        drawn[1].save (d, "xmodDrawnB");
    }
    void loadExtra (const ExtraData& d) override
    {
        drawn[0].load (d, "xmodDrawn");
        if (d.arrays.count ("xmodDrawnB") != 0) drawn[1].load (d, "xmodDrawnB");
        else if (pi (4) == kDrawnWave) drawn[1].load (d, "xmodDrawn");
    }
    void noteOn (int voice, const VoiceInfo&) override { voices[(size_t) voice] = Voice {}; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& state = voices[c.voice];
        const int wave[] { pi (3), pi (4) };
        const int mode = pi (7);
        const float tune = p (0) + p (1) * 0.01f, detune = std::exp2 (p (6) / 1200.0f);
        const float fmAmount = fm.active() ? p (fm.amt) : 0.0f;
        const int fmLaw = fm.mode >= 0 ? pi (fm.mode) : 0;
        const float depthAB = p (aToB), depthBA = p (bToA);
        const float mix = clampf (p (9), 0.0f, 1.0f), level = p (2);
        const double rate = (double) c.sr * oversample;
        const double limitHz = (double) c.sr * 0.46;
        const float dcStep = (float) (1.0 - std::exp (-2.0 * kPiD * 1.5 / rate));
        const bool syncB = mode == hardSync || mode == syncFM;
        const bool modulateA = mode == fmBToA || mode == crossFM;
        const bool modulateB = mode == fmAToB || mode == crossFM || mode == syncFM;
        const auto wrap = [] (double phase) { return phase - std::floor (phase); };
        const auto read = [&] (int index, double phase, double delta)
        {
            phase = wrap (phase);
            const double speed = std::min (0.49, std::abs (delta));
            if (wave[index] == kDrawnWave)
                return drawn[index].ready() ? drawn[index].read (phase, speed * rate, rate) : oscWave (0, (float) phase, (float) speed);
            return oscWave (wave[index], (float) phase, (float) speed);
        };
        for (int i = 0; i < c.n; ++i)
        {
            const float amount = clampf (SG_IN (1, 0)[i], 0.0f, 1.0f);
            const double base = std::clamp ((double) pitchToFreq (SG_IN (0, 0)[i] + tune), 0.0, limitHz);
            const double baseB = std::clamp (base * (double) std::max (0.01f, SG_IN (2, 0)[i]) * detune, 0.0, limitHz);
            const double baseA = fmAmount != 0.0f ? fmFreq ((float) base, SG_IN (fm.port, 0)[i], fmAmount, fmLaw) : base;
            const float sync = SG_IN (3, 0)[i];
            const double edge = sync > 0.0f && state.prevSync <= 0.0f
                ? std::clamp ((double) -state.prevSync / (sync - state.prevSync), 0.0, 0.999999) * oversample : -1.0;
            state.prevSync = sync;
            const auto combine = [=] (float a, float b)
            {
                if (mode == ring) return a * (1.0f - amount + b * amount);
                if (mode == am) return a * (1.0f - amount + (0.5f + 0.5f * b) * amount);
                return a + (b - a) * mix;
            };
            float samples[oversample][3] {};
            for (int sub = 0; sub < oversample; ++sub)
            {
                auto& a = state.osc[0];
                auto& b = state.osc[1];
                const double feedbackA = a.feedback, feedbackB = b.feedback;
                const double indexAB = 4.0 * amount * depthAB, indexBA = 4.0 * amount * depthBA;
                // Linear FM in Hz. Deviation tracks the modulating oscillator's
                // base pitch, so Amount is a pitch-relative FM index.
                const double hzA = baseA + (modulateA ? baseB * indexBA * feedbackB : 0.0);
                const double hzB = baseB + (modulateB ? base * indexAB * feedbackA : 0.0);
                const double stepA = std::clamp (hzA, -limitHz, limitHz) / rate;
                const double stepB = std::clamp (hzB, -limitHz, limitHz) / rate;
                const double pmA = mode == crossPM ? (indexBA / kTwoPi) * feedbackB : 0.0;
                const double pmB = mode == crossPM ? (indexAB / kTwoPi) * feedbackA : 0.0;
                const double speedA = stepA + pmA - a.previousOffset;
                const double speedB = stepB + pmB - b.previousOffset;
                a.previousOffset = pmA;
                b.previousOffset = pmB;
                const float ya = read (0, a.phase + pmA, speedA), yb = read (1, b.phase + pmB, speedB);
                a.bias += (ya - a.bias) * dcStep;
                b.bias += (yb - b.bias) * dcStep;
                a.feedback = clampf (ya - a.bias, -1.0f, 1.0f);
                b.feedback = clampf (yb - b.bias, -1.0f, 1.0f);
                samples[sub][0] = state.blep[0].process (combine (ya, yb));
                samples[sub][1] = state.blep[1].process (ya);
                samples[sub][2] = state.blep[2].process (yb);
                if (edge >= 0.0 && (int) edge == sub)
                {
                    const double frac = edge - sub;
                    const float beforeA = read (0, a.phase + stepA * frac + pmA, speedA);
                    const float beforeB = read (1, b.phase + stepB * frac + pmB, speedB);
                    const float afterA = read (0, pmA, speedA), afterB = read (1, pmB, speedB);
                    state.blep[0].addStep (combine (afterA, afterB) - combine (beforeA, beforeB), 1.0 - frac);
                    state.blep[1].addStep (afterA - beforeA, 1.0 - frac);
                    state.blep[2].addStep (afterB - beforeB, 1.0 - frac);
                    a.phase = wrap (stepA * (1.0 - frac));
                    b.phase = wrap (stepB * (1.0 - frac));
                    // v29: a sync edge restarts the whole coupled pair, not just the phases: the cross-FM feedback
                    // memory would otherwise carry the previous cycle's end state into the new one, and cross FM is
                    // sensitive enough for that to make every synced cycle different (inharmonic hash)
                    a.bias = 0.0f; b.bias = 0.0f;                      // the slow DC trackers restart too (else every cycle drifts)
                    a.feedback = clampf (afterA, -1.0f, 1.0f);
                    b.feedback = clampf (afterB, -1.0f, 1.0f);
                    a.previousOffset = 0.0; b.previousOffset = 0.0;
                    continue;
                }
                const double nextA = a.phase + stepA;
                if (syncB && stepA > 0.0 && nextA >= 1.0)
                {
                    const double fraction = std::clamp ((1.0 - a.phase) / stepA, 0.0, 1.0);
                    const float jump = read (1, pmB, speedB) - read (1, b.phase + stepB * fraction + pmB, speedB);
                    state.blep[0].addStep (jump * mix, 1.0 - fraction);
                    state.blep[2].addStep (jump, 1.0 - fraction);
                    b.phase = wrap (stepB * (1.0 - fraction));
                }
                else b.phase = wrap (b.phase + stepB);
                a.phase = wrap (nextA);
            }
            for (int port = 0; port < 3; ++port)
            {
                const float first = state.first[port].process (samples[0][port], samples[1][port]);
                const float second = state.first[port].process (samples[2][port], samples[3][port]);
                SG_OUT (port, 0)[i] = state.second[port].process (first, second) * (port == 0 ? level : 1.0f);
            }
        }
        for (int port = 0; port < 3; ++port) copyToRight (out, port, c.n);
    }
};
// AM and Ring modulators (modulator from input or an internal oscillator)
struct ModulatorNode : Node
{
    bool ring = false;
    struct V { double ph = 0; };
    V st[kMaxVoices];
    using Node::Node;
    // AM params:   0 Depth 1 Mode 2 Source 3 Rate 4 Rate Mode 5 Ratio 6 Mix
    // Ring params: 0 Mix 1 Character 2 Source 3 Rate 4 Rate Mode 5 Ratio 6 Leak
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const bool internal = pi (2) == 1;
        const bool noteRatio = pi (4) == 1;
        for (int i = 0; i < c.n; ++i)
        {
            float m[2];
            if (internal)
            {
                const float f = noteRatio ? pitchToFreq (SG_IN (2, 0)[i]) * p (5) : SG_IN (3, 0)[i];
                const float y = std::sin ((float) s.ph * kTwoPi);
                advancePhase (s.ph, f / c.sr);
                m[0] = m[1] = y;
            }
            else { m[0] = SG_IN (1, 0)[i]; m[1] = SG_IN (1, 1)[i]; }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = SG_IN (0, ch)[i];
                float y;
                if (! ring)
                {
                    const float d = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
                    switch (pi (1))
                    {
                        case 0: y = x * (1.0f - d + d * (0.5f + 0.5f * m[ch])); break;   // classic (unipolar)
                        case 1: y = x * (1.0f - d + d * m[ch]); break;                    // bipolar AM
                        default: y = x * (1.0f - d) + x * m[ch] * d; break;               // ring blend
                    }
                    y = x * (1.0f - p (6)) + y * p (6);
                }
                else
                {
                    const float mix = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
                    float r;
                    switch (pi (1))
                    {
                        case 1: r = 0.5f * (fastTanh ((x + m[ch]) * 1.6f) - fastTanh ((x - m[ch]) * 1.6f)) * 1.3f; break;   // diode bridge
                        case 2: r = (x + p (6) * 0.3f) * (m[ch] + p (6) * 0.3f); break;                                    // analog with carrier leak
                        default: r = x * m[ch]; break;
                    }
                    y = x * (1.0f - mix) + r * mix;
                }
                SG_OUT (0, ch)[i] = y;
            }
        }
    }
};
struct AMNode : ModulatorNode { AMNode (const NodeSpec& s) : ModulatorNode (s) { ring = false; } };
struct RingNode : ModulatorNode { RingNode (const NodeSpec& s) : ModulatorNode (s) { ring = true; } };
} // namespace

//==============================================================================
// Clocked, allocation-free generative CV modules. Each instance has isolated state.
struct GenerativeNode : Node {
    explicit GenerativeNode(const NodeSpec& s):Node(s), algorithm(resolve(s.id)) {}
    static int resolve(const std::string& id) { const char* ids[]={"gen_pulse_weave","gen_luck_gate","gen_weightless_dice","gen_cycle_key","gen_accent_bloom","gen_drift_walk","gen_chaos_seed","gen_tonic_spark","gen_root_journey","gen_organic_flow","gen_phase_journey","gen_memory_latch","gen_pattern_fern","gen_meter_braid","gen_echo_pulse","gen_grace_spark","gen_rhythm_prism","gen_pulse_mutation","gen_context_luck","gen_bias_orbit","gen_event_trail","gen_cell_bloom","gen_motif_drift","gen_chord_compass","gen_scale_harbor","gen_answer_line","gen_bass_atlas","gen_voice_thread","gen_motif_vault","gen_pitch_ribbon","gen_gesture_tide","gen_patch_compass"}; for(int i=0;i<32;++i) if(id==ids[i]) return i; return 0; }
    const int algorithm;
    uint32_t step=0; bool clock=false,reset=false; float value=0,gate=0,memory=0; uint32_t cells=1; std::array<float,64> history{};
    void prepare(float sampleRate) override { Node::prepare(sampleRate); step=0;clock=reset=false;value=gate=memory=0; }
    void process(const Ctx& c,const float* const* in,float* const* out) override {
        const int kind=algorithm, length=std::clamp(pi(1),1,64); const float amount=p(2);
        for(int i=0;i<c.n;++i){ bool clk=SG_IN(0,0)[i]>0, rst=SG_IN(1,0)[i]>0;
            if(rst&&!reset){step=0;value=gate=memory=0;cells=1;history.fill(0);}
            if(clk&&!clock && SG_IN(2,0)[i]<=0 && !rst){
                const float u=gen::unit(uint32_t(pi(0))^gen::hash(step)); gate=1;
                switch(kind){
                case 0: gate=gen::pulse(int(step%uint32_t(length)),int(amount*length+.5f),length);value=gate;break;
                case 1: gate=u<amount;value=gate;break;
                case 2: value=std::floor(u*length)/length;break;
                case 3: gate=step%length==0;value=gate;break;
                case 4: value=step%length==0?1.f:amount;break;
                case 5: value=std::clamp(memory+(u-.5f)*amount,0.f,1.f);break;
                case 6: value=std::clamp(3.6f*(memory==0?.37f:memory)*(1-(memory==0?.37f:memory)),0.f,1.f);break;
                case 7: { static constexpr int tones[]={0,4,7,12};value=60.f+pi(3)+tones[std::min(3,int(u*4))];break; }
                case 8: { static constexpr int roots[]={0,5,7,0};value=48.f+pi(3)+roots[(step/length)%4];break; }
                case 9: value=memory+(u-memory)*amount;break;
                case 10: value=float(step%length)/length;break;
                case 11: value=std::clamp(SG_IN(3,0)[i],0.f,1.f);break;
                case 12: gate=((step & (step>>1))==0);value=gate;break;
                case 13: gate=step%length==0 || step%std::max(1,length-1)==0;value=gate;break;
                case 14: gate=step%length < unsigned(std::max(1,int(amount*length)));value=gate;break;
                case 15: gate=step%length==0 || (step+1)%length==0;value=step%length==0?1:amount;break;
                case 16: value=(1-amount)*float(step%length)/length+amount*float((step*3)%length)/length;gate=value>.5f;break;
                case 17: gate=gen::pulse(int(step%length),int(amount*length),length) != (u<.05f);value=gate;break;
                case 18: gate=u<amount*std::clamp(SG_IN(3,0)[i],0.f,1.f);value=gate;break;
                case 19: value=std::pow(u, .25f+amount*3.75f);break;
                case 20: value=history[step%length];history[step%length]=SG_IN(3,0)[i];break;
                case 21: cells=(cells<<1)^(cells|(cells>>1));if(!cells)cells=1;value=float((cells>>(step%32))&1u);gate=value;break;
                case 22: {constexpr int t[]={0,4,7,4,0,7,4,12};value=static_cast<float>(60+pi(3)+t[(step+(u<amount?1:0))%8]);break;}
                case 23: {constexpr int t[]={0,5,7,0};value=static_cast<float>(60+pi(3)+t[(step/length)%4]);break;}
                case 24: {float x=SG_IN(3,0)[i];int root=60+pi(3);int best=root;float d=1e9f;for(int o=-4;o<=4;++o)for(int t:{0,2,4,5,7,9,11}){int n=root+12*o+t;if(n>=0&&n<=127&&std::abs(x-n)<d){best=n;d=std::abs(x-n);}}value=static_cast<float>(best);break;}
                case 25: {constexpr int t[]={7,4,0,4};value=static_cast<float>(72+pi(3)+t[step%4]);break;}
                case 26: {constexpr int t[]={0,0,5,7};value=static_cast<float>(36+pi(3)+t[(step/length)%4]);break;}
                case 27: {int root=60+pi(3);float target=memory?memory:root;float d=1e9f;for(int o=-1;o<=1;++o)for(int t:{0,4,7}){int n=root+12*o+t;float dist=std::abs(n-target)+(n==target?amount*12:0);if(dist<d){d=dist;value=static_cast<float>(n);}}break;}
                case 28: if(step<unsigned(length)||u<amount)history[step%length]=SG_IN(3,0)[i];value=history[step%length];break;
                case 29: value=amount*std::sin(float(step%length)*6.2831853f/length);break;
                case 30: value=std::sin(float(step%length)*3.14159265f/length)*amount;break;
                case 31: value=static_cast<float>(60+pi(3));gate=step%length==0;break;
                } memory=value; ++step;
            }
            clock=clk;reset=rst;SG_OUT(0,0)[i]=value;SG_OUT(1,0)[i]=clk?gate:0;
        } copyToRight(out,0,c.n);copyToRight(out,1,c.n);
    }
};

void registerSeqModules (Registry& r)
{
    const char* ids[]={"gen_pulse_weave","gen_luck_gate","gen_weightless_dice","gen_cycle_key","gen_accent_bloom","gen_drift_walk","gen_chaos_seed","gen_tonic_spark","gen_root_journey","gen_organic_flow","gen_phase_journey","gen_memory_latch","gen_pattern_fern","gen_meter_braid","gen_echo_pulse","gen_grace_spark","gen_rhythm_prism","gen_pulse_mutation","gen_context_luck","gen_bias_orbit","gen_event_trail","gen_cell_bloom","gen_motif_drift","gen_chord_compass","gen_scale_harbor","gen_answer_line","gen_bass_atlas","gen_voice_thread","gen_motif_vault","gen_pitch_ribbon","gen_gesture_tide","gen_patch_compass"};
    const char* names[]={"Pulse Weave","Luck Gate","Step Dice","Cycle Key","Accent Bloom","Drift Walk","Chaos Seed","Tonic Spark","Root Journey","Organic Flow","Phase Journey","Memory Latch","Pattern Fern","Meter Braid","Echo Pulse","Grace Spark","Rhythm Prism","Pulse Mutation","Context Luck","Bias Orbit","Event Trail","Cell Bloom","Motif Drift","Chord Compass","Scale Harbor","Answer Line","Bass Atlas","Voice Thread","Motif Vault","Pitch Ribbon","Gesture Tide","Patch Compass"};
    for(int k=0;k<32;++k){ auto s=mk(ids[k],names[k],Category::Generative,"Clocked generative signal. Seed, reset and freeze; bounded state, no AI.");
        s.params={prmInt("Seed",0,65535,1),prmInt("Length",1,64,16),prm("Amount",0,1,.5f),prmInt("Root",0,11,0)};
        s.ins={pin("Clock",SigType::Gate),pin("Reset",SigType::Gate),pin("Freeze",SigType::Gate),pin("Value",SigType::Mod)};
        s.outs={pout("Value",(k==7||k==8||(k>=22&&k<=27)||k==31)?SigType::Pitch:SigType::Mod),pout("Gate",SigType::Gate)};s.forceGlobal=true;reg<GenerativeNode>(r,s);
    }

    { auto s = mk ("chronoflow", "Chronoflow", Category::FX, "Stereo rhythmic effect sequencer. Double-click to edit dynamic lanes, step intensity and probability. Host or free clock; empty pattern passes audio unchanged.");
      s.ins = { pin ("In", SigType::Audio), pin ("Mix Mod", SigType::Mod) }; s.outs = { pout ("Out", SigType::Audio) };
      s.params = { prm ("Mix",0,1,1), prmInt ("New lane steps",1,128,16), choice ("Rate", {"1/4","1/8","1/16","1/32","1/8T","1/16T"},2), prm ("Swing",0,1,0), choice ("Clock", {"Host","Free"},0), prmInt ("Seed",0,65535,1), prm ("Smooth",1,40,5,"ms"), prm ("Feedback",0,.85f,.35f), prm ("Drive",0,8,3), prm ("Tone",40,18000,1800,"Hz",3) };
      s.forceGlobal=true; s.defaultGlobal=true; s.editor="chronoflow"; reg<ChronoflowNode>(r,s); }

    { auto s = mk ("sequencer", "Sequencer", Category::Note,
                   "Modern step sequencer / arpeggiator with a piano-roll pattern (double-click). Per-note velocity, probability, ratchets and slide; "
                   "Swing, scale lock, chords and strum. New instances wait for rising edges at Clock. Run is optional with Clock and required in all other modes. Reset restarts the pattern. "
                   "Choose Host Transport, Free Run, Hold Keys or Arpeggiate for other clock sources. Output selects patch signals, MIDI, or MIDI plus grid voices.");
      s.params = { choice ("Play", { "Host Transport", "Free Run", "Hold Keys", "Arpeggiate", "External Clock" }, 4), choice ("Grid", SequencerNode::gridNames(), 2),
                   choice ("Speed", { "x1/4", "x1/2", "x1", "x2", "x4" }, 2), prm ("Swing", 0, 0.75f, 0), prmInt ("Transpose", -24, 24, 0, "st"),
                   choice ("Direction", { "Forward", "Reverse", "Ping-Pong", "Random", "Brownian" }), prm ("Gate", 0.05f, 2, 1, "x"),
                   prm ("Velocity", 0, 2, 1, "x"), prm ("Humanize Time", 0, 1, 0), prm ("Humanize Vel", 0, 1, 0),
                   choice ("Scale", { "Off (chromatic)", "Major", "Minor", "Pent. Maj", "Pent. Min", "Dorian", "Mixolydian", "Harm. Minor", "Lydian", "Whole Tone" }),
                   choice ("Root", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }),
                   choice ("Output", { "Voices + MIDI", "MIDI only (plugins)", "Signals only" }, 2), prm ("Octave Jump", 0, 1, 0), prm ("Density", 0, 1, 1),
                   prm ("Ratchet Decay", 0.3f, 1, 0.8f), choice ("Chord", { "Off", "Octave", "Fifth", "Major", "Minor", "Sus4", "Maj7", "Min7", "Power" }),
                   prm ("Strum", 0, 120, 0, "ms"), choice ("Key Follow", { "Off", "On" }),
                   choice ("Pattern Playback", { "Loop", "One Shot" }), prmInt("Generation Seed",0,65535,1) };
      s.ins = { pin ("Run", SigType::Gate, -1, InMode::Replace, DefSrc::Constant, 0.0f),
                pin ("Clock", SigType::Gate), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Pitch", SigType::Pitch), pout ("Gate", SigType::Gate), pout ("Velocity", SigType::Mod), pout ("Trigger", SigType::Gate),
                 pout ("Step", SigType::Phase), pout ("Loop", SigType::Gate) };
      s.forceGlobal = true; s.isSink = true; s.midiNode = true; s.editor = "sequencer";
      reg<SequencerNode> (r, s); }

    { auto s = mk ("crossmod", "Cross Mod", Category::Osc,
                   "Two independently shaped oscillators with 4x oversampled through-zero FM and phase modulation. "
                   "Set depth in each direction, or select one-way FM, ring modulation, AM or hard sync. A and B output the individual modulated waves.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f),
                   choice ("Wave A", { "Sine", "Triangle", "Saw", "Square", "Drawn" }), choice ("Wave B", { "Sine", "Triangle", "Saw", "Square", "Drawn" }),
                   prm ("Ratio B", 0.125f, 16, 1.5f, "x", 0.4f), prm ("Detune B", -100, 100, 0, "ct"),
                   choice ("Mode", { "FM A>B", "FM B>A", "Cross FM", "Cross PM", "Ring", "AM", "Hard Sync", "Sync + FM" }, 2),
                   prm ("Amount", 0, 1, 0.3f), prm ("Mix A/B", 0, 1, 0.5f) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Amount", SigType::Mod, 8), pin ("Ratio B", SigType::Mod, 5), pin ("Sync", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio), pout ("A", SigType::Audio), pout ("B", SigType::Audio) };
      addFMPort (s);
      s.params.push_back (prm ("A to B", 0, 2, 1, "x"));
      s.params.push_back (prm ("B to A", 0, 2, 1, "x"));
      s.params.push_back (choice ("Draw Target", { "A", "B" }));
      s.editor = "osc";
      reg<CrossModNode> (r, s); }

    { auto s = mk ("am", "AM", Category::Mix, "Amplitude modulation: classic (unipolar), bipolar or ring blend. Modulator from the Mod input or an internal sine (Hz or note ratio).");
      s.params = { prm ("Depth", 0, 1, 0.5f), choice ("Mode", { "Classic", "Bipolar", "Ring Blend" }), choice ("Source", { "Mod Input", "Internal Sine" }, 1),
                   prm ("Rate", 0, 20000, 8, "Hz", 0.18f), choice ("Rate Mode", { "Hz", "Note Ratio" }), prm ("Ratio", 0.125f, 16, 1, "x", 0.4f), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Mod", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch),
                pin ("Rate", SigType::Mod, 3), pin ("Depth", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<AMNode> (r, s); }

    { auto s = mk ("ringmod", "Ring Mod", Category::Mix, "Ring modulator: clean, diode-bridge or analog (carrier leak). Modulator from input or internal sine (Hz or note ratio).");
      s.params = { prm ("Mix", 0, 1, 1), choice ("Character", { "Clean", "Diode", "Analog" }), choice ("Source", { "Mod Input", "Internal Sine" }, 1),
                   prm ("Rate", 0, 20000, 440, "Hz", 0.25f), choice ("Rate Mode", { "Hz", "Note Ratio" }, 1), prm ("Ratio", 0.125f, 16, 1.5f, "x", 0.4f), prm ("Leak", 0, 1, 0.2f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Mod", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch),
                pin ("Rate", SigType::Mod, 3), pin ("Mix", SigType::Mod, 0) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<RingNode> (r, s); }
}

} // namespace sg
