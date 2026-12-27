#pragma once
// =============================================================================
//  Open Grid - DSP Lab Oscillator: LIVE module architectures (v2: adaptive graphs)
//  An architecture is a real Grid patch that runs sample by sample with every module's own state. v2 replaces the
//  fixed linear chain with an evolving graph: any number of nodes within an adaptive resource budget, several
//  sources, serial and parallel paths (branch / merge), several modulation networks, several explicit delayed
//  feedback paths, conditional (gated) routing, cross-modulation between modules, embedded earlier architectures
//  (hierarchical subsystems) and Script sources (equations of the session and earlier discoveries).
//  Everything comes from the registry at run time. Measured through the real engine (PatchVoice).
//  Export: a graph whose nodes all have a faithful Script form is compiled into ONE Script module and, from its
//  verified register program, into ONE C++ Code module (generateCpp: identical formulas). Each export is accepted
//  only when it reproduces the live graph within tolerance; otherwise the reason is reported and the graph stays
//  the discovery. Nothing is approximated by a wavetable.
// =============================================================================
#include "SGDspLab.h"
#include "SGDspProduct.h"
#include "SGNodesV5.h"
#include "SGCppNode.h"
#include "SGGraphRuntime.h"
#include <future>
#include <thread>
#include <numeric>
#include <bit>
#include <mutex>
#include <atomic>
#include "SGOscillatorDiscovery.h"
#include <random>
#include <sstream>
#include <iomanip>
#include <map>
#include <set>

namespace sg::discovery::graph::oscillator::modules
{
using Settings = std::vector<std::pair<int, float>>;

enum class Role : int { source = 0, processor = 1, modulator = 2, feedback = 3, gate = 4 };
struct GNode
{
    std::string type;                    // registry id, or "script"
    Role role = Role::processor;
    Settings params;
    std::string script, origin;          // Script nodes: code + where it came from
    int inPort = -1, outPort = 0;        // processors: signal ports (from the catalog)
};
struct GEdge
{
    int from = -1, fromPort = 0, to = -1, toPort = 0;
    float amount = 1.0f;                 // cable amount (setInAmount); knob modulation is scaled to the knob range
};
// voice envelope: the full ADHSR module (default), the simple research envelope (optional), or none (subsystems)
enum class Envelope : int { adhsr = 0, simple = 1, none = 2 };
// explicit, persistent discovery classes (stored in the architecture and in the checkpoint) and the DSP Lab experiments
enum class DiscoveryKind : int { voice = 0, effect = 1, filter = 2 };
enum class Experiment : int { freeExploration = 0, effect = 1, dspAlgorithm = 2, neural = 3, spectral = 4, autonomous = 5, oscillator = 6, filter = 7 };
// the selector ids of the experiment combo box -> internal research profile (single source of truth)
inline Experiment experimentForChoice (int choice)
{
    switch (choice)
    {
        case 1: return Experiment::dspAlgorithm;
        case 2: return Experiment::freeExploration;      // Instrument: profile 0 with the instrument flag
        case 3: return Experiment::effect;
        case 5: return Experiment::autonomous;
        case 6: return Experiment::oscillator;
        case 7: return Experiment::filter;
        default: return Experiment::freeExploration;     // 4 Free Exploration
    }
}
inline bool instrumentChoice (int choice) { return choice == 2 || choice == 6; }
// which kind of graph an experiment evolves
inline DiscoveryKind graphKindFor (Experiment e, bool instrument)
{
    if (e == Experiment::filter) return DiscoveryKind::filter;
    if (e == Experiment::oscillator || instrument) return DiscoveryKind::voice;
    return DiscoveryKind::effect;
}
// migration of architectures written before typed metadata: voice graphs by domain; effect-domain graphs by the
// publication title of that version (its filter names always ended in Filter / Notch / Multi-Resonator)
inline DiscoveryKind migrateKind (int domain, int kind, const std::string& legacyTitle)
{
    if (kind >= 0) return (DiscoveryKind) kind;
    if (domain == 0) return DiscoveryKind::voice;
    const auto ends = [&] (const char* w) { return legacyTitle.find (w) != std::string::npos; };
    return ends (" Filter ") || ends (" Notch ") || ends (" Multi-Resonator ") ? DiscoveryKind::filter : DiscoveryKind::effect;
}
// an oversampled connected region (stage, processing chain or feedback subsystem), run by a graph_region module
struct Region { std::vector<int> nodes; int factor = 2; };
struct Architecture
{
    std::vector<GNode> nodes;
    std::vector<GEdge> edges;
    int output = -1;                     // node whose audio output feeds the voice envelope
    std::vector<std::string> subsystems; // embedded earlier architectures (provenance)
    Envelope envelope = Envelope::adhsr;
    int oversample = 1;                  // whole-graph oversampling 1..32 (GraphVoice)
    std::vector<Region> regions;         // region-level oversampling (never nested inside whole-graph oversampling)
    int entryNode = -1, entryPort = -1;  // subsystems / effects: where the host / region input enters
    int domain = 0;                      // 0 voice (oscillator / instrument), 1 effect (processes the host input)
    int kind = -1;                       // typed discovery class (DiscoveryKind); -1 = written before typed metadata existed
    bool valid() const
    {
        if (output < 0 || output >= (int) nodes.size()) return false;
        if (domain == 1 || envelope == Envelope::none)
        {
            for (const auto& n : nodes) if (n.type.empty() || (n.type == "script" && n.script.empty())) return false;
            for (const auto& e : edges) if (e.from < 0 || e.to < 0 || e.from >= (int) nodes.size() || e.to >= (int) nodes.size()) return false;
            if (domain == 1) return entryNode >= 0 && entryNode < (int) nodes.size();
            return true;                                         // a subsystem (region) may consist of processors only
        }
        for (const auto& n : nodes) if (n.type.empty() || (n.type == "script" && n.script.empty())) return false;
        for (const auto& e : edges) if (e.from < 0 || e.to < 0 || e.from >= (int) nodes.size() || e.to >= (int) nodes.size()) return false;
        return std::any_of (nodes.begin(), nodes.end(), [] (const GNode& n) { return n.role == Role::source; });
    }
    int count (Role r) const { return (int) std::count_if (nodes.begin(), nodes.end(), [r] (const GNode& n) { return n.role == r; }); }
};

//------------------------------------------------------------------------------ the ecosystem (registry driven)
inline bool excluded (const NodeSpec& s)
{
    return s.hidden || s.isSink || s.midiNode || s.cat == Category::Plugin || s.id == "script" || s.id == "cpp_code"
        || s.id == "group" || s.id == "lab_graph" || s.id == "feedback" || s.id == "audio_in" || s.id == "audio_out";
}
struct Motif { std::string from; Role fromRole = Role::processor; std::string to; Role toRole = Role::processor; int toPort = 0, count = 0; };
struct Ecosystem
{
    std::vector<Motif> motifs;                                  // distilled from accepted discoveries
    Envelope envelope = Envelope::adhsr;                        // research option: the simple envelope instead of ADHSR
    std::map<std::string, double> weight;                       // learned module preference (research vocabulary)
    std::vector<std::pair<std::string, std::string>> equations;   // (name, typed genome) mathematical primitives from the archive
    std::vector<std::string> sources, modulators, gates;      // gates: level stages used for conditional routing
    std::vector<lab::Operation> processors;
    std::vector<std::pair<std::string, std::string>> scripts; // (origin, code)
    std::vector<std::pair<std::string, std::string>> subsystems;  // (name, encoded architecture) of earlier discoveries
};
inline int firstOut (const NodeSpec& s, SigType t) { for (int i = 0; i < (int) s.outs.size(); ++i) if (s.outs[(size_t) i].type == t) return i; return -1; }
inline std::vector<int> knobPorts (const NodeSpec& s)
{
    std::vector<int> r;
    for (int i = 0; i < (int) s.ins.size(); ++i)
    {
        const auto& p = s.ins[(size_t) i];
        if (p.param >= 0 && p.param < (int) s.params.size() && ! s.params[(size_t) p.param].isChoice() && ! s.params[(size_t) p.param].isInt) r.push_back (i);
    }
    return r;
}
inline int modulationPort (const NodeSpec& s)           // an audio-rate input that is not the pitch (FM, PM, phase ...)
{
    for (int i = 0; i < (int) s.ins.size(); ++i)
    {
        const auto& p = s.ins[(size_t) i];
        if (p.def == DefSrc::Constant && ! p.autoMod && p.param < 0 && (p.type == SigType::Audio || p.type == SigType::Mod || p.type == SigType::Phase)) return i;
    }
    return -1;
}
inline Ecosystem scan()
{
    Ecosystem e;
    e.sources = product::sources();
    e.processors = lab::discover();
    for (const auto& entry : Registry::get().all())
    {
        const auto& s = entry->spec;
        if (excluded (s) || s.breaksCycle) continue;
        const bool modOut = firstOut (s, SigType::Mod) >= 0;
        const bool audioIn = std::any_of (s.ins.begin(), s.ins.end(), [] (const PortSpec& p) { return p.type == SigType::Audio && ! p.autoMod; });
        if (modOut && ! audioIn) e.modulators.push_back (s.id);
    }
    // gated / conditional routing: processors whose level knob can be switched by a modulator (registry: a Level knob)
    for (const auto& op : e.processors)
        if (auto n = Registry::get().create (op.type))
            for (const auto& p : n->spec.params) if (p.name == "Level" || p.name == "Gain" || p.name == "Amount") { e.gates.push_back (op.type); break; }
    std::sort (e.modulators.begin(), e.modulators.end());
    return e;
}
inline Settings randomSettings (const std::string& id, std::mt19937& rng, int chance, bool choices = false)
{
    Settings r;
    auto n = Registry::get().create (id);
    if (! n) return r;
    for (int i = 0; i < n->numParams(); ++i)
    {
        const auto& ps = n->spec.params[(size_t) i];
        if ((ps.isChoice() || ps.isInt) && ! choices) continue;
        if ((int) (rng() % 100) >= chance) continue;
        r.push_back ({ i, ps.fromNorm (float (rng() % 1001) / 1000.0f) });
    }
    return r;
}
inline float unit (std::mt19937& rng) { return float (rng() % 10001) / 10000.0f; }

//------------------------------------------------------------------------------ graph edits
inline const NodeSpec* specOf (const GNode& n)
{
    static thread_local std::map<std::string, std::unique_ptr<Node>> cache;
    if (n.type == "script") return nullptr;
    auto& slot = cache[n.type];
    if (! slot) slot = Registry::get().create (n.type);
    return slot ? &slot->spec : nullptr;
}
inline int audioOut (const GNode& n) { if (n.role == Role::processor) return n.outPort; const auto* s = specOf (n); return s ? firstOut (*s, SigType::Audio) : 0; }
inline int addSource (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    GNode n; n.role = Role::source;
    if (! e.scripts.empty() && (e.sources.empty() || rng() % 3 == 0))
    { const auto& s = e.scripts[rng() % e.scripts.size()]; n.type = "script"; n.origin = s.first; n.script = s.second; }
    else if (! e.sources.empty()) { n.type = e.sources[rng() % e.sources.size()]; n.params = randomSettings (n.type, rng, 35); }
    else return -1;
    a.nodes.push_back (n);
    return (int) a.nodes.size() - 1;
}
inline int addProcessor (Architecture& a, const Ecosystem& e, std::mt19937& rng, const std::string& onlyType = {})
{
    if (e.processors.empty()) return -1;
    lab::Operation op = e.processors[rng() % e.processors.size()];
    if (! e.weight.empty())                                        // learned: modules that took part in accepted discoveries come more often
    {
        double total = 0; for (const auto& o : e.processors) { const auto it = e.weight.find (o.type); total += it == e.weight.end() ? 1.0 : it->second; }
        double pick = unit (rng) * total;
        for (const auto& o : e.processors) { const auto it = e.weight.find (o.type); pick -= it == e.weight.end() ? 1.0 : it->second; if (pick <= 0) { op = o; break; } }
    }
    if (! onlyType.empty()) { auto it = std::find_if (e.processors.begin(), e.processors.end(), [&] (const auto& o) { return o.type == onlyType; }); if (it == e.processors.end()) return -1; op = *it; }
    GNode n; n.type = op.type; n.role = Role::processor; n.inPort = op.input; n.outPort = op.output; n.params = randomSettings (op.type, rng, 30);
    a.nodes.push_back (n);
    return (int) a.nodes.size() - 1;
}
// audio edges into a node's signal input / out of a node
inline std::vector<int> signalInputs (const Architecture& a, int node)
{
    std::vector<int> r;
    for (int k = 0; k < (int) a.edges.size(); ++k) if (a.edges[(size_t) k].to == node && a.edges[(size_t) k].toPort == a.nodes[(size_t) node].inPort) r.push_back (k);
    return r;
}
// a knob (or modulation) input of node 'target' that a modulator / cross-modulation may drive
inline int pickKnobPort (const GNode& target, std::mt19937& rng)
{
    if (target.type == "script") return -1;
    const auto* s = specOf (target);
    if (! s) return -1;
    auto ports = knobPorts (*s);
    if (target.role == Role::source) if (const int m = modulationPort (*s); m >= 0) ports.push_back (m);
    return ports.empty() ? -1 : ports[rng() % ports.size()];
}
inline float knobScale (const GNode& target, int port)
{
    const auto* s = specOf (target);
    if (! s || port < 0 || port >= (int) s->ins.size()) return 1.0f;
    const auto& in = s->ins[(size_t) port];
    if (in.param < 0) return 1.0f;
    const auto& ps = s->params[(size_t) in.param];
    return (ps.maxV - ps.minV) * 0.5f;
}
inline void addModulation (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    if (e.modulators.empty() || a.nodes.empty()) return;
    const int target = (int) (rng() % a.nodes.size());
    if (a.nodes[(size_t) target].role == Role::modulator || a.nodes[(size_t) target].role == Role::feedback) return;
    const int port = pickKnobPort (a.nodes[(size_t) target], rng);
    if (port < 0) return;
    GNode m; m.type = e.modulators[rng() % e.modulators.size()]; m.role = Role::modulator; m.params = randomSettings (m.type, rng, 50, true);
    a.nodes.push_back (m);
    const int mi = (int) a.nodes.size() - 1;
    const auto* ms = specOf (m);
    const int mo = ms ? firstOut (*ms, SigType::Mod) : -1;
    if (mo < 0) { a.nodes.pop_back(); return; }
    a.edges.push_back ({ mi, mo, target, port, (0.05f + 0.45f * unit (rng)) * knobScale (a.nodes[(size_t) target], port) });
    // a modulator with free mod inputs (e.g. Neural Net) is itself driven by another modulator (a modulation network)
    for (int i = 0; ms && i < (int) ms->ins.size(); ++i)
        if (ms->ins[(size_t) i].type == SigType::Mod && ms->ins[(size_t) i].param < 0 && rng() % 2 == 0)
        {
            GNode d; d.type = e.modulators[rng() % e.modulators.size()]; d.role = Role::modulator; d.params = randomSettings (d.type, rng, 50, true);
            a.nodes.push_back (d);
            const auto* ds = specOf (d);
            const int dout = ds ? firstOut (*ds, SigType::Mod) : -1;
            if (dout >= 0) a.edges.push_back ({ (int) a.nodes.size() - 1, dout, mi, i, 1.0f }); else a.nodes.pop_back();
            break;
        }
}
// explicit delayed feedback: some audio output -> Feedback module -> a modulation / knob port upstream
inline void addFeedback (Architecture& a, std::mt19937& rng)
{
    std::vector<int> audio; for (int i = 0; i < (int) a.nodes.size(); ++i) if (a.nodes[(size_t) i].role == Role::source || a.nodes[(size_t) i].role == Role::processor) audio.push_back (i);
    if (audio.empty()) return;
    const int from = audio[rng() % audio.size()], to = audio[rng() % audio.size()];
    const int port = pickKnobPort (a.nodes[(size_t) to], rng);
    if (port < 0) return;
    GNode f; f.type = "feedback"; f.role = Role::feedback;
    f.params = { { 1, (rng() % 2 ? 1.0f : -1.0f) * (0.05f + 0.6f * unit (rng)) } };       // Gain
    a.nodes.push_back (f);
    const int fi = (int) a.nodes.size() - 1;
    a.edges.push_back ({ from, audioOut (a.nodes[(size_t) from]), fi, 0, 1.0f });
    a.edges.push_back ({ fi, 0, to, port, knobScale (a.nodes[(size_t) to], port) * 0.5f });
}
// serial insertion after a node, or a parallel branch that merges back (engine sums cables on one input)
inline void addStage (Architecture& a, const Ecosystem& e, std::mt19937& rng, bool parallel)
{
    std::vector<int> audio; for (int i = 0; i < (int) a.nodes.size(); ++i) if (a.nodes[(size_t) i].role == Role::source || a.nodes[(size_t) i].role == Role::processor) audio.push_back (i);
    if (audio.empty()) return;
    const int at = audio[rng() % audio.size()];
    const int p = addProcessor (a, e, rng);
    if (p < 0) return;
    const int outPortAt = audioOut (a.nodes[(size_t) at]);
    if (! parallel)
    {
        // re-route at's signal consumers through the new stage
        for (auto& ed : a.edges) if (ed.from == at && ed.fromPort == outPortAt && a.nodes[(size_t) ed.to].role == Role::processor && ed.toPort == a.nodes[(size_t) ed.to].inPort) ed.from = p, ed.fromPort = a.nodes[(size_t) p].outPort;
        if (a.output == at) a.output = p;
    }
    a.edges.push_back ({ at, outPortAt, p, a.nodes[(size_t) p].inPort, 1.0f });
    if (parallel)
    {
        // merge into the output node's input (if it is a processor) or make the merge the output
        if (a.nodes[(size_t) a.output].role == Role::processor && a.output != p) a.edges.push_back ({ p, a.nodes[(size_t) p].outPort, a.output, a.nodes[(size_t) a.output].inPort, 1.0f });
        else
        {
            const int m = addProcessor (a, e, rng);
            if (m >= 0) { a.edges.push_back ({ a.output, audioOut (a.nodes[(size_t) a.output]), m, a.nodes[(size_t) m].inPort, 1.0f }); a.edges.push_back ({ p, a.nodes[(size_t) p].outPort, m, a.nodes[(size_t) m].inPort, 1.0f }); a.output = m; }
        }
    }
}
// a second source joins: mixed in at a merge point, or cross-modulating a node at audio rate
inline void addSecondSource (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    const int s = addSource (a, e, rng);
    if (s < 0) return;
    const int out = audioOut (a.nodes[(size_t) s]);
    const int target = (int) (rng() % (a.nodes.size() - 1));
    if (rng() % 2 == 0)
    {
        const int port = pickKnobPort (a.nodes[(size_t) target], rng);
        if (port >= 0) { a.edges.push_back ({ s, out, target, port, (0.05f + 0.6f * unit (rng)) * knobScale (a.nodes[(size_t) target], port) }); return; }
    }
    if (a.nodes[(size_t) a.output].role == Role::processor) a.edges.push_back ({ s, out, a.output, a.nodes[(size_t) a.output].inPort, 0.3f + 0.7f * unit (rng) });
    else { a.nodes.pop_back(); }
}
// conditional routing: a level stage on a branch whose level is switched by a (gate-like) modulator
inline void addCondition (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    if (e.gates.empty() || e.modulators.empty()) return;
    const int before = (int) a.nodes.size();
    addStage (a, e, rng, true);
    if ((int) a.nodes.size() == before) return;
    // replace the new branch stage by a gate stage and drive its level
    for (int i = before; i < (int) a.nodes.size(); ++i)
        if (a.nodes[(size_t) i].role == Role::processor)
        {
            const auto it = std::find_if (e.processors.begin(), e.processors.end(), [&] (const auto& o) { return o.type == e.gates[rng() % e.gates.size()]; });
            if (it == e.processors.end()) return;
            auto& n = a.nodes[(size_t) i];
            n.type = it->type; n.inPort = it->input; n.outPort = it->output; n.params.clear(); n.role = Role::gate;
            const auto* gs = specOf (n);
            for (int p = 0; gs && p < (int) gs->ins.size(); ++p)
            {
                const auto& in = gs->ins[(size_t) p];
                if (in.param < 0) continue;
                const auto& nm = gs->params[(size_t) in.param].name;
                if (nm != "Level" && nm != "Gain" && nm != "Amount") continue;
                GNode m; m.type = e.modulators[rng() % e.modulators.size()]; m.role = Role::modulator; m.params = randomSettings (m.type, rng, 60, true);
                a.nodes.push_back (m);
                const auto* ms = specOf (m); const int mo = ms ? firstOut (*ms, SigType::Mod) : -1;
                if (mo >= 0) a.edges.push_back ({ (int) a.nodes.size() - 1, mo, i, p, knobScale (a.nodes[(size_t) i], p) * 2.0f }); else a.nodes.pop_back();
                break;
            }
            return;
        }
}
inline std::optional<Architecture> decode (const std::string& line);
// hierarchical composition: an earlier architecture becomes a subsystem of this one
inline void embed (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    if (e.subsystems.empty()) return;
    const auto& pick = e.subsystems[rng() % e.subsystems.size()];
    const auto sub = decode (pick.second);
    if (! sub) return;
    const int offset = (int) a.nodes.size();
    for (const auto& n : sub->nodes) a.nodes.push_back (n);
    for (auto ed : sub->edges) { ed.from += offset; ed.to += offset; a.edges.push_back (ed); }
    const int subOut = sub->output + offset;
    if (sub->entryNode >= 0)
    {
        // an effect / processing subsystem (from any experiment) is inserted after the current output
        a.edges.push_back ({ a.output, audioOut (a.nodes[(size_t) a.output]), sub->entryNode + offset, sub->entryPort, 1.0f });
        a.output = subOut;
        a.subsystems.push_back (pick.first);
        return;
    }
    const auto& tgt = a.nodes[(size_t) a.output];
    if (tgt.role == Role::processor || tgt.role == Role::gate) a.edges.push_back ({ subOut, audioOut (a.nodes[(size_t) subOut]), a.output, tgt.inPort, 0.5f + 0.5f * unit (rng) });
    else
    {
        const int port = pickKnobPort (a.nodes[(size_t) a.output], rng);
        if (port >= 0) a.edges.push_back ({ subOut, audioOut (a.nodes[(size_t) subOut]), a.output, port, 0.3f * knobScale (a.nodes[(size_t) a.output], port) });
    }
    a.subsystems.push_back (pick.first);
}
inline void removeNode (Architecture& a, int k)
{
    if (k < 0 || k >= (int) a.nodes.size() || k == a.output || k == a.entryNode || a.nodes.size() <= 1) return;
    if (a.nodes[(size_t) k].role == Role::source && a.count (Role::source) <= 1) return;
    // bridge serial paths: what fed k's signal input now feeds k's consumers
    const auto& n = a.nodes[(size_t) k];
    std::vector<GEdge> feeds, consumers, keep;
    for (const auto& ed : a.edges)
    {
        if (ed.to == k && ed.toPort == n.inPort && n.role == Role::processor) feeds.push_back (ed);
        else if (ed.from == k) consumers.push_back (ed);
        else if (ed.to != k) keep.push_back (ed);
    }
    for (const auto& f : feeds) for (const auto& c : consumers) keep.push_back ({ f.from, f.fromPort, c.to, c.toPort, c.amount * f.amount });
    a.edges = keep;
    a.nodes.erase (a.nodes.begin() + k);
    for (auto& ed : a.edges) { if (ed.from > k) --ed.from; if (ed.to > k) --ed.to; }
    if (a.output > k) --a.output;
    if (a.entryNode > k) --a.entryNode;
    a.regions.clear();
}

inline void addMotif (Architecture& a, const Ecosystem& e, std::mt19937& rng);
inline int addEquation (Architecture& a, const Ecosystem& e, std::mt19937& rng);       // SGGraphUniversal.h
inline void mutateEquation (GNode& n, std::mt19937& rng);                               // SGGraphInvention.h
inline std::string originText (const std::string& origin);                              // SGGraphInvention.h
//------------------------------------------------------------------------------ evolution (complexity is adaptive)
inline Architecture random (const Ecosystem& e, std::mt19937& rng, int maxNodes = 8)
{
    Architecture a;
    a.envelope = e.envelope;
    const int s = addSource (a, e, rng);
    if (s < 0) return {};
    a.output = s;
    const int grow = 1 + (int) (rng() % (unsigned) std::max (1, maxNodes / 2));
    for (int k = 0; k < grow && (int) a.nodes.size() < maxNodes; ++k)
    {
        switch (rng() % 9)
        {
            case 0: case 1: case 2: addStage (a, e, rng, false); break;
            case 3: addStage (a, e, rng, true); break;
            case 4: case 5: addModulation (a, e, rng); break;
            case 6: addFeedback (a, rng); break;
            case 7: addSecondSource (a, e, rng); break;
            default: { const auto r = rng() % 3; if (r == 0) embed (a, e, rng); else if (r == 1) addCondition (a, e, rng); else addEquation (a, e, rng); break; }
        }
    }
    return a;
}
inline constexpr int mutationOps = 12;
// op: -1 = uniform choice, otherwise the operation chosen by the adaptive mutation policy; *used reports it
inline Architecture mutate (Architecture a, const Ecosystem& e, std::mt19937& rng, int maxNodes = 8, int op = -1, int* used = nullptr)
{
    const bool room = (int) a.nodes.size() < maxNodes;
    if (op < 0 || op >= mutationOps) op = (int) (rng() % mutationOps);
    if (a.domain == 1 && op == 4) op = 1;                        // effects: no extra sound source layered in
    if (used) *used = op;
    a.regions.clear(); a.oversample = 1;                         // anti-aliasing is chosen again for the new graph
    switch (op)
    {
        case 0: if (room) addStage (a, e, rng, false); break;
        case 1: if (room) addStage (a, e, rng, true); break;
        case 2: if (room) addModulation (a, e, rng); break;
        case 3: if (room) addFeedback (a, rng); break;
        case 4: if (room) addSecondSource (a, e, rng); break;
        case 5: if (room) addCondition (a, e, rng); break;
        case 6: if (room) { if (! e.motifs.empty() && rng() % 2) addMotif (a, e, rng); else embed (a, e, rng); } break;
        case 7: case 8: removeNode (a, (int) (rng() % a.nodes.size())); break;
        case 9:
        {
            auto& n = a.nodes[rng() % a.nodes.size()];
            if (n.type == "equation") mutateEquation (n, rng);                          // mathematical evolution inside the graph
            else if (n.type == "neural_net") n.params = randomSettings (n.type, rng, 70, true);   // topology (Size), weights (Seeds), rate, morph
            else if (n.type != "script" && n.type != "feedback") n.params = randomSettings (n.type, rng, 40, n.role == Role::modulator);
            break;
        }
        case 10: if (! a.edges.empty()) { auto& ed = a.edges[rng() % a.edges.size()]; ed.amount *= 0.5f + unit (rng); } break;
        default:
        {
            // re-target one modulation / cross-modulation edge to another compatible knob
            for (auto& ed : a.edges)
                if (a.nodes[(size_t) ed.from].role == Role::modulator && rng() % 2)
                {
                    const int t = (int) (rng() % a.nodes.size());
                    const int port = pickKnobPort (a.nodes[(size_t) t], rng);
                    if (port >= 0 && t != ed.from && a.nodes[(size_t) t].role != Role::modulator) { ed.to = t; ed.toPort = port; ed.amount = knobScale (a.nodes[(size_t) t], port) * (0.05f + 0.45f * unit (rng)); }
                    break;
                }
        }
    }
    return a;
}
inline Architecture crossover (const Architecture& a, const Architecture& b, std::mt19937& rng)
{
    // b's modulation and feedback sub-networks are grafted onto a (targets remapped onto a's compatible nodes)
    Architecture c = a;
    std::map<int, int> map;
    for (int i = 0; i < (int) b.nodes.size(); ++i)
        if (b.nodes[(size_t) i].role == Role::modulator) { map[i] = (int) c.nodes.size(); c.nodes.push_back (b.nodes[(size_t) i]); }
    for (const auto& ed : b.edges)
    {
        if (! map.count (ed.from)) continue;
        if (map.count (ed.to)) { c.edges.push_back ({ map[ed.from], ed.fromPort, map[ed.to], ed.toPort, ed.amount }); continue; }
        const int t = (int) (rng() % a.nodes.size());
        const int port = pickKnobPort (c.nodes[(size_t) t], rng);
        if (port >= 0) c.edges.push_back ({ map[ed.from], ed.fromPort, t, port, knobScale (c.nodes[(size_t) t], port) * 0.25f });
    }
    // drop grafted modulators that ended up unconnected
    for (int i = (int) c.nodes.size() - 1; i >= (int) a.nodes.size(); --i)
        if (std::none_of (c.edges.begin(), c.edges.end(), [i] (const GEdge& e) { return e.from == i; })) removeNode (c, i);
    return c;
}

//------------------------------------------------------------------------------ the patch (the oscillator itself)
struct Built
{
    Patch patch;
    std::vector<int> nodeIds;            // patch id per architecture node (-1: inside an oversampled region)
    std::vector<int> regionOf;           // region index per node (-1: none)
    std::vector<int> regionIds;          // patch id of each region module
    int envId = -1, inputId = -1;
    bool ok = false;
};
// optional simple research envelope: ~3 ms attack / release, gate x velocity (In = 0, Gate = 1; Out = 0)
inline const std::string& voiceEnvelope()
{
    static const std::string s = "@name \"Voice envelope\"\n@dc off\nin audio In\nin gate Gate\nout audio Out\nvar env;\n@sample\n"
                                 "env = env + min(1, 300 / srate) * (Gate * vel - env);\nOut = In * env;\n";
    return s;
}
// the voice ADHSR settings used by DSP Lab voices (the module's own defaults for Hold, Attack Shape, Velocity)
inline void configureVoiceAdsr (Node& env)
{
    const auto& es = env.spec;
    for (int i = 0; i < env.numParams(); ++i)
    {
        const auto& n = es.params[(size_t) i].name;
        if (n == "Attack") env.setParam (i, 3.0f); else if (n == "Decay") env.setParam (i, 60.0f);
        else if (n == "Sustain") env.setParam (i, 1.0f); else if (n == "Release") env.setParam (i, 25.0f);
    }
}
inline int portNamed (const std::vector<PortSpec>& ports, const char* name) { for (int i = 0; i < (int) ports.size(); ++i) if (ports[(size_t) i].name == name) return i; return -1; }
inline bool spectralModule (const GNode& n)
{
    const auto* s = specOf (n);
    return s && (s->cat == Category::Spectral || s->cat == Category::FFT || s->cat == Category::Granular);
}
// spectral / FFT modules keep their semantics at factor F only when their frame length can grow by F (same window
// duration, same bin spacing in hertz): a numeric FFT / Resolution / Window choice with the F-times larger size
inline bool frameScale (GNode& n, int factor)
{
    if (factor <= 1) return true;
    const auto* s = specOf (n);
    if (! s) return false;
    if (s->cat == Category::Granular) return false;                      // grain engines are not proven rate-independent
    if (s->cat != Category::Spectral && s->cat != Category::FFT) return true;
    for (int i = 0; i < (int) s->params.size(); ++i)
    {
        const auto& ps = s->params[(size_t) i];
        if (! ps.isChoice() || (ps.name != "FFT" && ps.name != "FFT Size" && ps.name != "Resolution" && ps.name != "Window")) continue;
        const auto value = [&] (int k) { try { return std::stoi (ps.choices[(size_t) k]); } catch (...) { return -1; } };
        int cur = (int) std::lround (ps.defV);
        for (auto& [k, v] : n.params) if (k == i) cur = (int) std::lround (v);
        if (cur < 0 || cur >= (int) ps.choices.size() || value (cur) <= 0) return false;
        for (int k = 0; k < (int) ps.choices.size(); ++k)
            if (value (k) == value (cur) * factor)
            {
                n.params.erase (std::remove_if (n.params.begin(), n.params.end(), [i] (auto& q) { return q.first == i; }), n.params.end());
                n.params.push_back ({ i, (float) k });
                return true;
            }
        return false;
    }
    return false;                                                         // no frame parameter: not provably preserved
}
inline std::string encode (const Architecture& a);
inline Architecture subArchitecture (const Architecture& a, const Region& r);
inline Built build (const Architecture& a, float rate, int voices = 8)
{
    Built b;
    auto& p = b.patch;
    p.settings.gridMode = a.domain == 1 ? GridMode::AudioFX : GridMode::Instrument;
    p.settings.voices = voices;
    p.settings.multiThreaded = false;
    p.name = a.domain == 1 ? "Effect architecture" : "Oscillator architecture";
    if (! a.valid()) return b;
    auto* input = p.add ("audio_in", -240, 200);
    if (input == nullptr) return b;
    b.inputId = input->id;
    b.regionOf.assign (a.nodes.size(), -1);
    for (int r = 0; r < (int) a.regions.size(); ++r) for (int k : a.regions[(size_t) r].nodes) if (k >= 0 && k < (int) a.nodes.size()) b.regionOf[(size_t) k] = r;
    float x = 0;
    for (const auto& n : a.nodes)
    {
        const int k = (int) b.nodeIds.size();
        if (b.regionOf[(size_t) k] >= 0) { b.nodeIds.push_back (-1); continue; }
        auto* pn = p.add (n.type, x, n.role == Role::modulator ? 320.0f : n.role == Role::feedback ? 220.0f : 0.0f);
        if (pn == nullptr) return b;
        x += 200;
        b.nodeIds.push_back (pn->id);
        if (n.type == "script")
        {
            const auto prog = ScriptNode::replaceInPatch (p, pn->id, n.script, rate);
            if (! prog || ! prog->ok()) return b;
            pn = p.find (b.nodeIds.back());
        }
        if (n.type == "equation") { ExtraData ex; ex.strings["genome"] = n.script; pn->node->loadExtra (ex); }   // typed-genome node
        for (const auto& [i, v] : n.params) if (i >= 0 && i < pn->node->numParams() && std::isfinite (v)) pn->node->setParam (i, v);
    }
    // oversampled regions: one graph_region module each, running the region's own sub-graph at factor x rate
    for (int r = 0; r < (int) a.regions.size(); ++r)
    {
        auto* rn = p.add ("graph_region", x, 120);
        if (rn == nullptr) return b;
        x += 200;
        ExtraData ex; ex.strings["graph"] = encode (subArchitecture (a, a.regions[(size_t) r]));
        rn->node->loadExtra (ex);
        rn->node->setParam (0, (float) graphruntime::factorIndex (a.regions[(size_t) r].factor));
        b.regionIds.push_back (rn->id);
    }
    const auto idOf = [&] (int k) { return b.regionOf[(size_t) k] >= 0 ? b.regionIds[(size_t) b.regionOf[(size_t) k]] : b.nodeIds[(size_t) k]; };
    const auto outOf = [&] (int k) { return b.regionOf[(size_t) k] >= 0 ? 0 : audioOut (a.nodes[(size_t) k]); };
    for (const auto& ed : a.edges)
    {
        const int rf = b.regionOf[(size_t) ed.from], rt = b.regionOf[(size_t) ed.to];
        if (rf >= 0 && rf == rt) continue;                                        // inside a region
        int src = idOf (ed.from), srcPort = rf >= 0 ? 0 : ed.fromPort, dst = idOf (ed.to), dstPort = rt >= 0 ? 0 : ed.toPort;
        auto* d = p.find (dst);
        if (d == nullptr || dstPort >= (int) d->node->spec.ins.size()) continue;
        if (! p.connect (src, srcPort, dst, dstPort)) continue;
        if (std::abs (ed.amount - 1.0f) > 1.0e-6f) d->node->setInAmount (dstPort, ed.amount);
        if (d->node->spec.ins[(size_t) dstPort].autoMod && std::find (d->shownIns.begin(), d->shownIns.end(), dstPort) == d->shownIns.end()) d->shownIns.push_back (dstPort);
    }
    // gate + velocity: the full ADHSR module (default), the optional simple Script envelope, or none (subsystems)
    int lastId = idOf (a.output), lastPort = outOf (a.output);
    if (a.envelope != Envelope::none)
    {
        auto* env = p.add (a.envelope == Envelope::adhsr ? "adsr" : "script", x, 0);
        if (env == nullptr) return b;
        b.envId = env->id;
        int envIn = 0, envOut = 0;
        if (a.envelope == Envelope::simple)
        {
            if (const auto prog = ScriptNode::replaceInPatch (p, env->id, voiceEnvelope(), rate); ! prog || ! prog->ok()) return b;
        }
        else
        {
            envIn = portNamed (env->node->spec.ins, "In"); envOut = portNamed (env->node->spec.outs, "Out");
            if (envIn < 0 || envOut < 0) return b;
            configureVoiceAdsr (*env->node);
        }
        if (! p.connect (lastId, lastPort, env->id, envIn)) return b;
        lastId = env->id; lastPort = envOut;
        x += 200;
    }
    auto* out = p.add ("audio_out", x + 200, 0);
    if (out == nullptr || ! p.connect (lastId, lastPort, out->id, 0)) return b;
    // host audio input: a subsystem's declared entry, else an audio-rate modulation input of the first source (FM),
    // else the first knob found
    if (a.entryNode >= 0 && a.entryNode < (int) a.nodes.size())
    {
        if (b.regionOf[(size_t) a.entryNode] < 0) p.connect (input->id, 0, b.nodeIds[(size_t) a.entryNode], a.entryPort);
        b.ok = true; return b;
    }
    for (int i = 0; i < (int) a.nodes.size(); ++i)
    {
        if (a.nodes[(size_t) i].role != Role::source || a.nodes[(size_t) i].type == "script" || b.regionOf[(size_t) i] >= 0) continue;
        if (const auto* s = specOf (a.nodes[(size_t) i]))
            if (const int m = modulationPort (*s); m >= 0) { p.connect (input->id, 0, b.nodeIds[(size_t) i], m); b.ok = true; return b; }
    }
    for (int i = 0; i < (int) a.nodes.size(); ++i)
    {
        if (b.regionOf[(size_t) i] >= 0) continue;
        if (a.nodes[(size_t) i].type == "script")
        {
            const auto* sn = p.find (b.nodeIds[(size_t) i]);
            for (int k = 0; sn && k < (int) sn->node->spec.ins.size(); ++k)
                if (sn->node->spec.ins[(size_t) k].name == "FM") { p.connect (input->id, 0, b.nodeIds[(size_t) i], k); b.ok = true; return b; }
            continue;
        }
        if (a.nodes[(size_t) i].role == Role::modulator || a.nodes[(size_t) i].role == Role::feedback) continue;
        if (const auto* s = specOf (a.nodes[(size_t) i])) { const auto k = knobPorts (*s); if (! k.empty()) { p.connect (input->id, 0, b.nodeIds[(size_t) i], k.front()); break; } }
    }
    b.ok = true;
    return b;
}

// the architecture as a playable, measurable voice (a Node, so DSP Bench and the oscillator probes run it)
using PatchVoice = graphruntime::GraphVoice;
inline bench::Factory factory (const Architecture& a, float rate)
{
    return [a, rate] () -> std::unique_ptr<Node>
    {
        auto b = build (a, rate, 1);
        if (! b.ok) return nullptr;
        return std::make_unique<PatchVoice> (std::move (b.patch), a.oversample);
    };
}

//------------------------------------------------------------------------------ oversampled regions (stage / chain / feedback subsystem)
// The region's nodes become their own architecture with an entry (the one external signal input) and its exit as
// output; graph_region runs it per voice in a GraphVoice at factor x rate (band-limited up / down, block-scaled
// Feedback timing). A region is valid only when one external signal enters it, everything leaving it leaves from the
// exit's audio output, no outside modulation touches it, and no other path bypasses it (phase relationships stay).
inline Architecture subArchitecture (const Architecture& a, const Region& r)
{
    Architecture s; s.envelope = Envelope::none;
    std::map<int, int> map;
    for (int k : r.nodes) { map[k] = (int) s.nodes.size(); s.nodes.push_back (a.nodes[(size_t) k]); }
    for (const auto& e : a.edges)
    {
        const bool fi = map.count (e.from), ti = map.count (e.to);
        if (fi && ti) s.edges.push_back ({ map[e.from], e.fromPort, map[e.to], e.toPort, e.amount });
        else if (! fi && ti && s.entryNode < 0) { s.entryNode = map[e.to]; s.entryPort = e.toPort; }
    }
    int exit = -1;
    for (const auto& e : a.edges) if (map.count (e.from) && ! map.count (e.to)) exit = e.from;
    if (map.count (a.output)) exit = a.output;
    s.output = exit >= 0 ? map[exit] : -1;
    return s;
}
inline bool validRegion (const Architecture& a, const std::vector<int>& nodes)
{
    if (nodes.empty()) return false;
    std::set<int> in (nodes.begin(), nodes.end());
    std::set<std::pair<int, int>> entries, sources;
    int exit = in.count (a.output) ? a.output : -1;
    std::vector<int> consumers;
    for (const auto& e : a.edges)
    {
        const bool fi = in.count (e.from), ti = in.count (e.to);
        if (! fi && ti) { entries.insert ({ e.to, e.toPort }); sources.insert ({ e.from, e.fromPort }); }
        if (fi && ! ti)
        {
            if (exit >= 0 && e.from != exit) return false;
            exit = e.from;
            if (e.fromPort != audioOut (a.nodes[(size_t) e.from])) return false;
            consumers.push_back (e.to);
        }
    }
    if (exit < 0 || entries.size() > 1 || sources.size() > 1) return false;
    if (! entries.empty())
    {
        const auto [node, port] = *entries.begin();
        const auto& n = a.nodes[(size_t) node];
        if (n.role != Role::processor && n.role != Role::gate) return false;
        if (port != n.inPort) return false;                                       // outside modulation into the region
        // bypass check: the external source must not reach the consumers without passing through the region
        const int src = sources.begin()->first;
        std::vector<int> stack { src }; std::set<int> seen { src };
        while (! stack.empty())
        {
            const int v = stack.back(); stack.pop_back();
            for (const auto& e : a.edges)
                if (e.from == v && ! in.count (e.to) && seen.insert (e.to).second)
                {
                    if (std::find (consumers.begin(), consumers.end(), e.to) != consumers.end()) return false;
                    stack.push_back (e.to);
                }
        }
    }
    return true;
}
// candidate regions, smallest first: single stages, serial chains, feedback subsystems
inline std::vector<std::vector<int>> candidateRegions (const Architecture& a)
{
    std::vector<std::vector<int>> out;
    const auto add = [&] (std::vector<int> r) { std::sort (r.begin(), r.end()); r.erase (std::unique (r.begin(), r.end()), r.end()); if (validRegion (a, r) && std::find (out.begin(), out.end(), r) == out.end()) out.push_back (r); };
    for (int k = 0; k < (int) a.nodes.size(); ++k)
    {
        if (a.nodes[(size_t) k].role != Role::processor && a.nodes[(size_t) k].role != Role::gate) continue;
        std::vector<int> chain { k };
        add (chain);
        // extend downstream while the next stage is fed only by the chain
        for (int cur = k; ;)
        {
            int next = -1;
            for (const auto& e : a.edges) if (e.from == cur && a.nodes[(size_t) e.to].role == Role::processor && e.toPort == a.nodes[(size_t) e.to].inPort) { next = e.to; break; }
            if (next < 0 || std::find (chain.begin(), chain.end(), next) != chain.end()) break;
            chain.push_back (next); cur = next;
            add (chain);
        }
    }
    // feedback subsystems: nodes on cycles through a Feedback module, plus modulators that only feed them
    for (int f = 0; f < (int) a.nodes.size(); ++f)
    {
        if (a.nodes[(size_t) f].role != Role::feedback) continue;
        const auto reach = [&] (int from, bool forward)
        {
            std::set<int> seen { from }; std::vector<int> st { from };
            while (! st.empty()) { const int v = st.back(); st.pop_back(); for (const auto& e : a.edges) { const int a1 = forward ? e.from : e.to, b1 = forward ? e.to : e.from; if (a1 == v && seen.insert (b1).second) st.push_back (b1); } }
            return seen;
        };
        const auto fw = reach (f, true), bw = reach (f, false);
        std::vector<int> loop;
        for (int v : fw) if (bw.count (v)) loop.push_back (v);
        for (int m = 0; m < (int) a.nodes.size(); ++m)
            if (a.nodes[(size_t) m].role == Role::modulator)
            {
                bool only = true, any = false;
                for (const auto& e : a.edges) if (e.from == m) { any = true; only &= std::find (loop.begin(), loop.end(), e.to) != loop.end(); }
                if (any && only) loop.push_back (m);
            }
        add (loop);
    }
    return out;
}
// graph_control: hidden registry module that feeds a sample-accurate modulation buffer from outside the graph (a
// generated module's mod input) into a module knob. At a higher internal rate (oversampled graph / region) every
// outer sample is held for the matching number of inner samples.
class GraphControlNode final : public Node
{
public:
    using Node::Node;
    void setSource (const float* data, int length, float outerRate, float scaleToParam) noexcept
    {
        buffer = data; count = length; ratio = sr > 0 ? outerRate / sr : 1.0f; scale = scaleToParam; position = 0;
    }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        for (int i = 0; i < c.n; ++i)
        {
            const int k = std::min (count - 1, (int) ((float) (position + i) * ratio));
            const float v = buffer != nullptr && k >= 0 ? buffer[k] * scale : 0.0f;
            out[0][i] = v; out[1][i] = v;
        }
        position += c.n;
    }
    static NodeSpec describe()
    {
        NodeSpec s; s.id = "graph_control"; s.name = "Generated Module Control"; s.cat = Category::Util; s.hidden = true;
        s.help = "Carries the audio-rate modulation input of a generated DSP Lab module to the module knob it controls.";
        s.outs = { pout ("Out", SigType::Mod) };
        return s;
    }
private:
    const float* buffer = nullptr;
    int count = 0, position = 0;
    float ratio = 1.0f, scale = 1.0f;
};
// graph_region: hidden registry module that runs an oversampled region inside a voice (and keeps it in saved patches)
class RegionNode final : public Node
{
public:
    using Node::Node;
    void loadExtra (const ExtraData& d) override { if (auto it = d.strings.find ("graph"); it != d.strings.end()) encoded = it->second; }
    void saveExtra (ExtraData& d) const override { d.strings["graph"] = encoded; }
    // only recorded here: the voices are (re)built in prepare(), never while the audio thread may be processing
    void reserveVoices (int n) override { wanted = std::max (wanted, std::max (1, n)); }
    void prepare (float rate) override;
    void noteOn (int v, const VoiceInfo& vi) override { if (v >= 0 && v < (int) voices.size() && voices[(size_t) v]) voices[(size_t) v]->noteOn (0, vi); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int v = c.perVoice ? c.voice : 0;
        if (v < 0 || v >= (int) voices.size() || ! voices[(size_t) v]) { for (int ch = 0; ch < 2; ++ch) std::fill_n (out[ch], c.n, 0.0f); return; }
        voices[(size_t) v]->process (c, in, out);
    }
    float latencySamples() const override { return voices.empty() || ! voices[0] ? 0.0f : voices[0]->latencySamples(); }
    // the external modulation buffer of a graph_control node inside the region (architecture-local index)
    void setMemberControl (int member, const float* data, int length, float outerRate, float scale) noexcept
    {
        for (auto& v : voices)
            if (v && member >= 0 && member < (int) memberIds.size())
                if (auto* pn = v->graph().find (memberIds[(size_t) member]))
                    if (auto* ctl = dynamic_cast<GraphControlNode*> (pn->node.get())) ctl->setSource (data, length, outerRate, scale);
    }
    // a parameter of a node inside the region (architecture-local index), on every voice
    void setMemberParam (int member, int param, float value)
    {
        for (auto& v : voices) if (v && member >= 0 && member < (int) memberIds.size()) v->setNodeParam (memberIds[(size_t) member], param, value);
    }
    static NodeSpec describe()
    {
        NodeSpec s; s.id = "graph_region"; s.name = "Oversampled Region"; s.cat = Category::Util; s.hidden = true;
        s.help = "A connected part of a DSP Lab graph (a stage, a chain or a feedback subsystem) running oversampled with band-limited resampling.";
        s.params = { choice ("Oversample", { "1x", "2x", "4x", "8x", "16x", "32x" }, 1) };
        s.ins = { pin ("In", SigType::Audio) };
        s.outs = { pout ("Out", SigType::Audio) };
        return s;
    }
private:
    std::string encoded;
    int wanted = 8;
    std::vector<std::unique_ptr<graphruntime::GraphVoice>> voices;
    std::vector<int> memberIds;
};

//------------------------------------------------------------------------------ aliasing, separated from everything that only LOOKS like it
// The note is rendered at the host rate R and at reference rates 4R and 8R (identical bin width in hertz, transients
// skipped, levels aligned). The reference content ABOVE R/2 is folded onto the host band as sampling at R would fold
// it: the PREDICTED alias map. Host-rate excess energy (beyond 3 dB of the reference) is split per band into
//   aliasing   = excess explained by the prediction where the reference itself has little legitimate energy,
//   uncertain  = excess explained by the prediction in bands that ALSO carry legitimate reference energy (the bins
//                cannot tell the two apart), or anything measured while the two references disagree,
//   divergence = excess the prediction does not explain (chaotic / recurrent / numerical trajectories).
// Confidence = agreement of the 4R and 8R references inside the host band. Architecture awareness: graphs with
// feedback, recurrent modulation networks or noise are treated as possibly chaotic, so disagreement between rates
// becomes "uncertain" / "divergence", never a rejection by itself. Several pitches and an FM condition are probed.
struct AliasReport { double aliasing = 0, uncertain = 0, divergence = 0, confidence = 1; bool chaotic = false, ok = false; };
inline bool possiblyChaotic (const Architecture& a)
{
    if (a.count (Role::feedback) > 0) return true;
    for (const auto& n : a.nodes) if (n.type.find ("noise") != std::string::npos || n.type.find ("chaos") != std::string::npos || n.type == "neural_net") return true;
    for (const auto& e : a.edges) if (a.nodes[(size_t) e.from].role == Role::modulator && a.nodes[(size_t) e.to].role == Role::modulator) return true;
    return false;
}
// drive (optional): an input signal (t, rate, hz) instead of a note - for effects and filters; the three probe pitches
// become three drive frequencies
inline AliasReport aliasing (const bench::Factory& f, float rate, const std::function<bool()>& stop, bool modulated = true, bool chaoticHint = false,
                             const std::function<float (int64_t, float, float)>& drive = {})
{
    AliasReport rep; rep.chaotic = chaoticHint;
    constexpr int bandsPerOct = 6, nb = 72;
    const auto bandOf = [] (double hz) { return std::clamp ((int) (bandsPerOct * std::log2 (std::max (hz, 50.0) / 50.0)), 0, nb - 1); };
    struct Bands { std::vector<double> host, folded; };
    const auto render = [&] (float note, int cond, float r, int fftN, Bands& out) -> bool
    {
        auto n = f();
        if (! n) return false;
        bench::detail::Rig rig (std::move (n), r);
        const float hz = 440.0f * std::exp2 ((note - 69.0f) / 12.0f) * 4.0f;
        std::function<float (int64_t)> fm;
        if (drive) fm = [&drive, r, hz] (int64_t t) { return drive (t, r, hz); };
        else { rig.noteOn (note); fm = [r, cond] (int64_t t) { return cond ? float (0.12 * std::sin (6.283185307179586 * 211.0 * double (t) / r)) : 0.0f; }; }
        rig.render ((int) (r * 0.2f), fm);                                    // transient
        out.host.assign (nb, 0.0); out.folded.assign (nb, 0.0);
        for (int k = 0; k < 6; ++k)
        {
            if (stop()) return false;
            rig.render (fftN, fm);
            for (float v : rig.L) if (! std::isfinite (v) || std::abs (v) > 1.0f) return false;
            const auto pw = bench::detail::power (rig.L, 0, fftN);
            for (size_t j = 1; j < pw.size(); ++j)
            {
                const double binHz = (double) j * r / fftN;
                if (binHz <= 0.45 * rate) { if (binHz >= 50.0) out.host[(size_t) bandOf (binHz)] += pw[j]; continue; }
                double fold = std::fmod (binHz, (double) rate);
                if (fold > rate * 0.5) fold = rate - fold;
                if (fold >= 50.0 && fold <= 0.45 * rate) out.folded[(size_t) bandOf (fold)] += pw[j];
            }
        }
        return true;
    };
    const auto total = [] (const std::vector<double>& v) { double t = 0; for (double x : v) t += x; return t; };
    bool first = true;
    for (const float note : { 57.0f, 81.0f, 93.0f })
        for (int cond = 0; cond < (modulated ? 2 : 1); ++cond)
        {
            Bands h, r4, r8;
            if (! render (note, cond, rate, 4096, h) || ! render (note, cond, rate * 4.0f, 16384, r4)) return rep;
            const double t1 = total (h.host), t4 = total (r4.host);
            if (t1 < 1.0e-12 || t4 < 1.0e-12) return rep;
            const double g4 = t1 / t4;
            // the second reference (8R) is rendered once, on the first condition: reference convergence / confidence
            double agree = 1.0;
            if (first)
            {
                if (! render (note, cond, rate * 8.0f, 32768, r8)) return rep;
                const double t8 = total (r8.host);
                if (t8 > 1.0e-12)
                {
                    double d = 0, s = 0;
                    for (int k = 0; k < nb; ++k) { const double a4 = r4.host[(size_t) k] / t4, a8 = r8.host[(size_t) k] / t8; d += std::abs (a4 - a8); s += a4 + a8; }
                    agree = s > 0 ? 1.0 - d / s : 0.0;
                }
                rep.confidence = std::clamp (agree, 0.0, 1.0);
                first = false;
            }
            double al = 0, un = 0, dv = 0;
            for (int k = 0; k < nb; ++k)
            {
                const double legit = g4 * r4.host[(size_t) k];
                const double excess = std::max (0.0, h.host[(size_t) k] - 2.0 * legit);
                const double predicted = g4 * r4.folded[(size_t) k];
                const double explained = std::min (excess, predicted);
                if (legit > predicted) un += explained;                       // shares its bins with real content
                else al += explained;
                dv += excess - explained;
            }
            const bool trustworthy = rep.confidence >= 0.8 && ! (rep.chaotic && rep.confidence < 0.95);
            if (! trustworthy) { un += al; al = 0; }
            rep.aliasing = std::max (rep.aliasing, al / t1);
            rep.uncertain = std::max (rep.uncertain, un / t1);
            rep.divergence = std::max (rep.divergence, dv / t1);
        }
    if (rep.divergence > 0.2) rep.chaotic = true;
    rep.ok = true;
    return rep;
}
inline AliasReport aliasing (const Architecture& a, float rate, const std::function<bool()>& stop)
{
    return aliasing (factory (a, rate), rate, stop, true, possiblyChaotic (a));
}

//------------------------------------------------------------------------------ adaptive oversampling (stage / region / feedback subsystem / whole graph)
// Configurations are tried cheapest first and measured, never assumed: (1) the modules' own Oversample / Quality
// choices one step at a time (stage level), (2) graph_region oversampling of the smallest valid region at 2x, 4x,
// 8x (chains and feedback subsystems), (3) the whole graph at 2x .. 32x. The first configuration whose confident
// aliasing passes and whose measured CPU fits wins. Levels are never nested: region / whole-graph configurations start
// from the original module settings and exclude each other. Graphs with spectral (frame-based) modules are only
// oversampled where those modules are not inside the oversampled part.
inline double costOf (const Architecture& a, float rate)
{
    auto n = factory (a, rate)();
    if (! n) return 1.0e12;
    bench::detail::Rig rig (std::move (n), rate);
    rig.noteOn (57.0f);
    rig.render (2048, {});
    const auto t0 = std::chrono::steady_clock::now();
    rig.render (8192, {});
    return std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - t0).count() / 8192.0;
}
inline bool raiseStageQuality (Architecture& a, std::string& what)
{
    bool changed = false;
    for (auto& n : a.nodes)
    {
        const auto* s = specOf (n);
        if (! s) continue;
        for (int i = 0; i < (int) s->params.size(); ++i)
        {
            const auto& ps = s->params[(size_t) i];
            if (! ps.isChoice() || (ps.name != "Oversample" && ps.name != "Oversampling" && ps.name != "Quality")) continue;
            float cur = ps.defV;
            for (auto& [k, v] : n.params) if (k == i) cur = v;
            const float next = std::min ((float) ps.choices.size() - 1, cur + 1);
            if (next <= cur) continue;
            n.params.erase (std::remove_if (n.params.begin(), n.params.end(), [i] (auto& q) { return q.first == i; }), n.params.end());
            n.params.push_back ({ i, next });
            changed = true;
            what = "raised " + s->name + " " + ps.name + " to " + ps.choices[(size_t) next];
        }
    }
    return changed;
}
inline bool antiAlias (Architecture& a, float rate, double threshold, const std::function<bool()>& stop, AliasReport& rep, std::string& strategy,
                       double cpuBudgetNs = 8000.0)
{
    if (rep.aliasing <= threshold) { strategy = "the modules' own band-limiting (no oversampling needed)"; return true; }
    const Architecture original = a;
    const auto passes = [&] (const Architecture& c, AliasReport& r) { r = aliasing (c, rate, stop); return r.ok && r.aliasing <= threshold; };
    struct Option { Architecture arch; std::string what; };
    std::vector<Option> options;
    // (1) stage level: module settings, up to four steps
    {
        Architecture c = original; std::string what;
        for (int step = 0; step < 4 && raiseStageQuality (c, what); ++step) options.push_back ({ c, "stage: " + what });
    }
    // (2) regions: smallest first; (3) whole graph
    // spectral modules inside an oversampled part get F-times larger frames, or the option is dropped
    const auto scaled = [] (Architecture c, const std::vector<int>& members, int f) -> std::optional<Architecture>
    {
        for (int k : members) if (! frameScale (c.nodes[(size_t) k], f)) return std::nullopt;
        return c;
    };
    std::vector<int> everyNode (original.nodes.size()); std::iota (everyNode.begin(), everyNode.end(), 0);
    const auto regions = candidateRegions (original);
    const int start = rep.aliasing < threshold * 10 ? 2 : rep.aliasing < threshold * 100 ? 4 : 8;    // aliasing risk -> first factor
    for (int f = start; f <= 8; f *= 2)
        for (size_t r = 0; r < regions.size() && r < 3; ++r)
        {
            auto fitted = scaled (original, regions[r], f);
            if (! fitted) continue;
            Architecture c = *fitted; c.regions = { Region { regions[r], f } };
            bool feedback = false; for (int k : regions[r]) feedback |= original.nodes[(size_t) k].role == Role::feedback;
            options.push_back ({ c, std::string (feedback ? "feedback subsystem" : regions[r].size() == 1 ? "stage" : "processing chain") + " of "
                                    + std::to_string (regions[r].size()) + " node" + (regions[r].size() == 1 ? "" : "s") + " oversampled " + std::to_string (f) + "x" });
        }
    for (int f = start; f <= 32; f *= 2)
        if (auto fitted = scaled (original, everyNode, f)) { Architecture c = *fitted; c.oversample = f; options.push_back ({ c, "whole graph oversampled " + std::to_string (f) + "x" }); }
    // cheapest first (measured)
    std::vector<std::pair<double, size_t>> order;
    for (size_t k = 0; k < options.size() && ! stop(); ++k) order.push_back ({ costOf (options[k].arch, rate), k });
    std::sort (order.begin(), order.end());
    int tried = 0;
    for (const auto& [ns, k] : order)
    {
        if (stop() || ns > cpuBudgetNs || ++tried > 8) break;
        AliasReport r;
        if (passes (options[k].arch, r))
        {
            a = options[k].arch; rep = r;
            strategy = options[k].what + " (" + std::to_string ((int) ns) + " ns/sample measured)";
            const double lat = a.oversample > 1 ? graphruntime::Oversampler().latency() : 0.0;
            if (a.oversample > 1 || ! a.regions.empty())
            {
                graphruntime::Oversampler o; o.prepare (std::max (a.oversample, a.regions.empty() ? 1 : a.regions[0].factor), 64);
                strategy += "; band-limited half-band resampling, latency " + std::to_string (o.latency()).substr (0, 5) + " samples (reported to the host)";
            }
            (void) lat;
            return true;
        }
    }
    a = original;
    return false;
}
// long-term stability: a held note for several seconds stays within a sane level band (evolution allowed, runaway not)
inline bool longTermStable (const bench::Factory& f, float rate, const std::function<bool()>& stop, double* movement = nullptr)
{
    auto n = f();
    if (! n) return false;
    bench::detail::Rig rig (std::move (n), rate);
    rig.noteOn (57.0f);
    std::vector<double> levels;
    const int chunk = (int) (rate * 0.5f);
    for (int k = 0; k < 12; ++k)
    {
        if (stop()) return false;
        rig.render (chunk, {});
        double e = 0, m = 0;
        for (float v : rig.L) { if (! std::isfinite (v) || std::abs (v) > 1.0f) return false; e += (double) v * v; m += v; }
        const double rms = std::sqrt (e / chunk);
        if (std::abs (m / chunk) > 0.2 * std::max (rms, 1.0e-9) && rms > 1.0e-4) return false;      // DC creep
        levels.push_back (rms);
    }
    auto sorted = levels; std::sort (sorted.begin(), sorted.end());
    const double median = sorted[sorted.size() / 2];
    if (median < 1.0e-3) return false;
    double mv = 0;
    for (size_t k = 0; k < levels.size(); ++k)
    {
        if (levels[k] < median * 0.03 || levels[k] > median * 4.0) return false;
        if (k) mv += std::abs (std::log (std::max (levels[k], 1e-9) / std::max (levels[k - 1], 1e-9)));
    }
    if (movement) *movement = mv / (levels.size() - 1);
    return true;
}

//------------------------------------------------------------------------------ meaningful controls (sensitivity analysis)
struct Control { int node = -1; int param = -1; std::string name; double effect = 0; };
struct Features { double brightness = 0, motion = 0, level = 0; std::vector<double> shape; bool ok = false; };
// rendering (CPU, the graph's own modules) and analysis (spectral transforms: CPU or Vulkan, see hybrid::Spectra)
inline std::vector<float> featureAudio (const bench::Factory& f, float rate)
{
    auto n = f();
    if (! n) return {};
    bench::detail::Rig rig (std::move (n), rate);
    rig.noteOn (57.0f);
    rig.render ((int) (rate * 0.1f), {});
    rig.render (8192, {});
    for (float v : rig.L) if (! std::isfinite (v)) return {};
    return rig.L;
}
inline Features analyse (const std::vector<float>& x, hybrid::Spectra& spectra)
{
    Features r;
    if (x.size() < 8192) return r;
    const auto a = spectra.power (x.data(), 4096), b = spectra.power (x.data() + 4096, 4096);
    double ta = 0, tb = 0, c = 0, mv = 0;
    r.shape.assign (32, 0.0);
    for (size_t j = 1; j < a.size(); ++j)
    {
        ta += a[j]; tb += b[j]; c += a[j] * std::log2 ((double) j);
        r.shape[(size_t) std::min (31, (int) (4.0 * std::log2 ((double) j)))] += a[j] + b[j];
    }
    if (ta + tb < 1.0e-10) return r;
    for (size_t j = 1; j < a.size(); ++j) mv += std::abs (a[j] / ta - b[j] / tb);
    double s = 0; for (auto& v : r.shape) s += v; for (auto& v : r.shape) v /= s;
    r.brightness = c / ta; r.motion = mv * 0.5; r.level = std::sqrt (ta + tb); r.ok = true;
    return r;
}
inline Features features (const bench::Factory& f, float rate, hybrid::Spectra* spectra = nullptr)
{
    hybrid::Spectra local;
    return analyse (featureAudio (f, rate), spectra ? *spectra : local);
}
// independent candidates are rendered concurrently on CPU threads (each owns its modules); the analysis of the
// whole batch then goes through one Spectra scheduler (Vulkan when it is verified and faster)
inline std::vector<std::vector<float>> renderBatch (const std::vector<Architecture>& variants, float rate, const std::function<bool()>& stop)
{
    std::vector<std::vector<float>> out (variants.size());
    const size_t lanes = std::max (1u, std::min (8u, std::thread::hardware_concurrency()));
    for (size_t start = 0; start < variants.size() && ! stop(); start += lanes)
    {
        std::vector<std::future<std::vector<float>>> jobs;
        for (size_t k = start; k < std::min (variants.size(), start + lanes); ++k)
            jobs.push_back (std::async (std::launch::async, [&variants, k, rate] { return featureAudio (factory (variants[k], rate), rate); }));
        for (size_t k = 0; k < jobs.size(); ++k) out[start + k] = jobs[k].get();
    }
    return out;
}
inline std::vector<Control> discoverControls (const Architecture& a, float rate, const std::function<bool()>& stop, int maxControls = 6, hybrid::Spectra* spectra = nullptr)
{
    std::vector<Control> found;
    std::map<std::string, int> used;
    struct Probe { int node, param; };
    std::vector<Probe> probes; std::vector<Architecture> variants;
    for (int k = 0; k < (int) a.nodes.size(); ++k)
    {
        const auto& node = a.nodes[(size_t) k];
        if (node.type == "script" || node.type == "feedback") continue;
        auto probe = Registry::get().create (node.type);
        if (! probe) continue;
        int tested = 0;
        for (int i = 0; i < probe->numParams() && tested < 4; ++i)
        {
            const auto& ps = probe->spec.params[(size_t) i];
            if (ps.isChoice() || ps.isInt) continue;
            ++tested;
            auto lo = a, hi = a;
            auto set = [&] (Architecture& x, float v)
            {
                auto& s = x.nodes[(size_t) k].params;
                s.erase (std::remove_if (s.begin(), s.end(), [&] (auto& q) { return q.first == i; }), s.end());
                s.push_back ({ i, v });
            };
            set (lo, ps.fromNorm (0.15f)); set (hi, ps.fromNorm (0.85f));
            probes.push_back ({ k, i }); variants.push_back (std::move (lo)); variants.push_back (std::move (hi));
        }
    }
    const auto audio = renderBatch (variants, rate, stop);
    hybrid::Spectra local;
    auto& sp = spectra ? *spectra : local;
    for (size_t q = 0; q < probes.size() && ! stop(); ++q)
    {
        const auto fl = analyse (audio[2 * q], sp), fh = analyse (audio[2 * q + 1], sp);
        if (! fl.ok || ! fh.ok) continue;
        const auto& node = a.nodes[(size_t) probes[q].node];
        double shapeD = 0; for (size_t j = 0; j < fl.shape.size(); ++j) shapeD += std::abs (fl.shape[j] - fh.shape[j]);
        const double dBright = fh.brightness - fl.brightness, dMotion = fh.motion - fl.motion;
        if (shapeD < 0.08 && std::abs (dMotion) < 0.05) continue;                 // level-only or inaudible: not a control
        std::string name = node.role == Role::modulator ? (std::abs (dMotion) > 0.05 ? "Evolution Rate" : "Modulation Character")
                         : node.role == Role::gate ? "Routing Balance"
                         : std::abs (dMotion) > std::max (0.05, std::abs (dBright) * 0.1) ? "Spectral Motion"
                         : dBright > 0.15 ? "Harmonic Density" : dBright < -0.15 ? "Darkness"
                         : node.type.find ("res") != std::string::npos ? "Resonance Structure" : "Timbre";
        const int c = ++used[name];
        if (c > 1) name += " " + std::to_string (c);
        found.push_back ({ probes[q].node, probes[q].param, name, shapeD + std::abs (dMotion) });
    }
    std::sort (found.begin(), found.end(), [] (const Control& x, const Control& y) { return x.effect > y.effect; });
    if ((int) found.size() > maxControls) found.resize ((size_t) maxControls);
    return found;
}

//------------------------------------------------------------------------------ persistence (provenance / reuse)
inline std::string hex (const std::string& s) { std::ostringstream o; o << std::hex << std::setfill ('0'); for (unsigned char c : s) o << std::setw (2) << (int) c; return o.str(); }
inline std::string unhex (const std::string& h) { std::string s; for (size_t i = 0; i + 1 < h.size(); i += 2) s.push_back ((char) std::stoi (h.substr (i, 2), nullptr, 16)); return s; }
inline std::string encodeSettings (const Settings& s) { std::string r; for (auto& [i, v] : s) r += std::to_string (i) + ":" + std::to_string (v) + ","; return r.empty() ? "-" : r; }
inline Settings decodeSettings (const std::string& t)
{
    Settings r; if (t == "-") return r;
    std::istringstream in (t); std::string item;
    while (std::getline (in, item, ',')) { const auto c = item.find (':'); if (c == std::string::npos) continue; try { r.push_back ({ std::stoi (item.substr (0, c)), std::stof (item.substr (c + 1)) }); } catch (...) {} }
    return r;
}
inline std::string tok (const std::string& s) { return s.empty() ? std::string ("-") : s; }
inline std::string untok (const std::string& s) { return s == "-" ? std::string() : s; }
// M3: nodes, edges, output, subsystems, then envelope, whole-graph oversampling, entry and regions (one line).
// M2 (graphs of the previous version, measured with the simple envelope) and M1 (linear) still decode.
inline std::string encode (const Architecture& a)
{
    std::ostringstream o;
    o << std::setprecision (9);
    o << "M3 " << a.nodes.size() << ' ' << a.edges.size() << ' ' << a.output << ' ' << a.subsystems.size();
    for (const auto& n : a.nodes)
        o << ' ' << n.type << ' ' << (int) n.role << ' ' << n.inPort << ' ' << n.outPort << ' ' << encodeSettings (n.params) << ' ' << tok (hex (n.origin)) << ' ' << tok (hex (n.script));
    for (const auto& e : a.edges) o << ' ' << e.from << ' ' << e.fromPort << ' ' << e.to << ' ' << e.toPort << ' ' << e.amount;
    for (const auto& s : a.subsystems) o << ' ' << tok (hex (s));
    o << ' ' << (int) a.envelope << ' ' << a.oversample << ' ' << a.entryNode << ' ' << a.entryPort << ' ' << a.regions.size();
    for (const auto& r : a.regions) { o << ' ' << r.factor << ' ' << r.nodes.size(); for (int k : r.nodes) o << ' ' << k; }
    if (a.domain != 0) o << " D " << a.domain;           // optional trailing fields (older M3 lines have none)
    if (a.kind >= 0) o << " K " << a.kind;
    return o.str();
}
inline std::optional<Architecture> decodeM1 (std::istringstream& in);
inline std::optional<Architecture> decode (const std::string& line)
{
    std::istringstream in (line);
    std::string tag;
    if (! (in >> tag)) return std::nullopt;
    if (tag == "M1") return decodeM1 (in);
    if (tag != "M2" && tag != "M3") return std::nullopt;
    Architecture a; size_t nn = 0, ne = 0, ns = 0;
    if (! (in >> nn >> ne >> a.output >> ns) || nn > 4096 || ne > 65536 || ns > 4096) return std::nullopt;
    for (size_t k = 0; k < nn; ++k)
    {
        GNode n; int role = 0; std::string st, origin, code;
        if (! (in >> n.type >> role >> n.inPort >> n.outPort >> st >> origin >> code)) return std::nullopt;
        n.role = (Role) std::clamp (role, 0, 4); n.params = decodeSettings (st);
        n.origin = untok (origin).empty() ? std::string() : unhex (origin);
        n.script = untok (code).empty() ? std::string() : unhex (code);
        if (n.type != "script" && Registry::get().create (n.type) == nullptr) return std::nullopt;     // module no longer available
        a.nodes.push_back (n);
    }
    for (size_t k = 0; k < ne; ++k)
    {
        GEdge e;
        if (! (in >> e.from >> e.fromPort >> e.to >> e.toPort >> e.amount)) return std::nullopt;
        a.edges.push_back (e);
    }
    for (size_t k = 0; k < ns; ++k) { std::string s; if (! (in >> s)) return std::nullopt; a.subsystems.push_back (untok (s).empty() ? std::string() : unhex (s)); }
    if (tag == "M2") a.envelope = Envelope::simple;                 // what those discoveries were measured with
    else
    {
        int env = 0; size_t nr = 0;
        if (! (in >> env >> a.oversample >> a.entryNode >> a.entryPort >> nr) || nr > 64) return std::nullopt;
        a.envelope = (Envelope) std::clamp (env, 0, 2);
        a.oversample = std::clamp (a.oversample, 1, 32);
        for (size_t r = 0; r < nr; ++r)
        {
            Region g; size_t cnt = 0;
            if (! (in >> g.factor >> cnt) || cnt > nn) return std::nullopt;
            g.factor = std::clamp (g.factor, 1, 32);
            for (size_t k = 0; k < cnt; ++k) { int v = 0; if (! (in >> v) || v < 0 || v >= (int) nn) return std::nullopt; g.nodes.push_back (v); }
            a.regions.push_back (g);
        }
        for (std::string tag2; in >> tag2;)
        {
            int v = 0;
            if (! (in >> v)) break;
            if (tag2 == "D") a.domain = std::clamp (v, 0, 1);
            else if (tag2 == "K") a.kind = std::clamp (v, 0, 2);
        }
    }
    if (! a.valid()) return std::nullopt;
    return a;
}
// v1 (linear) architectures from earlier sessions are converted to graphs
inline std::optional<Architecture> decodeM1 (std::istringstream& in)
{
    std::string src, partner, mod, mod2; float coupling = 0, feedback = 0, depth = 0; int modStage = -1, modPort = -1; size_t n = 0;
    if (! (in >> src >> partner >> coupling >> feedback >> depth >> modStage >> modPort >> mod >> mod2 >> n) || n > 64) return std::nullopt;
    std::vector<lab::Operation> chain;
    for (size_t k = 0; k < n; ++k)
    {
        lab::Operation op; int it = 0, ot = 0; std::string st;
        if (! (in >> op.type >> op.input >> op.output >> it >> ot >> st)) return std::nullopt;
        op.parameters = decodeSettings (st); chain.push_back (op);
    }
    std::string s1, s2, s3, s4, origin, code;
    if (! (in >> s1 >> s2 >> s3 >> s4 >> origin >> code)) return std::nullopt;
    Architecture a;
    GNode s; s.type = untok (src); s.role = Role::source; s.params = decodeSettings (s1);
    if (s.type == "script") { s.origin = untok (origin).empty() ? std::string() : unhex (origin); s.script = untok (code).empty() ? std::string() : unhex (code); }
    a.nodes.push_back (s); a.output = 0;
    for (const auto& op : chain)
    {
        GNode p; p.type = op.type; p.role = Role::processor; p.inPort = op.input; p.outPort = op.output; p.params = op.parameters;
        a.edges.push_back ({ a.output, audioOut (a.nodes[(size_t) a.output]), (int) a.nodes.size(), p.inPort, 1.0f });
        a.nodes.push_back (p); a.output = (int) a.nodes.size() - 1;
    }
    if (! untok (partner).empty())
        if (const auto* ss = specOf (a.nodes[0])) if (const int m = modulationPort (*ss); m >= 0)
        { GNode q; q.type = untok (partner); q.role = Role::source; q.params = decodeSettings (s2); a.nodes.push_back (q); a.edges.push_back ({ (int) a.nodes.size() - 1, audioOut (q), 0, m, coupling }); }
    if (! untok (mod).empty())
    {
        GNode m; m.type = untok (mod); m.role = Role::modulator; m.params = decodeSettings (s3);
        const int target = modStage >= 0 && modStage + 1 < (int) a.nodes.size() ? modStage + 1 : 0;
        const auto* ts = specOf (a.nodes[(size_t) target]); const auto* ms = specOf (m);
        if (ts && ms) { auto ports = knobPorts (*ts); if (! ports.empty()) { const int port = modPort >= 0 && std::find (ports.begin(), ports.end(), modPort) != ports.end() ? modPort : ports[std::hash<std::string>{} (m.type) % ports.size()]; a.nodes.push_back (m); a.edges.push_back ({ (int) a.nodes.size() - 1, firstOut (*ms, SigType::Mod), target, port, depth * knobScale (a.nodes[(size_t) target], port) }); } }
    }
    if (std::abs (feedback) > 1e-3f)
        if (const auto* ss = specOf (a.nodes[0])) if (const int m = modulationPort (*ss); m >= 0)
        { GNode f; f.type = "feedback"; f.role = Role::feedback; f.params = { { 1, feedback } }; a.nodes.push_back (f); const int fi = (int) a.nodes.size() - 1; a.edges.push_back ({ a.output, audioOut (a.nodes[(size_t) a.output]), fi, 0, 1.0f }); a.edges.push_back ({ fi, 0, 0, m, 1.0f }); }
    if (! a.valid()) return std::nullopt;
    for (const auto& node : a.nodes) if (node.type != "script" && Registry::get().create (node.type) == nullptr) return std::nullopt;
    return a;
}
// structural identity (duplicate rejection across sessions, Standalone and VST3 share the archive)
inline std::string shape (const Architecture& a)
{
    std::vector<std::string> parts;
    for (const auto& n : a.nodes) parts.push_back (std::to_string ((int) n.role) + n.type + (n.type == "script" ? "#" + std::to_string (std::hash<std::string>{} (n.script)) : std::string()));
    std::vector<std::string> edges;
    for (const auto& e : a.edges) edges.push_back (parts[(size_t) e.from] + ">" + parts[(size_t) e.to] + ":" + std::to_string (e.toPort));
    std::sort (parts.begin(), parts.end()); std::sort (edges.begin(), edges.end());
    std::string s = "M:";
    for (auto& p : parts) s += p + ",";
    s += "|";
    for (auto& e : edges) s += e + ",";
    return s;
}

//------------------------------------------------------------------------------ Graph -> Script compiler (+ C++ from its register program)
// Every node must have a faithful Script form: Script nodes, Feedback (compiled here), or a built-in module whose code
// version (ScriptNode::templateFor) is complete and not marked as a naive approximation. Nodes are composed in
// dependency order with prefixed identifiers; cables become sums with their amounts; knob modulation is added to the
// knob and clamped to its range like the engine does; Feedback is a delay of the engine's internal block.
struct Export { std::string script, cpp, why; bool ok = false; };
inline bool isBuiltinIdent (const std::string& id)
{
    static const std::set<std::string> keep = [] {
        std::set<std::string> s { "if", "else", "var", "buf", "in", "out", "param", "choice", "audio", "mod", "pitch", "gate", "phase" };
        for (const auto& b : script::builtinVars()) s.insert (b.name);
        for (const auto& b : script::builtinFuncs()) s.insert (b.name);
        return s;
    }();
    return keep.count (id) > 0;
}
inline std::string prefixed (const std::string& code, const std::string& pre, const std::set<std::string>& local)
{
    std::string out; out.reserve (code.size() + 64);
    for (size_t i = 0; i < code.size();)
    {
        const char c = code[i];
        if (c == '/' && i + 1 < code.size() && code[i + 1] == '/') { const auto e = code.find ('\n', i); out += code.substr (i, e == std::string::npos ? std::string::npos : e - i); i = e == std::string::npos ? code.size() : e; continue; }
        if (c == '"') { const auto e = code.find ('"', i + 1); out += code.substr (i, e == std::string::npos ? std::string::npos : e - i + 1); i = e == std::string::npos ? code.size() : e + 1; continue; }
        if (std::isalpha ((unsigned char) c) || c == '_')
        {
            size_t j = i; while (j < code.size() && (std::isalnum ((unsigned char) code[j]) || code[j] == '_')) ++j;
            const auto id = code.substr (i, j - i);
            const bool number = i > 0 && (std::isdigit ((unsigned char) code[i - 1]) || code[i - 1] == '.');   // 1e5
            out += (! number && local.count (id) && ! isBuiltinIdent (id)) || (! number && ! isBuiltinIdent (id) && local.empty()) ? pre + id : id;
            i = j; continue;
        }
        out += c; ++i;
    }
    return out;
}
struct ParsedScript { std::vector<std::pair<std::string, std::string>> ins, outs; std::vector<std::string> params, decls; std::string init, block, sample, draw; bool ok = true; };
inline ParsedScript parseScript (const std::string& src)
{
    ParsedScript p;
    std::istringstream in (src);
    std::string line, *section = nullptr;
    for (std::string raw; std::getline (in, raw);)
    {
        line = raw;
        const auto t = line.find_first_not_of (" \t");
        const std::string trimmed = t == std::string::npos ? std::string() : line.substr (t);
        if (trimmed.rfind ("@init", 0) == 0) { section = &p.init; continue; }
        if (trimmed.rfind ("@block", 0) == 0) { section = &p.block; continue; }
        if (trimmed.rfind ("@sample", 0) == 0) { section = &p.sample; continue; }
        if (trimmed.rfind ("@draw", 0) == 0) { section = &p.draw; continue; }   // displays are not part of the sound (dropped)
        if (section) { *section += raw + "\n"; continue; }
        std::istringstream w (trimmed); std::string kw; w >> kw;
        if (kw == "in" || kw == "out") { std::string kind, name; w >> kind >> name; (kw == "in" ? p.ins : p.outs).push_back ({ kind, name }); }
        else if (kw == "param" || kw == "choice") { std::string name; w >> name; p.params.push_back (name); }
        else if (kw == "var" || kw == "buf") p.decls.push_back (trimmed);
        else if (! trimmed.empty() && trimmed[0] == '@' && kw != "@name" && kw != "@category" && kw != "@dc" && kw != "@optimize" && kw != "@mono" && kw != "@global" && kw != "@poly") p.ok = false;
    }
    return p;
}
inline std::set<std::string> identifiersOf (const std::string& code)
{
    std::set<std::string> ids;
    for (size_t i = 0; i < code.size();)
    {
        if (code[i] == '/' && i + 1 < code.size() && code[i + 1] == '/') { const auto e = code.find ('\n', i); i = e == std::string::npos ? code.size() : e; continue; }
        if (std::isalpha ((unsigned char) code[i]) || code[i] == '_')
        {
            size_t j = i; while (j < code.size() && (std::isalnum ((unsigned char) code[j]) || code[j] == '_')) ++j;
            if (! (i > 0 && (std::isdigit ((unsigned char) code[i - 1]) || code[i - 1] == '.'))) ids.insert (code.substr (i, j - i));
            i = j; continue;
        }
        ++i;
    }
    return ids;
}
inline std::string num (double v) { std::ostringstream o; o << std::setprecision (9) << v; auto s = o.str(); if (s.find_first_of (".e") == std::string::npos) s += ".0"; return s; }
// the ADHSR module (In -> Out VCA) as Script: the same stage machine, curves and retrigger as ADSRNode, with the
// published knob values (Hold, Attack Shape and Velocity included). A new note re-arms the gate like noteOn().
inline std::string adhsrScript (const Node& env)
{
    float v[7] { 5, 300, 0.7f, 400, 0, 1, 0.5f };
    for (int i = 0; i < std::min (7, env.numParams()); ++i) v[i] = env.p (i);
    const auto k = [&] (int i) { return num (v[i]); };
    return "@name \"ADHSR\"\n@dc off\nin audio In\nin gate Gate\nout audio Out\nvar level, start, progress, stage, g, lastTime;\n@sample\n"
           "if (time < lastTime) g = 0;\nlastTime = time;\ngt = Gate > 0;\n"
           "if (gt && g == 0) { stage = 1; start = level; progress = 0; }\n"
           "if (gt == 0 && g != 0 && stage != 0 && stage != 3) { stage = 5; start = level; progress = 0; }\n"
           "g = gt;\nsus = clamp(" + k (2) + ", 0, 1);\nspm = srate * 0.001;\n"
           "if (stage == 1) { progress = min(1, progress + 1 / max(1, " + k (0) + " * spm)); t = progress; level = start + (1 - start) * ("
           + (v[5] != 0 ? std::string ("t * (2 - t)") : std::string ("t")) + "); if (t >= 1) { stage = 2; start = level; progress = 0; } }\n"
           "else if (stage == 2) { progress = min(1, progress + 1 / max(1, " + k (1) + " * spm)); r = 1 - progress; level = sus + (start - sus) * r * r * r;"
           " if (progress >= 1) { stage = " + (v[4] > 0 ? "3" : "4") + "; start = level; progress = 0; } }\n"
           "else if (stage == 3) { progress = min(1, progress + 1 / max(1, " + k (4) + " * spm)); if (progress >= 1) { stage = gt ? 4 : 5; start = level; progress = 0; } }\n"
           "else if (stage == 4) { level = sus; }\n"
           "else if (stage == 5) { progress = min(1, progress + 1 / max(1, " + k (3) + " * spm)); r = 1 - progress; level = start * r * r * r;"
           " if (r <= 0) { stage = 0; start = level; progress = 0; } }\n"
           "else { level = 0; }\n"
           "Out = In * level * mix(1, vel, " + k (6) + ");\n";
}
inline Export compileScript (const Architecture& a, const Patch& patch, const std::vector<int>& nodeIds, const std::vector<Control>& controls,
                             const std::string& title, int feedbackDelay)
{
    Export ex;
    const int n = (int) a.nodes.size();
    if (a.oversample > 1 || ! a.regions.empty()) { ex.why = "oversampled parts run at another rate than a Script module"; return ex; }
    // dependency order on audio / modulation edges; Feedback outputs are previous values (they break cycles)
    std::vector<std::vector<int>> deps ((size_t) n);
    for (const auto& e : a.edges) if (a.nodes[(size_t) e.from].role != Role::feedback) deps[(size_t) e.to].push_back (e.from);
    std::vector<int> order, state ((size_t) n, 0);
    std::function<bool (int)> visit = [&] (int v) -> bool
    {
        if (state[(size_t) v] == 1) return false;
        if (state[(size_t) v] == 2) return true;
        state[(size_t) v] = 1;
        for (int d : deps[(size_t) v]) if (! visit (d)) return false;
        state[(size_t) v] = 2; order.push_back (v); return true;
    };
    for (int v = 0; v < n; ++v) if (! visit (v)) { ex.why = "the graph has a feedback cycle without a Feedback module (the engine's implicit delay is not compiled)"; return ex; }
    std::string decls, init, block, sample;
    std::string header = "@name \"" + title + "\"\n@dc off\nin pitch Pitch\nin gate Gate\nin audio FM\nout audio Out\n";
    std::map<std::pair<int, int>, std::string> knobName;                 // (node, param) -> exposed knob
    for (const auto& c : controls)
    {
        std::string nm; for (char ch : c.name) if (std::isalnum ((unsigned char) ch)) nm += ch;
        knobName[{ c.node, c.param }] = nm;
    }
    const auto inputExpr = [&] (int node, int port) -> std::string
    {
        std::string s;
        for (const auto& e : a.edges)
        {
            if (e.to != node || e.toPort != port) continue;
            const auto& src = a.nodes[(size_t) e.from];
            std::string outName;
            if (src.role == Role::feedback) outName = "n" + std::to_string (e.from) + "_Out";
            else
            {
                const auto* sn = patch.find (nodeIds[(size_t) e.from]);
                if (! sn || e.fromPort >= (int) sn->node->spec.outs.size()) return "#";
                const auto parsed = parseScript (src.type == "script" ? src.script : ScriptNode::templateFor (*sn->node));
                if (e.fromPort >= (int) parsed.outs.size()) return "#";
                outName = "n" + std::to_string (e.from) + "_" + parsed.outs[(size_t) e.fromPort].second;
            }
            s += (s.empty() ? "" : " + ") + (std::abs (e.amount - 1.0f) > 1e-7f ? num (e.amount) + " * " : std::string()) + outName;
        }
        // the voice's host input (FM) where the published patch wires audio_in
        for (const auto& c : patch.cables)
            if (c.dstNode == nodeIds[(size_t) node] && c.dstPort == port)
                if (const auto* sn = patch.find (c.srcNode)) if (sn->type == "audio_in") s += (s.empty() ? "" : " + ") + std::string ("FM");
        return s;
    };
    for (int v : order)
    {
        const auto& node = a.nodes[(size_t) v];
        const std::string pre = "n" + std::to_string (v) + "_";
        if (node.role == Role::feedback)
        {
            // the engine's Feedback: what arrived one internal block earlier, times Gain (extra delay must be 0)
            float gain = 1.0f, extra = 0.0f;
            for (auto& [k, val] : node.params) { if (k == 1) gain = val; if (k == 0) extra = val; }
            if (extra > 0.01f) { ex.why = "a Feedback module with extra delay is not compiled"; return ex; }
            decls += "buf " + pre + "d[" + std::to_string (std::max (1, feedbackDelay)) + "]\nvar " + pre + "w, " + pre + "Out;\n";
            const auto in = inputExpr (v, 0);
            if (in.find ('#') != std::string::npos) { ex.why = "an unsupported cable into a Feedback module"; return ex; }
            sample += pre + "Out = " + pre + "d[" + pre + "w] * " + num (gain) + ";\n" + pre + "d[" + pre + "w] = " + (in.empty() ? "0" : in) + ";\n"
                    + pre + "w = (" + pre + "w + 1) % " + std::to_string (std::max (1, feedbackDelay)) + ";\n";
            continue;
        }
        const auto* pn = patch.find (nodeIds[(size_t) v]);
        if (! pn) { ex.why = "internal: node missing"; return ex; }
        const auto code = node.type == "script" ? node.script : ScriptNode::templateFor (*pn->node);
        if (node.type != "script" && (code.find ("@sample") == std::string::npos || code.find ("naive") != std::string::npos || code.find ("TODO:") != std::string::npos))
        { ex.why = "the " + pn->node->spec.name + " module has no faithful Script form yet"; return ex; }
        const auto ps = parseScript (code);
        if (! ps.ok) { ex.why = "the " + (node.type == "script" ? std::string ("Script source") : pn->node->spec.name) + " uses a section that is not composable"; return ex; }
        // everything the node's code names, except built-ins, is local to the node
        auto local = identifiersOf (ps.init + ps.block + ps.sample);
        for (const auto& d : ps.decls) for (const auto& id : identifiersOf (d)) local.insert (id);
        for (const auto& [k, nm] : ps.ins) local.insert (nm);
        for (const auto& [k, nm] : ps.outs) local.insert (nm);
        for (const auto& nm : ps.params) local.insert (nm);
        for (auto it = local.begin(); it != local.end();) it = isBuiltinIdent (*it) ? local.erase (it) : std::next (it);
        for (const auto& d : ps.decls) decls += prefixed (d, pre, local) + "\n";
        std::string vars;
        for (const auto& [k, nm] : ps.ins) vars += (vars.empty() ? "" : ", ") + pre + nm;
        for (const auto& [k, nm] : ps.outs) vars += (vars.empty() ? "" : ", ") + pre + nm;
        for (const auto& nm : ps.params) vars += (vars.empty() ? "" : ", ") + pre + nm;
        if (! vars.empty()) decls += "var " + vars + ";\n";
        // knobs: published values, exposed controls, and modulation through autoMod ports (clamped like the engine)
        std::string knobs;
        const auto& spec = pn->node->spec;
        for (int pi = 0; pi < (int) spec.params.size() && pi < (int) ps.params.size(); ++pi)
        {
            const auto& prm = spec.params[(size_t) pi];
            std::string value = num (pn->node->p (pi));
            if (auto it = knobName.find ({ v, pi }); it != knobName.end())
            {
                header += "param " + it->second + " " + num (prm.minV) + " " + num (prm.maxV) + " " + num (pn->node->p (pi)) + "\n";
                value = it->second;
            }
            std::string mod;
            for (int port = 0; port < (int) spec.ins.size(); ++port)
                if (spec.ins[(size_t) port].autoMod && spec.ins[(size_t) port].param == pi)
                {
                    const auto e = inputExpr (v, port);
                    if (e.find ('#') != std::string::npos) { ex.why = "an unsupported modulation cable"; return ex; }
                    if (! e.empty()) mod += " + " + e;
                }
            knobs += pre + ps.params[(size_t) pi] + " = " + (mod.empty() ? value : "clamp(" + value + mod + ", " + num (prm.minV) + ", " + num (prm.maxV) + ")") + ";\n";
        }
        // inputs: sums of the cables; note pitch / gate where unconnected
        std::string inputs;
        for (int port = 0; port < (int) ps.ins.size(); ++port)
        {
            if (port < (int) spec.ins.size() && spec.ins[(size_t) port].autoMod) { inputs += pre + ps.ins[(size_t) port].second + " = 0;\n"; continue; }
            auto e = inputExpr (v, port);
            if (e.find ('#') != std::string::npos) { ex.why = "an unsupported cable"; return ex; }
            const auto& kind = ps.ins[(size_t) port].first;
            const auto def = port < (int) spec.ins.size() ? spec.ins[(size_t) port].def : DefSrc::Constant;
            if (e.empty()) e = def == DefSrc::NotePitch || kind == "pitch" ? "Pitch" : def == DefSrc::NoteGate || kind == "gate" ? "Gate" : "0";
            else if (port < (int) spec.ins.size() && spec.ins[(size_t) port].param >= 0 && spec.ins[(size_t) port].mode == InMode::Add && spec.ins[(size_t) port].def == DefSrc::Constant
                     && ps.ins[(size_t) port].second.find ("Mod") == std::string::npos)
                e = num (pn->node->p (spec.ins[(size_t) port].param)) + " + " + e;               // a linked input carries knob + cables
            inputs += pre + ps.ins[(size_t) port].second + " = " + e + ";\n";
        }
        init += prefixed (ps.init, pre, local);
        if (! ps.block.empty()) block += knobs + prefixed (ps.block, pre, local);
        sample += knobs + inputs + prefixed (ps.sample, pre, local);
    }
    // the voice envelope + output
    const PatchNode* adsrNode = nullptr;
    for (const auto& pn : patch.nodes) if (pn.type == "adsr") adsrNode = &pn;
    if (a.envelope == Envelope::adhsr && adsrNode == nullptr) { ex.why = "internal: envelope missing"; return ex; }
    if (a.envelope == Envelope::none)
    {
        const auto* on = patch.find (nodeIds[(size_t) a.output]);
        const auto outParsed = parseScript (a.nodes[(size_t) a.output].type == "script" ? a.nodes[(size_t) a.output].script : ScriptNode::templateFor (*on->node));
        const int op = audioOut (a.nodes[(size_t) a.output]);
        if (op < 0 || op >= (int) outParsed.outs.size()) { ex.why = "internal: output port"; return ex; }
        sample += "Out = n" + std::to_string (a.output) + "_" + outParsed.outs[(size_t) op].second + ";\n";
    }
    else
    {
        const auto code = a.envelope == Envelope::adhsr ? adhsrScript (*adsrNode->node) : voiceEnvelope();
        const auto ps = parseScript (code);
        auto local = identifiersOf (ps.init + ps.block + ps.sample);
        for (const auto& d : ps.decls) for (const auto& id : identifiersOf (d)) local.insert (id);
        for (const auto& [k, nm] : ps.ins) local.insert (nm);
        for (const auto& [k, nm] : ps.outs) local.insert (nm);
        for (const auto& nm : ps.params) local.insert (nm);
        for (auto it = local.begin(); it != local.end();) it = isBuiltinIdent (*it) ? local.erase (it) : std::next (it);
        const std::string pre = "env_";
        for (const auto& d : ps.decls) decls += prefixed (d, pre, local) + "\n";
        std::string vars;
        for (const auto& [k, nm] : ps.ins) vars += (vars.empty() ? "" : ", ") + pre + nm;
        for (const auto& [k, nm] : ps.outs) vars += (vars.empty() ? "" : ", ") + pre + nm;
        decls += "var " + vars + ";\n";
        std::string knobs;
        (void) knobs;
        std::string inputs;
        const int outNode = a.output;
        const auto* on = patch.find (nodeIds[(size_t) outNode]);
        const auto outParsed = parseScript (a.nodes[(size_t) outNode].type == "script" ? a.nodes[(size_t) outNode].script : ScriptNode::templateFor (*on->node));
        const int op = audioOut (a.nodes[(size_t) outNode]);
        if (op < 0 || op >= (int) outParsed.outs.size()) { ex.why = "internal: output port"; return ex; }
        for (int port = 0; port < (int) ps.ins.size(); ++port)
        {
            const auto& nm = ps.ins[(size_t) port].second;
            std::string e = nm == "In" ? "n" + std::to_string (outNode) + "_" + outParsed.outs[(size_t) op].second : nm == "Gate" ? "Gate" : "0";
            inputs += pre + nm + " = " + e + ";\n";
        }
        init += prefixed (ps.init, pre, local);
        if (! ps.block.empty()) block += knobs + prefixed (ps.block, pre, local);
        std::string outName = "Out";
        for (const auto& [k, nm] : ps.outs) if (nm == "Out" || nm == "OutOut") outName = nm;
        sample += knobs + inputs + prefixed (ps.sample, pre, local) + "Out = " + pre + outName + ";\n";
    }
    const auto blank = [] (const std::string& t) { return t.find_first_not_of (" \t\n") == std::string::npos; };
    ex.script = header + decls + (blank (init) ? "" : "@init\n" + init) + (blank (block) ? "" : "@block\n" + block) + "@sample\n" + sample;
    const auto prog = script::compile (ex.script);
    if (! prog->ok()) { ex.why = "the composed Script does not compile: " + (prog->diags.empty() ? std::string ("?") : prog->diags[0].message); ex.script.clear(); return ex; }
    ex.ok = true;
    return ex;
}
// the composed Script and the live graph must sound the same: two notes, FM, release
inline bool exportMatches (const bench::Factory& graph, const std::string& script, float rate, double* error = nullptr)
{
    const auto scriptF = [script] () -> std::unique_ptr<Node>
    {
        auto n = Registry::get().create ("script");
        if (auto* s = dynamic_cast<ScriptNode*> (n.get())) { if (! s->applySource (script)->ok()) return nullptr; }
        return n;
    };
    double worst = 0, energy = 0;
    for (const float note : { 48.0f, 69.0f })
    {
        auto a = graph(), b = scriptF();
        if (! a || ! b) return false;
        bench::detail::Rig ra (std::move (a), rate), rb (std::move (b), rate);
        ra.noteOn (note); rb.noteOn (note);
        const auto fm = [rate] (int64_t t) { return float (0.1 * std::sin (6.283185307179586 * 123.0 * double (t) / rate)); };
        ra.render ((int) (rate * 0.4f), fm); rb.render ((int) (rate * 0.4f), fm);
        for (size_t i = 0; i < ra.L.size(); ++i) { worst = std::max (worst, (double) std::abs (ra.L[i] - rb.L[i])); energy = std::max (energy, (double) std::abs (ra.L[i])); }
    }
    if (error) *error = worst;
    return energy > 1e-4 && worst <= 1.0e-3 * std::max (1.0, energy * 10.0);
}
// C++ Code module from the verified Script: its register program (identical formulas, script::generateCpp) inside the
// standard SG_ module frame. Exact by construction; unreadable but editable and native.
inline std::string toCpp (const std::string& scriptSource, const std::string& title, std::string& why)
{
    const auto prog = script::compile (scriptSource);
    if (! prog->ok() || ! prog->fastSample.ok) { why = "the composed Script has no register program"; return {}; }
    if (prog->initCode.size() > 1 || prog->blockCode.size() > 1) { why = "@init / @block sections are not translated to C++ yet"; return {}; }
    const auto& f = prog->fastSample;
    size_t bufTotal = 0; for (const auto& b : prog->bufs) bufTotal += (size_t) std::max (1, b.size);
    if (bufTotal > 262144) { why = "the delay buffers exceed the per-voice memory a C++ Code module may hold"; return {}; }
    for (const auto& in : f.code) if (in.op == script::R_CALL && (in.x < 0 || in.x >= 43)) { why = "a Script function without a native body is used"; return {}; }
    if (! f.pre.empty() || ! f.preInit.empty()) { why = "optimised per-block code is not translated to C++ yet"; return {}; }
    auto body = script::generateCpp (f);
    // keep only the generated sample function and its helpers; it becomes a static function of this module
    const auto abi = body.find ("SGX int sg_abi");
    if (abi != std::string::npos) body.erase (abi, body.find ('\n', abi) - abi + 1);
    for (const std::string defLine : { "#if defined(_WIN32)", "#define SGX", "#else", "#endif" })
        for (size_t at; (at = body.find (defLine)) != std::string::npos;) body.erase (at, body.find ('\n', at) - at + 1);
    for (size_t at; (at = body.find ("SGX int sg_sample")) != std::string::npos;) body.replace (at, 17, "static int sgGraphSample");
    std::string c = "SG_NAME (\"" + title + "\")\nSG_DC_OFF\n";
    c += "// Generated by DSP Lab from the verified Script of this oscillator (identical register program).\n";
    c += "SG_INPUT (pitch, Pitch)\nSG_INPUT (gate, Gate)\nSG_INPUT (audio, FM)\nSG_OUTPUT (audio, Out)\n";
    for (const auto& p : prog->params) c += "SG_PARAM (" + p.name + ", " + num (p.minV) + ", " + num (p.maxV) + ", " + num (p.defV) + ")\n";
    for (const auto& p : prog->params) c += "SG_UI (knob, " + p.name + ")\n";
    c += "SG_UI (scope, Out)\nSG_UI (spectrum, Out)\n";
    c += body + "\n";
    c += "static double sgNoFn (int, const double*, uint32_t*) { return 0.0; }\n";
    c += "struct Voice { double R[" + std::to_string (f.nRegs) + "] {}; uint32_t rng = 22222; bool ready = false;";
    std::string bufPtrs, bufLens;
    for (size_t k = 0; k < prog->bufs.size(); ++k)
    {
        const int sz = std::max (1, prog->bufs[k].size);
        c += " float b" + std::to_string (k) + "[" + std::to_string (sz) + "] {};";
        bufPtrs += (k ? ", " : "") + std::string ("v.b") + std::to_string (k);
        bufLens += (k ? ", " : "") + std::to_string (sz);
    }
    c += " };\n";
    c += "void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n) {\n";
    c += "if (! v.ready) { v.ready = true;\n";
    for (size_t k = 0; k < prog->vars.size(); ++k) c += "v.R[" + std::to_string (f.varBase + (int) k) + "] = " + num (k < prog->varInit.size() ? prog->varInit[k] : 0.0) + ";\n";
    c += "}\n";
    for (size_t k = 0; k < f.consts.size(); ++k) c += "v.R[" + std::to_string (k) + "] = " + num (f.consts[k]) + ";\n";
    for (size_t k = 0; k < prog->params.size(); ++k) c += "v.R[" + std::to_string (f.parBase + (int) k) + "] = p." + prog->params[k].name + ";\n";
    c += "v.R[" + std::to_string (f.biBase + 0) + "] = ctx.sampleRate; v.R[" + std::to_string (f.biBase + 1) + "] = 3.141592653589793; v.R[" + std::to_string (f.biBase + 2) + "] = 6.283185307179586;\n";
    c += "v.R[" + std::to_string (f.biBase + 5) + "] = ctx.note; v.R[" + std::to_string (f.biBase + 6) + "] = ctx.freq; v.R[" + std::to_string (f.biBase + 7) + "] = ctx.gate; v.R[" + std::to_string (f.biBase + 8) + "] = ctx.velocity;\n";
    c += "v.R[" + std::to_string (f.biBase + 17) + "] = ctx.sampleRate * 0.5; v.R[" + std::to_string (f.biBase + 18) + "] = 2.718281828459045; v.R[" + std::to_string (f.biBase + 19) + "] = n;\n";
    if (prog->bufs.empty()) c += "NativeCtx nc { nullptr, nullptr, &v.rng, &sgNoFn };\n";
    else c += "float* bufs[] { " + bufPtrs + " }; static const int lens[] { " + bufLens + " };\nNativeCtx nc { bufs, lens, &v.rng, &sgNoFn };\n";
    c += "for (int i = 0; i < n; ++i) {\n";
    c += "v.R[" + std::to_string (f.inBase + 0) + "] = in.Pitch[i]; v.R[" + std::to_string (f.inBase + 1) + "] = in.Gate[i]; v.R[" + std::to_string (f.inBase + 2) + "] = in.FM[i];\n";
    c += "v.R[" + std::to_string (f.biBase + 15) + "] = double (ctx.sampleTime + i) / ctx.sampleRate;\n";
    c += "sgGraphSample (v.R, &nc);\n";
    c += "const double y = v.R[" + std::to_string (f.outBase) + "];\nout.Out[i] = std::isfinite (y) ? (float) std::clamp (y, -64.0, 64.0) : 0.0f;\n}\n}\n";
    if (! cpp::parse (c).ok()) { why = "the generated C++ did not pass the module parser"; return {}; }
    return c;
}

//------------------------------------------------------------------------------ hybrid CPU / Vulkan partition (what really runs where)
// Voice processing: every registry module is native C++ without a GPU kernel and stays on the CPU, Script equation
// nodes run inside the voice on the CPU. Research work around the voice is partitioned: candidate renders run in
// parallel CPU lanes; spectral analysis of the renders runs through hybrid::Spectra (Vulkan FFT kernel when selected,
// verified against the CPU reference and used while it is cheaper). The counters below are what actually ran.
struct Capability { int nodes = 0, cpuNodes = 0, gpuEligible = 0; size_t gpuTransforms = 0, cpuTransforms = 0; std::string summary; };
inline Capability capability (const Architecture& a, const hybrid::Spectra* spectra = nullptr)
{
    Capability c; c.nodes = (int) a.nodes.size();
    for (const auto& n : a.nodes) { if (n.type == "script") ++c.gpuEligible; else ++c.cpuNodes; }
    c.summary = "voice: " + std::to_string (c.cpuNodes) + " module node" + (c.cpuNodes == 1 ? "" : "s") + " on CPU (native modules have no GPU kernel)";
    if (c.gpuEligible) c.summary += ", " + std::to_string (c.gpuEligible) + " Script equation node" + (c.gpuEligible == 1 ? "" : "s") + " on CPU inside the voice";
    if (a.oversample > 1) c.summary += ", whole graph at " + std::to_string (a.oversample) + "x on CPU";
    if (! a.regions.empty()) c.summary += ", " + std::to_string (a.regions.size()) + " oversampled region" + (a.regions.size() == 1 ? "" : "s") + " on CPU";
    c.summary += "; research: candidate renders in parallel CPU lanes";
    if (spectra) { c.gpuTransforms = spectra->gpuTransforms; c.cpuTransforms = spectra->cpuTransforms; c.summary += ", analysis " + spectra->report(); }
    return c;
}

//------------------------------------------------------------------------------ structural distillation: reusable motifs
// Connections that recur across accepted discoveries (module type -> module type at a port) are distilled into motifs;
// a mutation re-uses them in new graphs, so useful primitives found in one architecture spread to others.
inline std::vector<Motif> distill (const std::vector<Architecture>& elites, int minCount = 2, size_t keep = 16)
{
    std::map<std::tuple<std::string, int, std::string, int, int>, int> count;
    for (const auto& a : elites)
    {
        std::set<std::tuple<std::string, int, std::string, int, int>> seen;
        for (const auto& e : a.edges)
        {
            const auto& f = a.nodes[(size_t) e.from]; const auto& t = a.nodes[(size_t) e.to];
            if (f.type == "script" || t.type == "script") continue;
            seen.insert ({ f.type, (int) f.role, t.type, (int) t.role, e.toPort });
        }
        for (const auto& k : seen) ++count[k];
    }
    std::vector<Motif> out;
    for (const auto& [k, n] : count)
        if (n >= minCount) out.push_back ({ std::get<0> (k), (Role) std::get<1> (k), std::get<2> (k), (Role) std::get<3> (k), std::get<4> (k), n });
    std::sort (out.begin(), out.end(), [] (const Motif& x, const Motif& y) { return x.count > y.count; });
    if (out.size() > keep) out.resize (keep);
    return out;
}
inline void addMotif (Architecture& a, const Ecosystem& e, std::mt19937& rng)
{
    if (e.motifs.empty()) return;
    const auto& m = e.motifs[rng() % e.motifs.size()];
    if (m.fromRole == Role::modulator)
    {
        // a learnt modulation: modulator type m.from into a node of type m.to at port m.toPort
        for (int t = 0; t < (int) a.nodes.size(); ++t)
            if (a.nodes[(size_t) t].type == m.to)
            {
                GNode g; g.type = m.from; g.role = Role::modulator; g.params = randomSettings (g.type, rng, 50, true);
                const auto* gs = specOf (g); const int mo = gs ? firstOut (*gs, SigType::Mod) : -1;
                if (mo < 0) return;
                a.nodes.push_back (g);
                a.edges.push_back ({ (int) a.nodes.size() - 1, mo, t, m.toPort, 0.25f * knobScale (a.nodes[(size_t) t], m.toPort) });
                return;
            }
        return;
    }
    if (m.toRole == Role::processor || m.toRole == Role::gate)
        for (int f = 0; f < (int) a.nodes.size(); ++f)
            if (a.nodes[(size_t) f].type == m.from)
            {
                const int p = addProcessor (a, e, rng, m.to);
                if (p < 0) return;
                const int port = audioOut (a.nodes[(size_t) f]);
                for (auto& ed : a.edges) if (ed.from == f && ed.fromPort == port && ed.to != p && (a.nodes[(size_t) ed.to].role == Role::processor || a.nodes[(size_t) ed.to].role == Role::gate) && ed.toPort == a.nodes[(size_t) ed.to].inPort) { ed.from = p; ed.fromPort = a.nodes[(size_t) p].outPort; }
                a.edges.push_back ({ f, port, p, a.nodes[(size_t) p].inPort, 1.0f });
                if (a.output == f) a.output = p;
                return;
            }
}

//------------------------------------------------------------------------------ native C++ composition (no Script dependency)
// The generated C++ Code module embeds the exact graph (architecture or patch) and runs the REGISTERED modules
// themselves through the Open Grid host services (ctx.host, C ABI): same algorithms, per-voice state, modulation,
// Feedback timing, oversampling (whole graph and regions), latency and parameter mappings. It depends on the Open Grid
// host (plug-in, standalone or exported plug-in) and is therefore exact rather than self-contained.
struct NativeControl { std::string name; float minV = 0, maxV = 1, defV = 0; int node = -1, param = -1; };
inline std::string helpText (const std::string& doc)
{
    // the first sentences of the English documentation, safe inside a C++ string literal
    std::string h = doc.substr (0, doc.find ("\n//"));
    if (h.size() > 600) h = h.substr (0, h.rfind (' ', 600)) + "...";
    for (auto& ch : h) if (ch == '"' || ch == '\\') ch = '\''; else if (ch == '\n' || ch == '\r') ch = ' ';
    return h;
}
inline std::string nativeModule (const std::string& title, const std::string& description, const std::vector<NativeControl>& controls,
                                 bool voice, bool hasInput, std::string& why, bool mono = true, const std::string& help = {})
{
    if (description.find (")SGG\"") != std::string::npos) { why = "the graph description cannot be embedded as a raw string"; return {}; }
    std::string embedded = description;
    if (! controls.empty() && description.rfind ("OGARCH ", 0) == 0)
    {
        embedded += "\nCONTROLS " + std::to_string (controls.size());
        for (const auto& k : controls) embedded += " " + std::to_string (k.node) + " " + std::to_string (k.param);
    }
    std::string c = "SG_NAME (\"" + title + "\")\nSG_DC_OFF\n";
    if (! help.empty()) c += "SG_HELP (\"" + helpText (help) + "\")\n";
    c += "// Generated by DSP Lab: a native composition of the discovered graph. The graph's own registered Open Grid modules\n"
         "// run inside this module through the Open Grid host (ctx.host), so behavior, state, modulation, oversampling and\n"
         "// latency are those of the discovery. Requires Open Grid (plug-in, standalone or an exported plug-in).\n"
         "// Controls: every knob has a mod input (-1..1 = the knob's full range) that reaches the module knob inside the graph\n"
         "// sample by sample (held per sample inside oversampled parts); knob movements are applied per block.\n";
    // the graph runs in stereo as one unit: SG_STEREO gives this module both channels in one call
    const bool stereo = ! (voice && mono);
    c += stereo ? "SG_STEREO\n" : "SG_MONO\n";
    if (hasInput) c += std::string ("SG_INPUT (audio, ") + (voice ? "FM" : "In") + ")\n";
    c += "SG_OUTPUT (audio, Out)\n";
    std::vector<std::string> names;
    for (const auto& k : controls)
    {
        std::string nm; for (char ch : k.name) if (std::isalnum ((unsigned char) ch)) nm += ch;
        if (nm.empty() || std::isdigit ((unsigned char) nm[0])) nm = "P" + nm;
        while (std::find (names.begin(), names.end(), nm) != names.end()) nm += "x";
        names.push_back (nm);
        c += "SG_PARAM (" + nm + ", " + num (k.minV) + ", " + num (k.maxV) + ", " + num (std::clamp (k.defV, k.minV, k.maxV)) + ")\n";
        c += "SG_INPUT (mod, " + nm + "Mod)\n";
    }
    // generated vector panel: knobs, XY for the two strongest dimensions, snapshots, spectrum and scope of the output
    for (const auto& nm : names) c += "SG_UI (knob, " + nm + ")\n";
    if (names.size() >= 2) c += "SG_UI (xy, " + names[0] + ", " + names[1] + ")\n";
    if (! names.empty()) c += "SG_UI (snapshot)\n";
    c += "SG_UI (spectrum, Out)\nSG_UI (scope, Out)\n";
    c += "static const char* const kGraph = R\"SGG(" + embedded + ")SGG\";\n";
    const size_t nc = std::max<size_t> (1, controls.size());
    std::string nodes, params;
    for (size_t k = 0; k < controls.size(); ++k) { nodes += (k ? ", " : "") + std::to_string (controls[k].node); params += (k ? ", " : "") + std::to_string (controls[k].param); }
    if (controls.empty()) { nodes = "-1"; params = "-1"; }
    std::string mins, maxs;
    for (size_t k = 0; k < controls.size(); ++k) { mins += (k ? ", " : "") + num (controls[k].minV); maxs += (k ? ", " : "") + num (controls[k].maxV); }
    if (controls.empty()) { mins = "0"; maxs = "1"; }
    c += "static const int kNode[] = { " + nodes + " }, kParam[] = { " + params + " };\n";
    c += "static const float kMin[] = { " + mins + " }, kMax[] = { " + maxs + " };\n";
    c += "struct Voice\n{\n    void* g = nullptr; const sg_cpp_host* host = nullptr; float last[" + std::to_string (nc) + "] {}; bool primed = false, on = false;\n"
         "    ~Voice() { if (g != nullptr && host != nullptr) host->graphDestroy (g); }\n};\n";
    c += "static bool sgEnsure (Voice& v, const Context& ctx)\n{\n    if (v.g != nullptr) return true;\n"
         "    if (ctx.host == nullptr || ctx.host->version < 1) return false;\n"
         "    v.host = ctx.host; v.g = v.host->graphCreate (kGraph, ctx.sampleRate); v.primed = false;\n    return v.g != nullptr;\n}\n";
    c += "void noteOnKeep (Voice& v, const Context& ctx)\n{\n    if (! sgEnsure (v, ctx)) return;\n    v.host->graphNote (v.g, ctx.note, ctx.velocity, 1);\n    v.on = true;\n}\n";
    c += "void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)\n{\n";
    c += std::string ("    if (! sgEnsure (v, ctx)) { std::fill (out.Out, out.Out + n, 0.0f); ") + (stereo ? "std::fill (out.Out_R, out.Out_R + n, 0.0f); " : "") + "return; }\n";
    if (voice) c += "    if (ctx.gate <= 0.0f && v.on) { v.host->graphNote (v.g, ctx.note, 0.0f, 0); v.on = false; }\n";
    if (! controls.empty())
    {
        c += "    const float values[] = { ";
        for (size_t k = 0; k < names.size(); ++k) c += std::string (k ? ", " : "") + "p." + names[k];
        c += " };\n    for (int k = 0; k < " + std::to_string (controls.size()) + "; ++k)\n"
             "        if (! v.primed || values[k] != v.last[k]) { v.last[k] = values[k]; v.host->graphSetParam (v.g, kNode[k], kParam[k], values[k]); }\n"
             "    v.primed = true;\n";
        c += "    const float* mods[] = { ";
        for (size_t k = 0; k < names.size(); ++k) c += std::string (k ? ", " : "") + "in." + names[k] + "Mod";
        c += " };\n";
    }
    else c += "    const float* const* mods = nullptr;\n";
    const std::string nMods = std::to_string (controls.size());
    const std::string inName = voice ? "in.FM" : "in.In";
    const std::string ins = ! stereo ? std::string ("    const float* ins[1] = { ") + (hasInput ? inName : std::string ("nullptr")) + " };\n    float* outs[1] = { out.Out };\n"
                                     : std::string ("    const float* ins[2] = { ") + (hasInput ? inName + ", " + inName + "_R" : std::string ("nullptr, nullptr")) + " };\n    float* outs[2] = { out.Out, out.Out_R };\n";
    const std::string nIn = hasInput ? (stereo ? "2" : "1") : "0", nOut = stereo ? "2" : "1", chan = stereo ? "-1" : "0";
    c += ins;
    c += "    if (v.host->version >= 2) v.host->graphProcessModulated (v.g, ins, " + nIn + ", outs, " + nOut + ", n, " + chan + ", mods, " + nMods + ");\n"
         "    else v.host->graphProcess (v.g, ins, " + nIn + ", outs, " + nOut + ", n, " + chan + ");\n}\n";
    if (! cpp::parse (c).ok()) { why = "the generated C++ did not pass the module parser"; return {}; }
    return c;
}
inline std::string nativeModule (const Architecture& a, const std::string& title, const std::vector<Control>& controls, std::string& why, const std::string& help = {})
{
    std::vector<NativeControl> nc;
    for (const auto& k : controls)
    {
        auto n = Registry::get().create (a.nodes[(size_t) k.node].type);
        if (! n || k.param >= n->numParams()) continue;
        const auto& ps = n->spec.params[(size_t) k.param];
        float def = ps.defV; for (const auto& [i, v] : a.nodes[(size_t) k.node].params) if (i == k.param) def = v;
        nc.push_back ({ k.name, ps.minV, ps.maxV, def, k.node, k.param });
    }
    return nativeModule (title, "OGARCH " + encode (a), nc, a.domain == 0, true, why, false, help);
}

//------------------------------------------------------------------------------ the host side of the native composition
namespace host
{
// REAL-TIME SAFETY: graphs are built, compiled and prepared only on the message thread (prepare(), called when a
// C++ Code module that embeds a graph is prepared or gets more voices). The audio thread only acquires a prepared
// instance from a published pool (lock-free scan + compare-exchange), resets it without allocating, runs it and
// releases it. Replaced pools are retired and destroyed later on the message thread (collect()) once unused and
// after a grace period. Memory is predictable: count instances per pool, buffers sized when prepared.
using PatchLoader = bool (*) (const std::string& xml, Patch& out);
inline PatchLoader& patchLoader() { static PatchLoader loader = nullptr; return loader; }        // set by the plug-in (PatchIO)
struct Pool;
struct Handle
{
    std::unique_ptr<graphruntime::GraphVoice> voice;
    std::vector<int> nodeIds, regionOf, regionIds, regionLocal;
    struct ControlInput { int node = -1; float scale = 1.0f; };       // architecture index of the graph_control node
    std::vector<ControlInput> controls;
    bool architecture = false;
    float rate = 48000.0f;
    VoiceInfo vi;
    std::vector<float> in[2], out[2];
    Pool* pool = nullptr;
    int index = -1;
};
struct Pool
{
    uint64_t key = 0;
    std::vector<std::unique_ptr<Handle>> handles;
    std::unique_ptr<std::atomic<bool>[]> busy;
    std::atomic<int> users { 0 };
    std::atomic<bool> retired { false };
    std::chrono::steady_clock::time_point retiredAt {};
};
constexpr int kSlots = 256, kBlock = 4096;
struct PoolRegistry
{
    std::array<std::atomic<Pool*>, kSlots> slots {};
    std::mutex lock;                                   // message thread only (prepare / collect)
    std::vector<std::unique_ptr<Pool>> owned;
};
inline PoolRegistry& registry() { static PoolRegistry r; return r; }
inline uint64_t fnv (const char* s) noexcept { uint64_t h = 1469598103934665603ull; for (; *s; ++s) { h ^= (unsigned char) *s; h *= 1099511628211ull; } return h; }
inline uint64_t keyOf (const char* description, double rate) noexcept { return fnv (description) ^ (std::bit_cast<uint64_t> (rate) * 0x9E3779B97F4A7C15ull); }
// message thread: one fully prepared instance (patch built, engine compiled, buffers allocated)
inline std::unique_ptr<Handle> build (const std::string& d, double rate)
{
    auto h = std::make_unique<Handle>();
    h->rate = (float) rate;
    Patch patch; int factor = 1;
    if (d.rfind ("OGARCH ", 0) == 0)
    {
        // "OGARCH <M3>[\nCONTROLS n node param ...]": controls get graph_control nodes on their knobs' mod inputs
        const auto cut = d.find ("\nCONTROLS ");
        auto a = decode (d.substr (7, cut == std::string::npos ? std::string::npos : cut - 7));
        if (! a) return nullptr;
        if (cut != std::string::npos)
        {
            std::istringstream in (d.substr (cut + 10));
            size_t count = 0; in >> count;
            for (size_t k = 0; k < count && k < 64; ++k)
            {
                int node = -1, param = -1; in >> node >> param;
                Handle::ControlInput ci;
                const auto* s = node >= 0 && node < (int) a->nodes.size() ? specOf (a->nodes[(size_t) node]) : nullptr;
                int port = -1;
                if (s) for (int p = 0; p < (int) s->ins.size(); ++p) if (s->ins[(size_t) p].param == param && (port < 0 || s->ins[(size_t) p].autoMod)) port = p;
                if (s && port >= 0 && param < (int) s->params.size())
                {
                    GNode c; c.type = "graph_control"; c.role = Role::modulator;
                    a->nodes.push_back (c);
                    ci.node = (int) a->nodes.size() - 1;
                    ci.scale = s->params[(size_t) param].maxV - s->params[(size_t) param].minV;
                    a->edges.push_back ({ ci.node, 0, node, port, 1.0f });
                    for (auto& r : a->regions) if (std::find (r.nodes.begin(), r.nodes.end(), node) != r.nodes.end()) r.nodes.push_back (ci.node);
                }
                h->controls.push_back (ci);                    // keeps the module's control order (a control without a port stays static)
            }
        }
        auto b = modules::build (*a, (float) rate, 1);
        if (! b.ok) return nullptr;
        h->architecture = true;
        h->nodeIds = b.nodeIds; h->regionOf = b.regionOf; h->regionIds = b.regionIds;
        h->regionLocal.assign (a->nodes.size(), -1);
        for (const auto& r : a->regions) for (size_t k = 0; k < r.nodes.size(); ++k) if (r.nodes[k] >= 0 && r.nodes[k] < (int) a->nodes.size()) h->regionLocal[(size_t) r.nodes[k]] = (int) k;
        patch = std::move (b.patch); factor = a->oversample;
    }
    else if (d.rfind ("OGPATCH\n", 0) == 0)
    {
        if (patchLoader() == nullptr || ! patchLoader() (d.substr (8), patch)) return nullptr;
    }
    else return nullptr;
    h->voice = std::make_unique<graphruntime::GraphVoice> (std::move (patch), factor);
    h->voice->prepare ((float) rate);
    if (! h->voice->compiled()) return nullptr;
    for (int ch = 0; ch < 2; ++ch) { h->in[ch].assign (kBlock, 0.0f); h->out[ch].assign (kBlock, 0.0f); }
    return h;
}
// message thread: deferred destruction of retired, unused pools
inline void collect()
{
    auto& r = registry();
    const std::lock_guard<std::mutex> g (r.lock);
    const auto now = std::chrono::steady_clock::now();
    r.owned.erase (std::remove_if (r.owned.begin(), r.owned.end(), [&] (const std::unique_ptr<Pool>& p)
    {
        return p->retired.load() && p->users.load() == 0 && now - p->retiredAt > std::chrono::seconds (2);
    }), r.owned.end());
}
// message thread: make sure 'count' prepared instances of this graph exist at this rate (publishes a new pool)
inline bool prepare (const std::string& description, double rate, int count)
{
    if (description.empty() || ! (rate > 0) || count <= 0) return false;
    collect();
    auto& r = registry();
    const auto key = keyOf (description.c_str(), rate);
    {
        const std::lock_guard<std::mutex> g (r.lock);
        for (auto& slot : r.slots)
            if (auto* p = slot.load (std::memory_order_acquire); p && p->key == key && ! p->retired.load() && (int) p->handles.size() >= count) return true;
    }
    auto pool = std::make_unique<Pool>();
    pool->key = key;
    for (int k = 0; k < count; ++k)
    {
        auto h = build (description, rate);
        if (! h) return false;
        h->pool = pool.get(); h->index = k;
        pool->handles.push_back (std::move (h));
    }
    pool->busy = std::make_unique<std::atomic<bool>[]> ((size_t) count);
    for (int k = 0; k < count; ++k) pool->busy[(size_t) k].store (false);
    const std::lock_guard<std::mutex> g (r.lock);
    // retire smaller pools of the same graph; instances in use stay valid until released
    for (auto& slot : r.slots)
        if (auto* p = slot.load (std::memory_order_acquire); p && p->key == key)
        {
            p->retired.store (true); p->retiredAt = std::chrono::steady_clock::now();
            slot.store (nullptr, std::memory_order_release);
        }
    for (auto& slot : r.slots)
        if (slot.load (std::memory_order_acquire) == nullptr)
        {
            Pool* raw = pool.get();
            r.owned.push_back (std::move (pool));
            slot.store (raw, std::memory_order_release);              // lock-free publication
            return true;
        }
    return false;                                                     // registry full: the module stays silent
}
// audio thread: acquire a prepared instance (no allocation, no lock, no construction)
inline void* create (const char* description, double rate)
{
    if (description == nullptr) return nullptr;
    const auto key = keyOf (description, rate);
    for (auto& slot : registry().slots)
    {
        auto* p = slot.load (std::memory_order_acquire);
        if (p == nullptr || p->key != key || p->retired.load (std::memory_order_acquire)) continue;
        p->users.fetch_add (1);
        for (size_t k = 0; k < p->handles.size(); ++k)
        {
            bool expected = false;
            if (p->busy[k].compare_exchange_strong (expected, true, std::memory_order_acq_rel))
            {
                auto* h = p->handles[k].get();
                h->vi = {};
                h->voice->reset();
                return h;
            }
        }
        p->users.fetch_sub (1);
    }
    return nullptr;                                                   // not prepared (yet): silence, never construction
}
// audio thread: release (the instance stays prepared for the next voice)
inline void destroy (void* x)
{
    auto* h = static_cast<Handle*> (x);
    if (h == nullptr || h->pool == nullptr) return;
    h->vi.gate = false;
    h->voice->reset();
    auto* p = h->pool;
    p->busy[(size_t) h->index].store (false, std::memory_order_release);
    p->users.fetch_sub (1);
}
inline void note (void* p, float pitch, float velocity, int on)
{
    auto* h = static_cast<Handle*> (p);
    if (h == nullptr) return;
    if (on) { h->vi.active = true; h->vi.gate = true; h->vi.pitchStart = h->vi.pitchEnd = pitch; h->vi.note = (int) std::lround (pitch); h->vi.velocity = velocity; h->voice->noteOn (0, h->vi); }
    else h->vi.gate = false;
}
inline void setParam (void* p, int node, int param, float value)
{
    auto* h = static_cast<Handle*> (p);
    if (h == nullptr || node < 0) return;
    if (! h->architecture) { h->voice->setNodeParam (node, param, value); return; }
    if (node >= (int) h->nodeIds.size()) return;
    if (const int r = h->regionOf[(size_t) node]; r >= 0)
    {
        if (auto* pn = h->voice->graph().find (h->regionIds[(size_t) r]))
            if (auto* region = dynamic_cast<RegionNode*> (pn->node.get())) region->setMemberParam (h->regionLocal[(size_t) node], param, value);
        return;
    }
    h->voice->setNodeParam (h->nodeIds[(size_t) node], param, value);
}
// audio thread. The graph always runs as the engine runs it: in STEREO (cross-channel feedback, mid/side, stereo
// modulation and spectral processing stay intact). numIn / numOut: 1 = mono port, 2 = left + right. channel: the
// channel delivered to a single output (0 / 1), or -1 = out[k] receives channel k.
inline void controlSources (Handle& h, const float* const* mods, int nMods, int start, int len) noexcept
{
    for (int k = 0; k < (int) h.controls.size(); ++k)
    {
        const auto& ci = h.controls[(size_t) k];
        if (ci.node < 0 || ci.node >= (int) h.nodeIds.size()) continue;
        const float* data = mods != nullptr && k < nMods && mods[k] != nullptr ? mods[k] + start : nullptr;
        if (const int r = h.regionOf[(size_t) ci.node]; r >= 0)
        {
            if (auto* pn = h.voice->graph().find (h.regionIds[(size_t) r]))
                if (auto* region = dynamic_cast<RegionNode*> (pn->node.get())) region->setMemberControl (h.regionLocal[(size_t) ci.node], data, len, h.rate, ci.scale);
        }
        else if (auto* pn = h.voice->graph().find (h.nodeIds[(size_t) ci.node]))
            if (auto* ctl = dynamic_cast<GraphControlNode*> (pn->node.get())) ctl->setSource (data, len, h.rate, ci.scale);
    }
}
// mods[k]: sample-accurate modulation of control k (-1..1 = the knob's full range), may be nullptr
inline int processModulated (void* p, const float* const* in, int nIn, float* const* out, int nOut, int n, int channel, const float* const* mods, int nMods)
{
    auto* h = static_cast<Handle*> (p);
    if (h == nullptr || nOut < 1 || out == nullptr) return 0;
    for (int start = 0; start < n; start += kBlock)
    {
        const int len = std::min (kBlock, n - start);
        controlSources (*h, mods, nMods, start, len);
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* src = nIn > 0 && in != nullptr ? in[std::min (ch, nIn - 1)] : nullptr;
            if (src != nullptr) std::copy_n (src + start, len, h->in[ch].begin()); else std::fill_n (h->in[ch].begin(), len, 0.0f);
        }
        Ctx c; c.n = len; c.sr = h->rate; c.voice = 0; c.vi = &h->vi;
        const float* ip[2] { h->in[0].data(), h->in[1].data() };
        float* op[2] { h->out[0].data(), h->out[1].data() };
        h->voice->process (c, ip, op);
        for (int k = 0; k < nOut; ++k)
            if (out[k] != nullptr) std::copy_n (h->out[(size_t) std::clamp (channel >= 0 && nOut == 1 ? channel : k, 0, 1)].begin(), len, out[k] + start);
    }
    controlSources (*h, nullptr, 0, 0, 0);                             // no dangling buffer pointers after the call
    return 1;
}
inline int process (void* p, const float* const* in, int nIn, float* const* out, int nOut, int n, int channel)
{
    return processModulated (p, in, nIn, out, nOut, n, channel, nullptr, 0);
}
inline int latency (void* p) { auto* h = static_cast<Handle*> (p); return h ? (int) std::lround (h->voice->latencySamples()) : 0; }
inline const sg_cpp_host* table()
{
    static const sg_cpp_host t { 2, &create, &destroy, &note, &setParam, &process, &latency, &processModulated };
    return &t;
}
// the description embedded in a generated module (between R"SGG( and )SGG")
inline std::string embedded (const std::string& source)
{
    const auto a = source.find ("R\"SGG(");
    if (a == std::string::npos) return {};
    const auto b = source.find (")SGG\"", a + 6);
    return b == std::string::npos ? std::string() : source.substr (a + 6, b - a - 6);
}
} // namespace host

inline void RegionNode::prepare (float rate)
{
    Node::prepare (rate);
    voices.clear(); memberIds.clear();
    const auto a = decode (encoded);
    if (! a) return;
    const int f = 1 << std::clamp ((int) std::lround (p (0)), 0, 5);
    for (int v = 0; v < std::max (1, wanted); ++v)
    {
        auto b = build (*a, rate, 1);
        if (! b.ok) { voices.clear(); return; }
        if (v == 0) memberIds = b.nodeIds;
        auto gv = std::make_unique<graphruntime::GraphVoice> (std::move (b.patch), f);
        gv->prepare (rate);
        voices.push_back (std::move (gv));
    }
}

//------------------------------------------------------------------------------ English documentation of a live architecture
inline std::string moduleName (const std::string& id) { if (id == "script") return "Script equation"; if (id == "feedback") return "Feedback"; auto n = Registry::get().create (id); return n ? n->spec.name : id; }
inline std::string inventName (const Architecture& a, double motion, double brightness, const std::string& tag)
{
    const bool neural = std::any_of (a.nodes.begin(), a.nodes.end(), [] (const GNode& n) { return n.type.find ("neural") != std::string::npos; });
    const std::string adj = motion > 0.25 ? "Drifting" : motion > 0.08 ? "Breathing" : brightness > 3 ? "Bright" : "Steady";
    const std::string core = neural ? "Neural" : a.count (Role::feedback) ? "Feedback" : a.count (Role::source) > 1 ? "Coupled" : a.count (Role::gate) ? "Gated"
                           : std::any_of (a.nodes.begin(), a.nodes.end(), [] (const GNode& n) { return n.type == "script"; }) ? "Equation" : "Module";
    const int procs = a.count (Role::processor) + a.count (Role::gate);
    const std::string noun = ! a.subsystems.empty() ? "System" : procs == 0 ? "Voice" : procs >= 3 ? "Network" : "Circuit";
    return adj + " " + core + " " + noun + " " + tag;
}
inline std::string document (const Architecture& a, const std::string& name, const Measurement& m1, const Measurement& m2, float r1, float r2,
                             const AliasReport& alias, const std::string& aaStrategy, double levelMovement, const std::vector<Control>& controls,
                             double nsPerSample, const Export& exportResult, const std::string& cppWhy,
                             const std::string& nativeWhy = "not requested", const hybrid::Spectra* spectra = nullptr,
                             const std::string& standaloneWhy = "not requested")
{
    std::ostringstream o;
    const auto line = [&] (const std::string& s) { o << "\n// " << s; };
    const auto section = [&] (const std::string& s) { o << "\n//\n// " << s << ":"; };
    const double change = std::max (m1.spectralChange, m2.spectralChange);
    int parallel = 0; for (int i = 0; i < (int) a.nodes.size(); ++i) if (signalInputs (a, i).size() > 1) ++parallel;
    o << name << " is a live oscillator graph of " << a.nodes.size() << " executing Open Grid nodes (" << a.count (Role::source) << " source"
      << (a.count (Role::source) == 1 ? "" : "s") << ", " << a.count (Role::processor) << " processors, " << a.count (Role::modulator) << " modulators, "
      << a.count (Role::feedback) << " feedback paths) discovered by DSP Lab; every node keeps its own per-voice state.";
    section ("Synthesis principle");
    line (std::string (a.count (Role::source) > 1 ? "Several sources interact (mixed or cross-modulating at audio rate). " : "One source excites the graph. ")
          + (parallel ? std::to_string (parallel) + " merge point" + (parallel == 1 ? "" : "s") + " sum parallel branches. " : "")
          + (a.count (Role::gate) ? "Gated stages switch branches on and off under modulation (conditional routing). " : "")
          + (a.subsystems.empty() ? "" : "It contains " + std::to_string (a.subsystems.size()) + " earlier discover" + (a.subsystems.size() == 1 ? "y" : "ies") + " as subsystem" + (a.subsystems.size() == 1 ? "" : "s") + ". "));
    section ("Participating Open Grid modules and signal flow");
    for (int i = 0; i < (int) a.nodes.size(); ++i)
    {
        const auto& n = a.nodes[(size_t) i];
        std::string feeds;
        for (const auto& e : a.edges) if (e.from == i) feeds += (feeds.empty() ? "" : ", ") + std::string ("node ") + std::to_string (e.to + 1);
        const char* role = n.role == Role::source ? "source" : n.role == Role::modulator ? "modulator" : n.role == Role::feedback ? "delayed feedback" : n.role == Role::gate ? "gated stage" : "processor";
        line ("Node " + std::to_string (i + 1) + ": " + moduleName (n.type) + ((n.type == "script" || n.type == "equation") && ! n.origin.empty() ? " (" + originText (n.origin) + ")" : "") + " - " + role
              + (feeds.empty() ? "" : " -> " + feeds) + (i == a.output ? " -> envelope/VCA -> Out" : ""));
    }
    section ("Internal state and feedback");
    line ("State lives inside the modules (filters, resonators, delays, phases, envelopes, network memory), independent per voice.");
    if (a.count (Role::feedback)) line (std::to_string (a.count (Role::feedback)) + " explicit Feedback module" + (a.count (Role::feedback) == 1 ? "" : "s") + " return signals upstream one internal block later, so no loop is algebraic.");
    if (std::any_of (a.nodes.begin(), a.nodes.end(), [] (const GNode& n) { return n.type == "neural_net"; })) line ("Neural network behavior: Neural Net modules run inside the voice; their weights are part of the patch.");
    section ("Spectral and temporal evolution");
    line ("Measured spectral change between held-note windows " + number (change) + ", level movement over six seconds " + number (levelMovement) + ".");
    section ("Parameters");
    if (controls.empty()) line ("No knob changed the measured spectrum or its motion enough to be exposed; every module knob remains editable on the grid.");
    for (const auto& c : controls)
    {
        auto n = Registry::get().create (a.nodes[(size_t) c.node].type);
        line (c.name + ": node " + std::to_string (c.node + 1) + " " + moduleName (a.nodes[(size_t) c.node].type) + " " + (n && c.param < n->numParams() ? n->spec.params[(size_t) c.param].name : std::string ("knob"))
              + " (sensitivity " + number (c.effect) + ").");
    }
    section ("Modulation");
    line ("Every module knob keeps its mod input; the host audio input is an audio-rate modulation input; internal modulation networks run per voice.");
    section ("Anti-aliasing strategy");
    line ("Aliasing = host-rate excess energy explained by the 4x reference's above-Nyquist content folded onto the host band, in bands without "
          "competing legitimate content; measured " + number (alias.aliasing) + ". Uncertain (bins shared with real content, or references that disagree) "
          + number (alias.uncertain) + "; divergence (chaotic / recurrent / numerical, not aliasing) " + number (alias.divergence)
          + "; 4x / 8x reference agreement " + number (alias.confidence) + (alias.chaotic ? " (treated as a possibly chaotic system)" : "") + ".");
    line ("Strategy: " + aaStrategy + ".");
    section ("Voice envelope");
    line (a.envelope == Envelope::adhsr ? "The full ADHSR module (Attack 3 ms, Decay 60 ms, Sustain 1, Release 25 ms, Hold, Attack Shape and Velocity at their defaults); every stage stays editable."
          : a.envelope == Envelope::simple ? "The simple research envelope (about 3 ms attack and release, gate x velocity), chosen as a research option."
          : "None (a subsystem).");
    section ("Execution backends");
    line (capability (a, spectra).summary + ".");
    section ("Generated code");
    if (exportResult.ok) line ("Script: one composed Script module, verified sample by sample against the live graph." + std::string (cppWhy.empty() ? " Self-contained C++: generated from the Script's register program (identical formulas)." : " Self-contained C++: not generated - " + cppWhy + "."));
    else line ("Script: not generated - " + exportResult.why + ".");
    line (nativeWhy.empty() ? "Native C++ composition: a C++ Code module that runs this exact graph (its registered modules, state, oversampling and latency) through the Open Grid host."
                            : "Native C++ composition: " + nativeWhy + ".");
    line (standaloneWhy.empty() ? "Standalone C++ project: the graph with a small C++ API, built from the Open Grid engine sources, runs without the Open Grid host (written with C++ output)."
                                : "Standalone C++ project: " + standaloneWhy + ".");
    section ("Suggested musical applications");
    line (change > 0.08 ? "Evolving pads, drones and animated textures." : "Basses, leads and layers with a stable, characterful tone.");
    section ("Known limitations");
    line ("CPU is the sum of the participating modules (times the oversampling factor where oversampled); registry modules run on CPU.");
    if (a.oversample > 1 || ! a.regions.empty()) line ("Oversampling adds the reported latency; Open Grid compensates it where the host does plug-in delay compensation.");
    section ("Measured technical characteristics");
    line ("Tested at " + number (r1) + " Hz and " + number (r2) + " Hz over four pitches, FM probes, three alias pitches with and without FM, an 8-second held note, a 6-second stability run, voice isolation and knob sweeps.");
    line ("Maximum DC " + number (std::max (m1.dc, m2.dc)) + ", peak " + number (std::max (m1.peak, m2.peak)) + ", CPU " + number (nsPerSample) + " ns/sample (test rig).");
    return o.str();
}
} // namespace sg::discovery::graph::oscillator::modules
#include "SGGraphUniversal.h"      // equation primitives, GPU partition, effects, knowledge, standalone export
