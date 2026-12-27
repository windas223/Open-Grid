#pragma once
#include "SGDspLab.h"
#include "SGDspDiscovery.h"

namespace sg::product
{
enum class Character { warm, bright, balanced };
struct Sound { double rms = 0, peak = 0, brightness = 0, release = 0, cpu = 0; bool valid = false; };

inline int port (const std::vector<PortSpec>& ports, SigType type)
{
    for (int i = 0; i < static_cast<int> (ports.size()); ++i)
        if (ports[i].type == type) return i;
    return -1;
}

inline bool canMeasurePreset (const Patch& p)
{
    return std::none_of (p.nodes.begin(), p.nodes.end(), [](const auto& n)
    {
        return ! n.node || n.type == "script" || n.type == "cpp_code" || n.node->spec.cat == Category::Plugin;
    });
}

inline Sound render (Patch& patch, float rate, bool fx, int notes, std::vector<float>* preview = nullptr)
{
    constexpr int block = 128;
    Engine engine (1);
    patch.refreshAllGroups();
    engine.prepare (rate, block);
    const auto compiled = engine.rebuild (patch);
    if (! compiled.ok || ! compiled.warnings.empty()) return {};
    float x[block] {}, l[block] {}, r[block] {};
    const float* input[] { x, x };
    const float* side[] { x, x };
    float* output[] { l, r };
    const int chunk = std::max (32, int (rate * 0.25 / block));
    const int blocks = notes * chunk;
    if (preview != nullptr) { preview->clear(); preview->reserve (size_t (blocks) * block); }
    double energy = 0, delta = 0, tail = 0, ns = 0, peak = 0, prev = 0;
    for (int b = 0; b < blocks; ++b)
    {
        std::fill_n (x, block, 0.0f);
        if (fx)
            for (int i = 0; i < block; ++i)
            {
                const double t = (b * block + i) / static_cast<double> (rate);
                if (b % chunk < chunk / 2)
                    x[i] = float (0.25 * std::sin (1382.30076758 * t) + 0.12 * std::sin (17134.8665613 * t));
            }
        const int note = 48 + (b / chunk % 3) * 7;
        const int phase = b % chunk;
        const MidiEv on[] { { 0, 0x90, static_cast<uint8_t> (note), 100 },
                            { 0, 0x90, static_cast<uint8_t> (note + 12), 80 } };
        const MidiEv off[] { { 0, 0x80, static_cast<uint8_t> (note), 0 },
                             { 0, 0x80, static_cast<uint8_t> (note + 12), 0 } };
        const MidiEv* midi = fx ? nullptr : phase == 0 ? on : phase == chunk / 2 ? off : nullptr;
        const auto start = std::chrono::steady_clock::now();
        engine.process (output, 2, input, 2, side, 2, block, midi, midi == nullptr ? 0 : 2);
        ns += std::chrono::duration<double, std::nano> (std::chrono::steady_clock::now() - start).count();
        for (int i = 0; i < block; ++i)
        {
            if (! std::isfinite (l[i]) || ! std::isfinite (r[i])) return {};
            if (preview != nullptr) preview->push_back (0.5f * (l[i] + r[i]));
            peak = std::max ({ peak, double (std::abs (l[i])), double (std::abs (r[i])) });
            const double square = 0.5 * (double (l[i]) * l[i] + double (r[i]) * r[i]);
            energy += square;
            delta += (l[i] - prev) * (l[i] - prev);
            if (phase >= chunk / 2) tail += square;
            prev = l[i];
        }
    }
    const auto rms = std::sqrt (energy / (blocks * block));
    return { rms, peak, std::sqrt (delta / std::max (energy, 1e-12)), tail / std::max (energy, 1e-12),
             ns / (blocks * block), rms > 0.001 && peak <= 1.0 };
}

inline double fitness (const Sound& s, Character c)
{
    const double target = c == Character::warm ? 0.035 : c == Character::bright ? 0.22 : 0.10;
    return std::abs (s.brightness - target) + 0.4 * std::abs (s.rms - 0.15) + s.cpu / 30000;
}

inline void vary (Patch& patch, std::mt19937& rng, int iteration)
{
    for (auto& n : patch.nodes)
        for (int i = 0; i < n.node->numParams(); ++i)
        {
            const auto& spec = n.node->spec.params[i];
            if (n.isLocked (i) || spec.isChoice() || spec.isInt || spec.maxV <= spec.minV
                || spec.name.starts_with ("Unused") || rng() % 4 != 0) continue;
            const float v = n.node->p (i);
            // Keep physical units local (especially envelopes with very wide ranges).
            const float radius = std::min ((spec.maxV - spec.minV) * 0.1f,
                std::max (0.01f, std::max (std::abs (v), std::abs (spec.defV)) * 0.35f));
            const float step = (int (rng() % 2001) - 1000) * 0.001f * radius;
            n.node->setParam (i, v + step * (1.0f + 0.2f * iteration));
        }
}

// Insert a self-contained factory processor into an existing audio connection.
// Callers evaluate each proposal on a fresh copy of the starting patch.
inline bool insertEffect (Patch& patch, const lab::Operation& effect, std::mt19937& rng)
{
    std::vector<Cable> choices;
    for (const auto& cable : patch.cables)
    {
        const auto* src = patch.find (cable.srcNode);
        const auto* dst = patch.find (cable.dstNode);
        if (! src || ! dst || src->parent >= 0 || dst->parent >= 0 || src->id == dst->id) continue;
        const auto& outs = src->node->spec.outs;
        const auto& ins = dst->node->spec.ins;
        if (cable.srcPort >= 0 && size_t (cable.srcPort) < outs.size()
            && cable.dstPort >= 0 && size_t (cable.dstPort) < ins.size()
            && outs[size_t (cable.srcPort)].type == SigType::Audio && ins[size_t (cable.dstPort)].type == SigType::Audio)
            choices.push_back (cable);
    }
    if (choices.empty()) return false;
    const auto cable = choices[rng() % choices.size()];
    const auto* src = patch.find (cable.srcNode);
    const auto* dst = patch.find (cable.dstNode);
    auto* inserted = patch.add (effect.type, (src->x + dst->x) * 0.5f, (src->y + dst->y) * 0.5f + 150.0f);
    if (! inserted) return false;
    if (! patch.connect (src->id, cable.srcPort, inserted->id, effect.input)
        || ! patch.connect (inserted->id, effect.output, dst->id, cable.dstPort))
    {
        patch.remove (inserted->id);
        return false;
    }
    patch.disconnect (cable);
    return true;
}

struct Instrument { std::string source; std::vector<lab::Operation> effects; float attack = 12, release = 80; };

inline std::vector<std::string> sources()
{
    std::vector<std::string> result;
    for (const auto& e : Registry::get().all())
    {
        const auto& s = e->spec;
        if (! s.hidden && ! s.forceGlobal && ! s.midiNode && s.cat != Category::Plugin
            && port (s.outs, SigType::Audio) >= 0
            && std::any_of (s.ins.begin(), s.ins.end(), [](const auto& p) { return p.def == DefSrc::NotePitch; }))
            result.push_back (s.id);
    }
    std::sort (result.begin(), result.end());
    return result;
}

inline Patch instrument (const Instrument& genome, const std::string& script, float rate)
{
    Patch patch;
    patch.settings.voices = 4;
    patch.settings.multiThreaded = false;
    patch.name = "Lab Instrument";
    const auto* voice = patch.add (genome.source, 0, 0);
    auto* env = patch.add ("adsr", 240, 0);
    if (voice == nullptr || env == nullptr) return {};
    const auto set = [](Node& n, const std::string& name, float value)
    {
        for (int i = 0; i < n.numParams(); ++i)
            if (n.spec.params[i].name == name) n.setParam (i, value);
    };
    set (*voice->node, "Level", 0.38f);
    set (*env->node, "Attack", genome.attack);
    set (*env->node, "Release", genome.release);
    if (! patch.connect (voice->id, port (voice->node->spec.outs, SigType::Audio),
                         env->id, port (env->node->spec.ins, SigType::Audio))) return {};
    int previous = env->id, previousPort = port (env->node->spec.outs, SigType::Audio);
    float x = 480.0f;
    for (const auto& op : genome.effects)
    {
        auto* n = patch.add (op.type, x, 0);
        if (n == nullptr || ! patch.connect (previous, previousPort, n->id, op.input)) return {};
        n->global = true;
        previous = n->id; previousPort = op.output; x += 240.0f;
    }
    if (! script.empty())
    {
        auto* n = patch.add ("script", x, 0);
        if (n == nullptr) return {};
        const auto program = ScriptNode::replaceInPatch (patch, n->id, script, rate);
        if (! program || ! program->ok() || ! patch.connect (previous, previousPort, n->id, 0)) return {};
        n->global = true;
        previous = n->id; previousPort = 0; x += 240.0f;
    }
    auto* out = patch.add ("audio_out", x, 0);
    if (out == nullptr || ! patch.connect (previous, previousPort, out->id, 0)) return {};
    set (*out->node, "Gain", -12.0f);
    return patch;
}

template<class Stop, class Emit>
void generate (unsigned seed, float rate, Character c, int budget, const std::string& script, Stop stop, Emit emit)
{
    std::mt19937 rng (seed);
    const auto voices = sources();
    if (voices.empty()) return;
    auto effects = lab::discover();
    effects.erase (std::remove_if (effects.begin(), effects.end(), [](const auto& effect)
    {
        const auto* type = Registry::get().find (effect.type);
        return type == nullptr || std::any_of (type->spec.ins.begin(), type->spec.ins.end(),
            [](const auto& p) { return p.def != DefSrc::Constant; });
    }), effects.end());
    std::map<std::pair<int, int>, std::pair<Instrument, double>> archive;
    for (int i = 0; i < std::min (budget, 32) && ! stop(); ++i)
    {
        Instrument genome;
        if (! archive.empty() && i % 3 != 0)
        {
            auto a = archive.begin();
            std::advance (a, rng() % archive.size());
            genome = a->second.first;
        }
        switch (rng() % 3)
        {
            case 0: genome.attack = 2.0f + float (rng() % 55); break;
            case 1: genome.release = 35.0f + float (rng() % 180); break;
            case 2: if (! effects.empty())
                genome.effects = lab::mutate (genome.effects.empty() ? lab::generate (effects, rng) : genome.effects, effects, rng);
                break;
        }
        if (genome.source.empty() || i % 3 == 0) genome.source = voices[rng() % voices.size()];
        auto patch = instrument (genome, script, rate);
        if (patch.nodes.empty()) continue;
        const auto sound = render (patch, rate, false, 3);
        if (! sound.valid || sound.cpu * rate > 0.65e9) continue;
        const auto cell = std::pair (std::min (5, int (sound.brightness * 12)), std::min (5, int (sound.release * 12)));
        const auto score = fitness (sound, c);
        if (const auto old = archive.find (cell); old != archive.end() && old->second.second <= score) continue;
        archive.insert_or_assign (cell, std::pair (genome, score));
        emit (instrument (genome, script, rate), sound, i, score);
    }
}
}
