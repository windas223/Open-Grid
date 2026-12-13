// =============================================================================
//  Spectra Grid - v5 modules: Code (Spectra Script) node, Trance Gate, MPE
// =============================================================================
#include "SGFaultGuard.h"
#include "SGNodesV5.h"
#include <cmath>
#include <cctype>
#include <cstdio>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

SigType sigFor (script::PortKind k)
{
    switch (k)
    {
        case script::PortKind::Audio: return SigType::Audio;
        case script::PortKind::Mod:   return SigType::Mod;
        case script::PortKind::Pitch: return SigType::Pitch;
        case script::PortKind::Gate:  return SigType::Gate;
    }
    return SigType::Audio;
}
}

//==============================================================================
// Code node
ScriptNode::ScriptNode (const NodeSpec& reg) : OwnedSpec (reg), Node (*own)
{
    for (auto& w : watch) w.store (0.0f);
    applySource (script::defaultSource());
}

void ScriptNode::rebuildSpec()
{
    NodeSpec& s = *own;
    s.ins.clear(); s.outs.clear(); s.params.clear();
    s.name = prog->name.empty() ? "Code" : prog->name;
    for (auto& d : prog->ins)
    {
        const auto def = d.kind == script::PortKind::Pitch ? DefSrc::NotePitch : d.kind == script::PortKind::Gate ? DefSrc::NoteGate : DefSrc::Constant;
        s.ins.push_back (pin (d.name, sigFor (d.kind), -1, InMode::Add, def, (float) d.def));
    }
    for (auto& d : prog->outs) s.outs.push_back (pout (d.name, sigFor (d.kind)));
    for (auto& d : prog->params)
    {
        if (s.params.size() >= 64) break;
        if (! d.choices.empty()) s.params.push_back (choice (d.name, d.choices, (int) d.defV));
        else s.params.push_back (prm (d.name, (float) d.minV, (float) d.maxV, (float) d.defV, d.unit));
    }
    s.defaultGlobal = prog->global;
    // parameter storage follows the spec (safe: this node is not running yet)
    const size_t np = s.params.size();
    params = std::make_unique<std::atomic<float>[]> (std::max<size_t> (np, 1));
    smPrev.assign (np, 0.0f); smNow.assign (np, 0.0f); smBlockPrev.assign (np, 0.0f); smBlockNow.assign (np, 0.0f);
    for (size_t i = 0; i < np; ++i) { params[i].store (s.params[i].defV); smPrev[i] = smNow[i] = s.params[i].defV; }
    // watched names for ui meter / led / scope
    watchNames.clear(); watchKind.clear(); watchIdx.clear(); scopeKind = -1;
    auto locate = [&] (const std::string& n, int& kind, int& idx)
    {
        if ((idx = prog->varIndex (n)) >= 0) { kind = 0; return true; }
        for (size_t i = 0; i < prog->ins.size(); ++i) if (prog->ins[i].name == n) { kind = 1; idx = (int) i; return true; }
        for (size_t i = 0; i < prog->outs.size(); ++i) if (prog->outs[i].name == n) { kind = 2; idx = (int) i; return true; }
        for (size_t i = 0; i < prog->params.size(); ++i) if (prog->params[i].name == n) { kind = 3; idx = (int) i; return true; }
        return false;
    };
    for (auto& u : prog->ui)
    {
        int k = -1, i = -1;
        if ((u.kind == "meter" || u.kind == "led" || u.kind == "value" || u.kind == "lcd") && (int) watchNames.size() < kMaxWatch && locate (u.a, k, i))
        { watchNames.push_back (u.a); watchKind.push_back (k); watchIdx.push_back (i); }
        if (u.kind == "scope" && scopeKind < 0 && locate (u.a, k, i) && k != 3) { scopeKind = k; scopeIdx = i; }
    }
    // v16.17: drawn wave tables (keep what was drawn when the names stay)
    {
        std::vector<std::string> names; std::vector<int> bufIdx; std::vector<std::vector<float>> data;
        for (auto& u : prog->ui)
            if (u.kind == "wavedraw")
                for (size_t b = 0; b < prog->bufs.size(); ++b)
                    if (prog->bufs[b].name == u.a)
                    {
                        names.push_back (u.a); bufIdx.push_back ((int) b);
                        std::vector<float> t (256);
                        bool kept = false;
                        for (size_t o = 0; o < tableNames.size(); ++o) if (tableNames[o] == u.a) { t = uiTables[o]; kept = true; }
                        if (! kept) for (int j = 0; j < 256; ++j) t[(size_t) j] = (float) std::sin (kTwoPi * j / 256.0);
                        data.push_back (t);
                    }
        tableNames = names; tableBuf = bufIdx; uiTables = data;
        publishTables();
    }
    // v16.9: wave() / spectrum() in @draw read the first output when no 'ui scope' picks something else
    if (scopeKind < 0 && prog->drawHeight > 0 && ! prog->outs.empty()) { scopeKind = 2; scopeIdx = 0; }
}

std::shared_ptr<const script::Program> ScriptNode::applySource (const std::string& src)
{
    source = src;
    auto p = script::compile (src);
    prog = p;
    if (p->ok() && p->fastSample.ok)
        if (auto& h = script::nativeHook()) h (p);
    rebuildSpec();
    if (preparedSr > 0 || sr > 0) prepare (sr);
    return p;
}

void ScriptNode::prepare (float sampleRate)
{
    Node::prepare (sampleRate);
    runaway.store (false, std::memory_order_relaxed);
    voiceMemoryLimited.store (false, std::memory_order_relaxed);
    if (faultWatch == nullptr) faultWatch = faultguard::acquire();
    states.assign ((size_t) kMaxVoices * 2, {});
    needInit.assign ((size_t) kMaxVoices, 0);
    dcBank.prepare (sampleRate);
    if (! ready) ready = std::make_unique<std::atomic<uint8_t>[]> ((size_t) kMaxVoices);
    for (int v = 0; v < kMaxVoices; ++v) ready[(size_t) v].store (0);
    if (! prog || ! prog->ok()) return;
    for (size_t i = 0; i < prog->params.size() && i < 65; ++i) paramVals[i] = p ((int) i);
    reserveVoices (voiceReserve);
}

size_t ScriptNode::safetyMemoryBytes (int voices, float) const noexcept
{
    if (!prog || !prog->ok()) return 0;
    size_t channelBytes = (prog->varInit.size() + size_t (prog->fastSample.nRegs)) * sizeof (double);
    for (const auto& buf : prog->bufs) channelBytes += size_t (buf.size) * sizeof (float);
    return std::min (size_t (64u * 1024u * 1024u), 2 * channelBytes * size_t (std::clamp (voices, 1, kMaxVoices)));
}

// voice states (and their delay buffers) only for the voices the patch can play
void ScriptNode::reserveVoices (int n)
{
    if (! prog || ! prog->ok() || ! ready) return;
    script::Env e; e.params = paramVals;
    double zeros[16] {}; e.in = zeros;
    e.bi[0] = sr; e.bi[1] = kPi; e.bi[2] = kTwoPi; e.bi[13] = 120; e.bi[17] = sr * 0.5; e.bi[18] = std::exp (1.0);
    constexpr size_t memoryBudget = 64u * 1024u * 1024u;
    size_t bytesPerChannel = (prog->varInit.size() + size_t (prog->fastSample.nRegs)) * sizeof (double);
    for (const auto& buf : prog->bufs) bytesPerChannel += size_t (buf.size) * sizeof (float);
    const auto voiceLimit = std::min (size_t (std::min (n, kMaxVoices)),
        memoryBudget / std::max<size_t> (1, 2 * bytesPerChannel));
    voiceMemoryLimited.store (voiceLimit < size_t (std::min (n, kMaxVoices)), std::memory_order_relaxed);
    for (int v = 0; v < int (voiceLimit); ++v)
    {
        if (ready[(size_t) v].load (std::memory_order_acquire)) continue;
        for (int ch = 0; ch < 2; ++ch)
        {
            const size_t k = (size_t) v * 2 + (size_t) ch;
            states[k].reset (*prog);
            if (prog->fastSample.ok) states[k].R.resize (size_t (prog->fastSample.nRegs));
            states[k].rng = 22222u + 7919u * (uint32_t) k;
            e.bi[3] = (double) ch; e.bi[4] = (double) v;
            script::run (prog->initCode, states[k], e);
        }
        ready[(size_t) v].store (1, std::memory_order_release);
    }
}

void ScriptNode::noteOn (int v, const VoiceInfo&) { if (v >= 0 && v < (int) needInit.size()) needInit[(size_t) v] = 1; }

void ScriptNode::publishTables()
{
    auto t = std::make_unique<Tables>();
    t->t = uiTables; t->version = ++tableVer;
    tables.publish (std::move (t));
}

void ScriptNode::setWaveDraw (int i, const std::vector<float>& t)
{
    if (i < 0 || i >= (int) uiTables.size() || t.empty()) return;
    auto& d = uiTables[(size_t) i];
    for (int j = 0; j < 256; ++j)
    {
        const float x = (float) j / 256.0f * (float) t.size();
        const int a = (int) x; const float f = x - (float) a;
        d[(size_t) j] = std::clamp (t[(size_t) a % t.size()] * (1.0f - f) + t[(size_t) (a + 1) % t.size()] * f, -1.0f, 1.0f);
    }
    publishTables();
}

void ScriptNode::beginBlock (const GlobalInfo&)
{
    curTables = tables.acquire();
    const size_t np = std::min<size_t> (prog ? prog->params.size() : 0, 65);
    for (size_t i = 0; i < np; ++i) paramVals[i] = p ((int) i);
}

void ScriptNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    const auto* P = prog.get();
    const int nOut = (int) spec.outs.size(), nIn = (int) spec.ins.size();
    const auto silence = [&]
    {
        for (int o = 0; o < nOut; ++o) for (int ch = 0; ch < 2; ++ch)
            std::fill_n (SG_OUT (o, ch), c.n, 0.0f);
    };
    if (P == nullptr || ! P->ok() || states.empty() || runaway.load (std::memory_order_relaxed))
    {
        silence();
        return;
    }
    const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
    if (! ready || ! ready[(size_t) v].load (std::memory_order_acquire))
    {
        for (int o = 0; o < nOut; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
        return;
    }
    const auto* vi = c.vi;
    const auto* gi = c.gi;
    script::Env e;
    e.params = paramVals;
    e.bi[0] = c.sr; e.bi[1] = kPi; e.bi[2] = kTwoPi; e.bi[4] = v;
    e.bi[5] = vi ? vi->pitchEnd : 60.0; e.bi[6] = 440.0 * std::exp2 ((e.bi[5] - 69.0) / 12.0);
    e.bi[7] = vi && vi->gate ? 1.0 : 0.0; e.bi[8] = vi ? vi->velocity : 0.0; e.bi[9] = vi ? vi->pressure : 0.0;
    e.bi[10] = vi ? vi->timbre : 0.0; e.bi[11] = vi ? vi->noteBend : 0.0; e.bi[12] = vi ? vi->lift : 0.0;
    e.bi[13] = gi ? gi->bpm : 120.0; e.bi[16] = gi && gi->playing ? 1.0 : 0.0; e.bi[17] = c.sr * 0.5; e.bi[18] = std::exp (1.0); e.bi[19] = c.n;
    e.bi[20] = gi ? gi->modWheel : 0.0; e.bi[21] = gi ? gi->pitchBend : 0.0;
    if (gi)                                                   // v38: host macros + MIDI CCs (any channel)
    {
        for (int k = 0; k < script::kBiNumMacros && k < kNumMacros; ++k) e.bi[script::kBiMacro + k] = gi->macros[k];
        for (int k = 0; k < 128; ++k) e.bi[script::kBiCC + k] = gi->cc[16][k];
    }
    const double beat0 = gi ? gi->ppq : 0.0, beatInc = (gi ? gi->bpm : 120.0) / 60.0 / c.sr;

    if (c.perVoice && needInit[(size_t) v])
    {
        needInit[(size_t) v] = 0;
        noteTime[v] = 0;
        dcBank.clearVoice (v);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto& s = states[(size_t) v * 2 + (size_t) ch];
            s.reset (*P);
            e.bi[3] = ch;
            double zeros[16] {}; e.in = zeros;
            if (!script::run (P->initCode, s, e, script::realtimeLoopBudget))
            {
                runaway.store (true, std::memory_order_relaxed);
                silence();
                return;
            }
        }
    }
    const bool scopeVoice = vi == nullptr || ! c.perVoice || vi->age >= scopeAge.load (std::memory_order_relaxed);
    if (scopeVoice && vi) scopeAge.store (vi->age, std::memory_order_relaxed);
    float scopeBuf[kMaxBlock];
    const int chans = P->mono ? 1 : 2;
    double inv[16] {};
    bool badOutput = false;
    for (int ch = 0; ch < chans; ++ch)
    {
        auto& s = states[(size_t) v * 2 + (size_t) ch];
        e.bi[3] = ch;
        e.in = inv;
        // v16.17: drawn tables into this voice's buffers when they changed
        if (curTables != nullptr && s.tableVersion != curTables->version && curTables->t.size() == tableBuf.size())
        {
            for (size_t k = 0; k < tableBuf.size(); ++k)
                if (tableBuf[k] >= 0 && tableBuf[k] < (int) s.bufs.size() && s.bufs[(size_t) tableBuf[k]].size() == curTables->t[k].size())
                    std::copy (curTables->t[k].begin(), curTables->t[k].end(), s.bufs[(size_t) tableBuf[k]].begin());
            s.tableVersion = curTables->version;
        }
        if (P->blockCode.size() > 1 && !script::run (P->blockCode, s, e, script::realtimeLoopBudget))
        {
            runaway.store (true, std::memory_order_relaxed);
            silence();
            return;
        }
        const auto& F = P->fastSample;
        if (F.ok && useFast)
        {
            // fast path: register code, state copied in / out around the block
            if ((int) s.R.size() != F.nRegs) { silence(); return; }
            double* R = s.R.data();
            std::copy (F.consts.begin(), F.consts.end(), R);
            for (size_t k = 0; k < s.vars.size(); ++k) R[(size_t) F.varBase + k] = s.vars[k];
            for (int k = 0; k < 16; ++k) R[F.outBase + k] = s.out[k];
            for (int k = 0; k < 65; ++k) R[F.parBase + k] = paramVals[k];
            for (int k = 0; k < script::kBiSlots; ++k) R[F.biBase + k] = e.bi[k];
            script::runPre (F, R, s);                         // v46: work the optimizer moved out of the sample loop
            double* rin = R + F.inBase; double* rout = R + F.outBase; double* rv = R + F.varBase;
            const auto nat = script::nativeEnabled().load (std::memory_order_relaxed) ? P->native.load (std::memory_order_acquire) : nullptr;
            if (s.bufPtr.size() != s.bufs.size()) { silence(); return; }
            const script::NativeCtx nctx { s.bufPtr.data(), s.bufLen.data(), &s.rng, script::nativeCallFn };
            auto sampleLoop = [&]
            {
            for (int i = 0; i < c.n; ++i)
            {
                for (int k = 0; k < nIn && k < 16; ++k) rin[k] = SG_IN (k, ch)[i];
                R[F.biBase + 14] = beat0 + beatInc * i;
                R[F.biBase + 15] = noteTime[v] + (double) i / c.sr;
                if (!(nat ? nat (R, &nctx) != 0 : script::runFast (F, R, s)))
                {
                    runaway.store (true, std::memory_order_relaxed);
                    return;
                }
                for (int o = 0; o < nOut && o < 16; ++o)
                {
                    double y = rout[o];
                    if (!std::isfinite (y))
                    {
                        badOutput = true;
                        SG_OUT (o, ch)[i] = std::numeric_limits<float>::quiet_NaN();
                        rout[o] = 0;
                        continue;
                    }
                    const double limit = spec.outs[(size_t) o].type == SigType::Audio ? 8.0 : 1.0e6;
                    SG_OUT (o, ch)[i] = (float) std::clamp (y, -limit, limit);
                }
                if (ch == 0 && scopeVoice && scopeKind >= 0)
                    scopeBuf[i] = (float) (scopeKind == 0 ? rv[scopeIdx] : scopeKind == 1 ? rin[scopeIdx] : rout[scopeIdx]);
            }
            };
            if (nat != nullptr)
            {
                // natively compiled code runs under the crash guard: a fault switches it back to the safe interpreter
                const int fr = faultguard::run (sampleLoop, (const void*) nat, 1500);
                if (fr != faultguard::kNone)
                {
                    P->native.store (nullptr, std::memory_order_release);
                    P->nativeFault.store (fr);
                    P->nativeState.store (4);
                    std::fill (R + F.outBase, R + F.outBase + 16, 0.0);
                    for (int o = 0; o < nOut && o < 16; ++o) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
                }
            }
            else sampleLoop();
            if (runaway.load (std::memory_order_relaxed)) { silence(); return; }
            for (size_t k = 0; k < s.vars.size(); ++k) s.vars[k] = rv[k];
            for (int k = 0; k < 16; ++k) s.out[k] = rout[k];
            for (int k = 0; k < nIn && k < 16; ++k) inv[k] = rin[k];
        }
        else
        for (int i = 0; i < c.n; ++i)
        {
            for (int k = 0; k < nIn && k < 16; ++k) inv[k] = SG_IN (k, ch)[i];
            e.bi[14] = beat0 + beatInc * i;
            e.bi[15] = noteTime[v] + (double) i / c.sr;
            if (!script::run (P->sampleCode, s, e, script::realtimeLoopBudget))
            {
                runaway.store (true, std::memory_order_relaxed);
                silence();
                return;
            }
            for (int o = 0; o < nOut && o < 16; ++o)
            {
                double y = s.out[o];
                if (!std::isfinite (y))
                {
                    badOutput = true;
                    SG_OUT (o, ch)[i] = std::numeric_limits<float>::quiet_NaN();
                    s.out[o] = 0;
                    continue;
                }
                const double limit = spec.outs[(size_t) o].type == SigType::Audio ? 8.0 : 1.0e6;
                SG_OUT (o, ch)[i] = (float) std::clamp (y, -limit, limit);
            }
            if (ch == 0 && scopeVoice && scopeKind >= 0)
                scopeBuf[i] = (float) (scopeKind == 0 ? s.vars[(size_t) scopeIdx] : scopeKind == 1 ? inv[scopeIdx] : s.out[scopeIdx]);
        }
        if (ch == 0 && P->drawHeight > 0 && (scopeVoice || ! c.perVoice))
        {
            // v16.9: the @draw code reads the sound's variables / ports from this snapshot
            const size_t nv = std::min (s.vars.size(), (size_t) kSnapVars);
            for (size_t k = 0; k < nv; ++k) snapVars[k].store ((float) s.vars[k], std::memory_order_relaxed);
            for (int k = 0; k < 16; ++k) { snapOuts[k].store ((float) s.out[k], std::memory_order_relaxed); snapIns[k].store ((float) inv[k], std::memory_order_relaxed); }
        }
        if (ch == 0)
            for (size_t w = 0; w < watchNames.size(); ++w)
            {
                const int k = watchKind[w], idx = watchIdx[w];
                const double val = k == 0 ? s.vars[(size_t) idx] : k == 1 ? inv[idx] : k == 2 ? s.out[idx] : paramVals[idx];
                if (scopeVoice || ! c.perVoice) watch[w].store ((float) val, std::memory_order_relaxed);
            }
    }
    for (int o = 0; o < nOut; ++o)
        for (int ch = 0; ch < chans; ++ch)
        {
            const bool audio = spec.outs[(size_t) o].type == SigType::Audio;
            auto* channel = SG_OUT (o, ch);
            if (badOutput) NumericalFaults::scrub (channel, c.n, audio ? 8.0f : 1.0e6f, audio);
            if (audio && P->dcBlock) dcBank.run (channel, c.n, v, ch, o);
        }
    if (badOutput) reportOutputFault (c);
    if (chans == 1)
        for (int o = 0; o < nOut; ++o) std::copy (SG_OUT (o, 0), SG_OUT (o, 0) + c.n, SG_OUT (o, 1));
    if (scopeVoice && scopeKind >= 0) scope.write (scopeBuf, c.n);
    noteTime[v] += (double) c.n / c.sr;
}

void ScriptNode::saveExtra (ExtraData& d) const
{
    d.strings["source"] = source;
    std::vector<float> vals;
    std::string names;
    for (int i = 0; i < numParams(); ++i) { vals.push_back (p (i)); names += spec.params[(size_t) i].name + "\n"; }
    d.arrays["pvals"] = vals;
    d.strings["pnames"] = names;
    for (size_t i = 0; i < tableNames.size(); ++i) d.arrays["wavedraw:" + tableNames[i]] = uiTables[i];
}

void ScriptNode::loadExtra (const ExtraData& d)
{
    auto s = d.strings.find ("source");
    if (s == d.strings.end()) return;
    applySource (s->second);
    for (int i = 0; i < numWaveDraws(); ++i)
        if (auto t = d.arrays.find ("wavedraw:" + tableNames[(size_t) i]); t != d.arrays.end() && t->second.size() >= 8) setWaveDraw (i, t->second);
    auto v = d.arrays.find ("pvals"); auto nm = d.strings.find ("pnames");
    if (v != d.arrays.end() && nm != d.strings.end())
    {
        std::vector<std::string> names;
        std::string cur;
        for (char ch : nm->second) { if (ch == '\n') { names.push_back (cur); cur.clear(); } else cur += ch; }
        for (size_t i = 0; i < names.size() && i < v->second.size(); ++i)
            for (int k = 0; k < numParams(); ++k) if (spec.params[(size_t) k].name == names[i]) setParam (k, v->second[i]);
    }
    snapSmoothing();
}

std::shared_ptr<const script::Program> ScriptNode::replaceInPatch (Patch& patch, int nodeId, const std::string& src, float sampleRate)
{
    auto* pn = patch.find (nodeId);
    if (pn == nullptr || pn->node == nullptr) return nullptr;
    auto fresh = Registry::get().create ("script");
    auto* sn = dynamic_cast<ScriptNode*> (fresh.get());
    if (sn == nullptr) return nullptr;
    auto pr = sn->applySource (src);
    if (! pr->ok()) return pr;
    const auto& oldSpec = pn->node->spec;
    // drawn tables by name
    if (auto* old = dynamic_cast<ScriptNode*> (pn->node.get()))
        for (int i = 0; i < old->numWaveDraws(); ++i)
            for (int k = 0; k < sn->numWaveDraws(); ++k)
                if (sn->waveDrawName (k) == old->waveDrawName (i)) sn->setWaveDraw (k, old->getWaveDraw (i));
    // parameters by name
    for (int i = 0; i < pn->node->numParams(); ++i)
        for (int k = 0; k < sn->numParams(); ++k)
            if (sn->spec.params[(size_t) k].name == oldSpec.params[(size_t) i].name) sn->setParam (k, pn->node->p (i));
    // cables by port name
    auto portIndex = [] (const std::vector<PortSpec>& v, const std::string& n) { for (size_t i = 0; i < v.size(); ++i) if (v[i].name == n) return (int) i; return -1; };
    std::vector<Cable> kept;
    for (auto c : patch.cables)
    {
        if (c.dstNode == nodeId)
        {
            const int ni = c.dstPort < (int) oldSpec.ins.size() ? portIndex (sn->spec.ins, oldSpec.ins[(size_t) c.dstPort].name) : -1;
            if (ni < 0) continue;
            c.dstPort = ni;
        }
        if (c.srcNode == nodeId)
        {
            const int no = c.srcPort < (int) oldSpec.outs.size() ? portIndex (sn->spec.outs, oldSpec.outs[(size_t) c.srcPort].name) : -1;
            if (no < 0) continue;
            c.srcPort = no;
        }
        kept.push_back (c);
    }
    patch.cables = kept;
    sn->prepare (sampleRate);
    sn->snapSmoothing();
    if (pr->global) pn->global = true;
    fresh->bypassed.store (pn->node->bypassed.load());
    pn->node = std::shared_ptr<Node> (std::move (fresh));
    return pr;
}

//------------------------------------------------------------------------------
// Fork any module into code: same ports and parameters, plus a DSP body for common modules
static std::string ident (std::string n)
{
    std::string r;
    for (char c : n) if (std::isalnum ((unsigned char) c) || c == '_') r += c;
    if (r.empty() || std::isdigit ((unsigned char) r[0])) r = "P" + r;
    return r;
}

std::string ScriptNode::templateFor (const Node& n)
{
    const auto& s = n.spec;
    std::string src;
    src += "// Code version of the '" + s.name + "' module (forked from the built-in C++).\n";
    src += "// Ports and parameters match the original, so cables and settings carry over.\n";
    src += "// Edit freely - changes are compiled and applied while you type.\n";
    src += "@name \"" + s.name + " (code)\"\n";
    std::vector<std::string> paramNames;
    for (auto& p : s.params) paramNames.push_back (ident (p.name));
    // note pitch / gate defaults only for inputs that use them; inputs that offset a parameter become plain mod inputs
    auto kindIn = [] (const PortSpec& p) { return p.def == DefSrc::NotePitch ? "pitch" : p.def == DefSrc::NoteGate ? "gate" : p.type == SigType::Audio ? "audio" : "mod"; };
    auto kind = [] (SigType t) { return t == SigType::Audio ? "audio" : t == SigType::Pitch ? "pitch" : t == SigType::Gate ? "gate" : "mod"; };
    std::vector<std::string> inNames;
    // code has at most 16 inputs: growing banks (Switch, XFade ...) keep their first ones
    for (size_t ii = 0; ii < s.ins.size() && ii < 16; ++ii)
    {
        const auto& i = s.ins[ii];
        std::string nm = ident (i.name);
        if (std::find (paramNames.begin(), paramNames.end(), nm) != paramNames.end()) nm += "Mod";   // input that offsets a parameter
        while (std::find (paramNames.begin(), paramNames.end(), nm) != paramNames.end() || std::find (inNames.begin(), inNames.end(), nm) != inNames.end()) nm += "In";
        inNames.push_back (nm);
        src += std::string ("in  ") + kindIn (i) + " " + nm + "\n";
    }
    std::vector<std::string> outNames;
    for (auto& o : s.outs)
    {
        std::string nm = ident (o.name);
        if (std::find (inNames.begin(), inNames.end(), nm) != inNames.end() || std::find (paramNames.begin(), paramNames.end(), nm) != paramNames.end()
            || std::find (outNames.begin(), outNames.end(), nm) != outNames.end())
            nm += "Out";
        outNames.push_back (nm);
        src += std::string ("out ") + kind (o.type) + " " + nm + "\n";
    }
    for (auto& p : s.params)
    {
        if (p.isChoice() && p.choices.size() >= 2)
        {
            src += "choice " + ident (p.name);
            for (auto& c : p.choices) src += " \"" + c + "\"";
            src += "\n";
        }
        else
        {
            char buf[256];
            std::snprintf (buf, sizeof (buf), "param %s %g %g %g%s\n", ident (p.name).c_str(), p.minV, p.maxV, p.defV,
                           p.unit.empty() ? "" : (" \"" + p.unit + "\"").c_str());
            src += buf;
        }
    }
    if (! outNames.empty())
        src += "ui scope " + outNames.front() + "\n";
    const auto id = s.id;
    std::string body;
    auto osc = [&] (const std::string& wave)
    {
        return "var phase, lastSync;\n\n@sample\n"
               "f = mtof(Pitch + Tune + Fine / 100);\n"
               "f = FMMode == 0 ? f * (1 + FM * FMAmt) : f * exp2(FM * FMAmt);\n"
               "if (Sync > 0 && lastSync <= 0) phase = 0;\n"
               "lastSync = Sync;\n"
               "phase = wrap(phase + f / srate);\n"
               "Out = Level * " + wave + ";\n";
    };
    if (id == "sine") body = osc ("sin(twopi * (phase + PM))");
    else if (id == "saw") body = osc ("saw(phase + PM)   // naive: the built-in is band-limited");
    else if (id == "triangle") body = osc ("tri(phase + PM)");
    else if (id == "pulse") body = osc ("pulse(phase + PM, clamp(Width + WidthMod, 0.01, 0.99))");
    else if (id == "svf")
        body = "// the linear filter (Character: Clean) at the host rate; the Analog circuit is only in the built-in module\nvar ic1, ic2, ic3, ic4;\n\n@sample\n"
               "cut = Cutoff + CutoffMod + KeyTrack * (Pitch - 60);\n"
               "cut = FMMode == 1 ? cut + FM * FMAmt * 12 : cut;\n"
               "fc = min(mtof(cut), srate * 0.45);\n"
               "g = tan(pi * fc / srate);\n"
               "r = clamp(Resonance + ResonanceMod, 0, 1); o = max(0, r - 0.4);\n"
               "k = max(0.04, 2 - 1.98 * r - 2 * o * o);\n"
               "d = db2lin(Drive);\n"
               "x = Drive > 0 ? tanh(In * d) / tanh(d) : In;\n"
               "a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;\n"
               "v3 = x - ic2; v1 = a1 * ic1 + a2 * v3; v2 = ic2 + a2 * ic1 + a3 * v3;\n"
               "ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;\n"
               "hp = x - k * v1 - v2;\n"
               "// second section, for the 24 dB modes\n"
               "k2 = Mode == 8 ? k : max(k, 1);\n"
               "y = Mode == 6 ? v2 : Mode == 7 ? hp : k * v1;\n"
               "b1 = 1 / (1 + g * (g + k2)); b2 = g * b1; b3 = g * b2;\n"
               "w3 = y - ic4; w1 = b1 * ic3 + b2 * w3; w2 = ic4 + b2 * ic3 + b3 * w3;\n"
               "ic3 = 2 * w1 - ic3; ic4 = 2 * w2 - ic4;\n"
               "Out = Mode == 0 ? v2 : Mode == 1 ? k * v1 : Mode == 2 ? hp : Mode == 3 ? v2 + hp : Mode == 4 ? v2 - hp\n"
               "  : Mode == 5 ? v2 + hp - k * v1 : Mode == 6 ? w2 : Mode == 7 ? y - k2 * w1 - w2 : k * w1;\n";
    else if (id == "onepole")
        body = "var z;\n\n@sample\nfc = min(mtof(Cutoff + CutoffMod + FM * FMAmt * 12), srate * 0.45);\n"
               "a = 1 - exp(-twopi * fc / srate);\nz += (In - z) * a;\nOut = Mode == 0 ? z : In - z;\n";
    else if (id == "distortion")
        body = "\n@sample\nx = In * db2lin(Drive + DriveMod);\n"
               "y = Type == 0 ? tanh(x) : Type == 1 ? softclip(x) : Type == 2 ? tanh(x + Bias) - tanh(Bias)\n"
               "  : Type == 3 ? (x > 0 ? 1 - exp(-x) : -0.6 * (1 - exp(x / 0.6))) : Type == 4 ? sin(x) : Type == 5 ? hardclip(x) : fold(x);\n"
               "Out = mix(In, y, Mix) * db2lin(Output);\n";
    else if (id == "wavefolder")
        body = "\n@sample\ngain = 1 + max(0, Folds + FoldsMod) * 10;\nOut = mix(In, sin((In + Symmetry) * gain * pi / 2), Mix);\n";
    else if (id == "bitcrush")
        body = "var held, acc;\n\n@sample\nacc += (Rate + RateMod) / srate;\nif (acc >= 1) { acc -= floor(acc); q = pow(2, Bits + BitsMod - 1); held = round(In * q) / q; }\nOut = mix(In, held, Mix);\n";
    else if (id == "vca") body = "\n@sample\nOut = In * clamp(Level + LevelMod, 0, 1);\n";
    else if (id == "mul") body = "\n@sample\nOut = A * (B + BMod);\n";
    else if (id == "adsr")
        body = "var env, stage;   // stage 0 idle, 1 attack, 2 decay / sustain, 3 release\n\n@sample\n"
               "if (Gate > 0 && stage == 0 || Gate > 0 && stage == 3) stage = 1;\n"
               "if (Gate <= 0 && stage != 0) stage = 3;\n"
               "if (stage == 1) { env += 1 / max(1, (Attack + AttackMod) * srate / 1000); if (env >= 1) { env = 1; stage = 2; } }\n"
               "else if (stage == 2) env += (Sustain + SustainMod - env) / max(1, (Decay + DecayMod) * srate / 4000);\n"
               "else if (stage == 3) { env -= env / max(1, (Release + ReleaseMod) * srate / 4000); if (env < 0.0001) { env = 0; stage = 0; } }\n"
               "Env = env * mix(1, vel, Velocity);\nIdle = stage == 0;\n";
    else if (id == "noise")
        body = "var b0, b1;\n\n@sample\nw = noise();\nb0 = 0.997 * b0 + 0.03 * w; b1 = 0.985 * b1 + 0.1 * w;   // rough pink / brown\n"
               "Out = (Color == 0 ? w : Color == 1 ? (b0 + b1 + w * 0.2) * 0.6 : b0 * 2) * clamp(Level + LevelMod, 0, 1);\n";
    else if (id == "lfo")
        body = "var phase;\n\n@sample\nphase = wrap(phase + (Rate + RateMod) / srate);\n"
               "y = Shape == 0 ? sin(twopi * phase) : Shape == 1 ? tri(phase) : Shape == 2 ? saw(phase) : Shape == 3 ? -saw(phase) : sqr(phase);\n"
               "y = Polarity == 1 ? y * 0.5 + 0.5 : y;\nOut = y * (Depth + DepthMod);\n";
    else if (id == "delay")
        body = "buf line[192000]\nvar w, fb;\n\n@sample\nd = clamp((Time + TimeMod) * srate / 1000, 1, len(line) - 2);\n"
               "y = read(line, w - d);\nfb += (y - fb) * 0.5;   // gentle damping\nline[w] = In + fb * clamp(Feedback + FeedbackMod, 0, 1.1);\n"
               "w = (w + 1) % len(line);\nOut = mix(In, y, Mix);\n";
    else if (id == "chorus")
        body = "buf line[4096]\nvar w, ph;\n\n@sample\nph = wrap(ph + (Rate + RateMod) / srate);\n"
               "d = (Delay + Depth * 5 * (1 + sin(twopi * (ph + ch * 0.25)))) * srate / 1000;\n"
               "y = read(line, w - d);\nline[w] = In + y * Feedback;\nw = (w + 1) % len(line);\nOut = mix(In, y, Mix);\n";
    else if (id == "ringmod")
        body = "var ph;\n\n@sample\nrate = RateMode == 1 ? mtof(Pitch) * Ratio : Rate + RateMod;\nph = wrap(ph + rate / srate);\n"
               "m = Source == 0 ? Mod : sin(twopi * ph);\nOut = mix(In, In * m + In * Leak * 0.1, clamp(Mix + MixMod, 0, 1));\n";
    else
    {
        // generic: pass the first input through (edit the DSP here)
        std::string firstIn = inNames.empty() ? "0" : inNames[0];
        body = "\n@sample\n// TODO: this module's DSP lives in C++ (" + s.id + "). Use 'Edit C++ source' to read it,\n"
               "// then re-create the behaviour here. For now the first input is passed through.\n";
        for (auto& o : outNames) body += o + " = " + firstIn + ";\n";
    }
    if (s.outs.empty()) body += "";
    return src + body;
}

//==============================================================================
// Trance Gate: 32-step volume pattern synced to the host
struct TranceGateNode : Node
{
    // 0 Steps 1 Rate 2 Attack 3 Length 4 Release 5 Depth 6 Swing 7 Stereo 8 Mix 9 Sync | 10..41 Step 1..32
    explicit TranceGateNode (const NodeSpec& s) : Node (s) {}
    struct V { double phase = 0; float env[2] {}; uint64_t lastAge = 0; };
    V st[kMaxVoices];
    static float rateBeats (int r)
    {
        static const float b[] = { 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 0.75f, 0.375f };
        return b[std::clamp (r, 0, 7)];
    }
    void noteOn (int v, const VoiceInfo&) override { if (pi (9) == 2) st[v].phase = 0; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int steps = std::clamp (pi (0), 1, kTranceMaxSteps);
        const double stepBeats = rateBeats (pi (1));
        const float atk = 1.0f - std::exp (-1.0f / (std::max (0.05f, p (2)) * 0.001f * c.sr));
        const float rel = 1.0f - std::exp (-1.0f / (std::max (0.5f, p (4)) * 0.001f * c.sr));
        const float len = p (3), swing = p (6);
        const int stereo = pi (7);
        const int sync = pi (9);
        const bool host = sync == 0 && c.gi && c.gi->playing;
        const double bpm = c.gi ? c.gi->bpm : 120.0;
        const double inc = bpm / 60.0 / c.sr;
        if (sync == 2 && c.vi && ! c.perVoice && c.vi->age != s.lastAge && c.vi->gate) { s.phase = 0; s.lastAge = c.vi->age; }
        float stepVals[kTranceMaxSteps];
        for (int k = 0; k < steps; ++k) stepVals[k] = clampf (p (kTranceFirstStep + k), 0.0f, 1.0f);
        double beat = host ? c.gi->ppq : s.phase;
        for (int i = 0; i < c.n; ++i)
        {
            const float depth = clampf (SG_IN (1, 0)[i], 0.0f, 1.0f), mix = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f);
            double pos = beat / stepBeats;
            // swing delays every second step
            const double pair = std::floor (pos / 2.0) * 2.0, inPair = pos - pair;
            const double sw = 1.0 + swing * 0.5;
            const double posSw = inPair < sw ? pair + inPair / sw : pair + 1.0 + (inPair - sw) / (2.0 - sw);
            const long k = (long) std::floor (posSw);
            const float frac = (float) (posSw - (double) k);
            for (int ch = 0; ch < 2; ++ch)
            {
                long idx = (k + (ch == 1 ? stereo : 0)) % steps; if (idx < 0) idx += steps;
                const float target = frac < len ? stepVals[idx] : 0.0f;
                float& e = s.env[ch];
                e += (target - e) * (target > e ? atk : rel);
                const float gain = 1.0f - depth + depth * e;
                const float x = SG_IN (0, ch)[i];
                SG_OUT (0, ch)[i] = x * (1.0f - mix) + x * gain * mix;
                SG_OUT (1, ch)[i] = e;
            }
            beat += inc;
        }
        if (! host) s.phase = beat;
        if (c.voice == 0 || ! c.perVoice) displayValue.store ((float) std::fmod (beat / stepBeats, (double) steps) / (float) steps, std::memory_order_relaxed);
    }
    float latencySamples() const override { return 0.0f; }
};

//==============================================================================
// MPE: per-note expression as signals
struct MPENode : Node
{
    // 0 Pressure Smooth 1 Slide Smooth 2 Pressure Curve 3 Slide Mode 4 Bend Smooth
    using Node::Node;
    std::array<float, 4> st[kMaxVoices] {};
    void noteOn (int v, const VoiceInfo& vi) override { st[v][0] = vi.pressure; st[v][1] = vi.timbre; st[v][2] = vi.noteBend; }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        auto& s = st[c.voice];
        const VoiceInfo* vi = c.vi;
        const float kP = 1.0f - std::exp (-1.0f / (std::max (0.1f, p (0)) * 0.001f * c.sr));
        const float kS = 1.0f - std::exp (-1.0f / (std::max (0.1f, p (1)) * 0.001f * c.sr));
        const float kB = 1.0f - std::exp (-1.0f / (std::max (0.1f, p (4)) * 0.001f * c.sr));
        const float curve = p (2);
        const bool bip = pi (3) == 1;
        const float tp = vi ? vi->pressure : 0.0f, ts = vi ? vi->timbre : 0.0f, tb = vi ? vi->noteBend : 0.0f;
        for (int i = 0; i < c.n; ++i)
        {
            s[0] += (tp - s[0]) * kP; s[1] += (ts - s[1]) * kS; s[2] += (tb - s[2]) * kB;
            const float pr = curve >= 0 ? std::pow (s[0], 1.0f + curve * 2.0f) : 1.0f - std::pow (1.0f - s[0], 1.0f - curve * 2.0f);
            const float pitch = vi ? (vi->pitchStart + (vi->pitchEnd - vi->pitchStart) * (float) i / (float) c.n) : 60.0f;
            SG_OUT (0, 0)[i] = pitch;
            SG_OUT (1, 0)[i] = s[2];
            SG_OUT (2, 0)[i] = pr;
            SG_OUT (3, 0)[i] = bip ? s[1] * 2.0f - 1.0f : s[1];
            SG_OUT (4, 0)[i] = vi ? vi->velocity : 0.0f;
            SG_OUT (5, 0)[i] = vi ? vi->lift : 0.0f;
            SG_OUT (6, 0)[i] = vi && vi->gate ? 1.0f : 0.0f;
        }
        for (int o = 0; o < 7; ++o) copyToRight (out, o, c.n);
    }
};

//==============================================================================
void registerV5Modules (Registry& r)
{
    { auto s = mk ("script", "Code", Category::Util,
                   "Write your own DSP in Spectra Script and hear it immediately: declare ports, knobs and UI widgets (meter, scope, LED, XY), "
                   "code @init / @block / @sample sections. Double-click to open the code editor (autocomplete, live errors, test bench).");
      s.editor = "script";
      {
          auto d = script::compile (script::defaultSource());
          for (auto& i : d->ins) s.ins.push_back (pin (i.name, sigFor (i.kind), -1, InMode::Add,
                                                       i.kind == script::PortKind::Pitch ? DefSrc::NotePitch : i.kind == script::PortKind::Gate ? DefSrc::NoteGate : DefSrc::Constant));
          for (auto& o : d->outs) s.outs.push_back (pout (o.name, sigFor (o.kind)));
          for (auto& q : d->params) s.params.push_back (q.choices.empty() ? prm (q.name, (float) q.minV, (float) q.maxV, (float) q.defV, q.unit) : choice (q.name, q.choices, (int) q.defV));
      }
      reg<ScriptNode> (r, s); }

    { auto s = mk ("trance_gate", "Trance Gate", Category::FX,
                   "32-step volume gate synced to the host: draw the pattern on the module, set rate, step length, attack / "
                   "release, swing, stereo offset (ping-pong patterns), depth and mix. Free-running when the host is stopped, or retriggered by notes.");
      s.params = { prmInt ("Steps", 1, kTranceMaxSteps, 16), choice ("Rate", { "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T", "1/8D", "1/16D" }, 2),
                   prm ("Attack", 0.05f, 50, 1.5f, "ms", 0.5f), prm ("Length", 0.05f, 1, 0.8f), prm ("Release", 0.5f, 200, 12, "ms", 0.5f),
                   prm ("Depth", 0, 1, 1), prm ("Swing", 0, 0.75f, 0), prmInt ("Stereo", 0, 16, 0, "steps"), prm ("Mix", 0, 1, 1),
                   choice ("Sync", { "Host (free when stopped)", "Free run", "Note retrigger" }) };
      static const float pat[16] = { 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1 };
      for (int k = 0; k < kTranceMaxSteps; ++k) s.params.push_back (prm ("Step " + std::to_string (k + 1), 0, 1, pat[k % 16]));
      s.ins = { pin ("In", SigType::Audio), pin ("Depth", SigType::Mod, 5), pin ("Mix", SigType::Mod, 8) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Gate Env", SigType::Mod) };
      s.defaultGlobal = true;
      s.editor = "trancegate";
      reg<TranceGateNode> (r, s); }

    { auto s = mk ("mpe", "MPE", Category::Note,
                   "MPE / per-note expression: pitch (with per-note bend), bend, pressure (Z), slide (Y, CC74), strike (velocity), lift (release "
                   "velocity) and gate per voice. Enable MPE in Patch > MPE (or it switches on automatically when the controller sends its MPE setup).");
      s.params = { prm ("Pressure Smooth", 0.1f, 200, 8, "ms", 0.5f), prm ("Slide Smooth", 0.1f, 200, 8, "ms", 0.5f),
                   prm ("Pressure Curve", -1, 1, 0), choice ("Slide Mode", { "Unipolar 0..1", "Bipolar -1..1" }), prm ("Bend Smooth", 0.1f, 100, 2, "ms", 0.5f) };
      s.outs = { pout ("Pitch", SigType::Pitch), pout ("Bend", SigType::Mod), pout ("Pressure", SigType::Mod), pout ("Slide", SigType::Mod),
                 pout ("Strike", SigType::Mod), pout ("Lift", SigType::Mod), pout ("Gate", SigType::Gate) };
      reg<MPENode> (r, s); }
}

} // namespace sg
