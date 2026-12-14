#include "SGDspResearch.h"
#include "SGDiscoveryFingerprint.h"
#include "SGDspNeuroEvolution.h"
#include "SGDspDistillation.h"
#include "SGDspGraphSource.h"
#include "SGDspGraphEvolution.h"
#include "SGOscillatorDiscovery.h"
#include "SGCppNode.h"
#include <fstream>
#include <cstdio>

namespace
{
class ProbeNode final : public sg::Node
{
public:
    enum class Mode { gain, cubic, silence, invalid };
    explicit ProbeNode (Mode m) : Node (description), mode (m) {}
    void process (const sg::Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float x = in[ch][i];
                out[ch][i] = mode == Mode::gain ? 0.6f * x : mode == Mode::cubic ? x * x * x
                    : mode == Mode::silence ? 0.0f : std::numeric_limits<float>::quiet_NaN();
            }
    }

private:
    static sg::NodeSpec describe()
    {
        sg::NodeSpec d;
        d.ins = { sg::pin ("In", sg::SigType::Audio) };
        d.outs = { sg::pout ("Out", sg::SigType::Audio) };
        return d;
    }
    inline static const sg::NodeSpec description = describe();
    Mode mode;
};
}

int main (int argc, char** argv)
{
    std::array<float, 4096> tone {}, quieter {}, other {}, silence {};
    for (size_t i = 0; i < tone.size(); ++i)
    {
        tone[i] = float (0.25 * std::sin (0.072 * double (i)));
        quieter[i] = tone[i] * 0.125f;
        other[i] = float (0.25 * std::sin (0.74 * double (i)));
    }
    const auto signature = sg::research::fingerprintAudio (tone);
    if (! sg::research::similarAudio (signature, sg::research::fingerprintAudio (quieter), 0.001)
        || sg::research::similarAudio (signature, sg::research::fingerprintAudio (other), 0.045)
        || sg::research::similarAudio (signature, sg::research::fingerprintAudio (silence), 0.045)) return 60;
    using namespace sg::discovery;
    Program linear {};
    const double baseline = measure (linear, Objective::softResponse).residual;
    double best = baseline;
    int total = 0, accepted = 0;
    bool verifiedExport = false;
    run (31, 48000.0f, Objective::softResponse, [] { return false; }, [&] (const Candidate& c)
    {
        ++total;
        if (c.report.fails == 0 && ! c.report.results.empty())
        {
            ++accepted;
            if (c.metrics.residual < best)
            {
                best = c.metrics.residual;
                const auto decl = sg::cpp::parse (c.cpp);
                verifiedExport = decl.ok();
                if (argc > 1 && verifiedExport)
                    std::ofstream (argv[1], std::ios::binary) << sg::cpp::generate (c.cpp, decl, false);
                std::printf ("Accepted residual %.8f, alias %.2f dBc, %.1f ns/sample\n%s",
                             best, c.report.aliasDb, c.report.nsPerSample, c.script.c_str());
            }
        }
    });
    int cancelled = 0;
    run (31, 48000.0f, Objective::openEnded, [] { return true; }, [&] (const auto&) { ++cancelled; });
    std::printf ("%d measured, %d accepted. Linear baseline %.8f, best %.8f\n", total, accepted, baseline, best);
    if (accepted == 0 || best >= baseline || ! verifiedExport || cancelled != 0) return 1;

    namespace research = sg::research;
    const auto probe = [] (ProbeNode::Mode mode, unsigned seed)
    {
        return research::measure ([=] { return std::make_unique<ProbeNode> (mode); }, 48000, seed,
                                  research::Objective::dynamics);
    };
    using Mode = ProbeNode::Mode;
    const auto gain = probe (Mode::gain, 19);
    const auto dynamics = probe (Mode::cubic, 19);
    const auto independent = probe (Mode::cubic, 313);
    if (! gain.valid || research::qualifies (gain, gain) || probe (Mode::silence, 19).valid
        || probe (Mode::invalid, 19).valid || ! research::qualifies (dynamics, independent)) return 2;
    if (dynamics.contrast != probe (Mode::cubic, 19).contrast
        || research::cellFor (dynamics, true) != research::cellFor (dynamics, false) + 16
        || research::roundSeed (31, 1, false) == research::roundSeed (31, 0, true)) return 3;
    int calls = 0;
    const auto onCandidate = [&] (const auto&, auto, auto) { ++calls; };
    research::runRound (31, 0, 48000, research::Objective::spectralContrast, {},
                        [] { return true; }, onCandidate, onCandidate);
    if (calls != 0) return 4;
    const auto catalog = sg::lab::discover();
    const auto gainModule = std::find_if (catalog.begin(), catalog.end(), [](const auto& op) { return op.type == "gain"; });
    if (gainModule == catalog.end()) return 5;
    int equations = 0, topologies = 0;
    research::runRound (31, 0, 48000, research::Objective::dynamics, { *gainModule }, [] { return false; },
        [&] (const auto&, auto, auto) { ++equations; },
        [&] (const auto&, auto, auto) { ++topologies; });
    if (equations <= 0 || equations > 5 || topologies <= 0 || topologies > 6) return 6;
    namespace evolve = sg::neuroevolution;
    const auto cpu = [] (auto, const auto&) { return std::vector<double> {}; };
    const auto neutral = [] (const auto&, const auto&) { return 0.0f; };
    const auto active = [] { return false; };
    const auto first = evolve::advance ({}, 64, 47, 0, 48000, research::Objective::dynamics, active, cpu, neutral);
    if (first.next.size() != 64 || first.unique == 0) return 7;
    std::vector<evolve::Genome> restored;
    for (const auto& original : first.next)
    {
        const auto text = evolve::encode (original);
        evolve::Genome genome;
        if (! evolve::decode (text, genome) || evolve::encode (genome) != text) return 8;
        restored.push_back (genome);
    }
    const auto uninterrupted = evolve::advance (first.next, 64, 47, 1, 48000,
        research::Objective::spectralContrast, active, cpu, neutral);
    const auto resumed = evolve::advance (restored, 64, 47, 1, 48000,
        research::Objective::spectralContrast, active, cpu, neutral);
    if (resumed.next.size() != 64 || resumed.next.size() != uninterrupted.next.size()) return 9;
    for (size_t i = 0; i < resumed.next.size(); ++i)
        if (evolve::encode (resumed.next[i]) != evolve::encode (uninterrupted.next[i])) return 10;
    if (! evolve::advance (restored, 64, 47, 1, 48000, research::Objective::dynamics,
                           [] { return true; }, cpu, neutral).next.empty()) return 11;
    evolve::Genome invalid;
    if (evolve::decode ("2 3 0 1 4", invalid)) return 12;

    Program typed {};
    typed.graph[0] = { Op::phaseWrap, 0, 0 };
    typed.graph[1] = { Op::phaseSine, 4, 0 };
    typed.graph[2] = { Op::delay, 5, 0 };
    typed.output = 6;
    repair (typed);
    State state {};
    if (sample (typed, 0.25, 0, &state) != 0
        || std::abs (sample (typed, 0, 0, &state) - 1) > 1e-12
        || sample (typed, 0, 0, &state) != 0) return 13;
    if (! sg::script::compile (source (typed))->ok() || ! sg::cpp::parse (source (typed, true)).ok()) return 14;
    auto invalidPhase = typed;
    invalidPhase.graph[1] = { Op::product, 4, 4 };
    invalidPhase.output = 4;
    repair (invalidPhase);
    if (invalidPhase.output != 0 || invalidPhase.graph[1].a != 0 || invalidPhase.graph[1].b != 2) return 17;
    typed.graph[2] = { Op::leaky, 5, 2 };
    const auto effect = research::scriptFactory (source (typed));
    if (! effect()) return 15;
    typed.graph[0] = { Op::sum, 0, 0 };
    typed.output = 4;
    repair (typed);
    const auto instrument = research::scriptFactory (source (typed, false, true));
    if (! sg::cpp::parse (source (typed, true, true)).ok()
        || ! research::measureInstrument (instrument, 48000, 13).valid) return 16;

    Program duplicate {};
    duplicate.graph[0] = { Op::saturate, 0, 0 };
    duplicate.graph[1] = { Op::saturate, 0, 0 };
    duplicate.graph[2] = { Op::sum, 4, 5 };
    duplicate.output = 6;
    auto simpler = duplicate;
    simplify (simpler);
    if (sg::discovery::active (simpler)[5] || sample (duplicate, 0.41, 0) != sample (simpler, 0.41, 0)) return 18;
    duplicate.graph[0] = { Op::delay, 0, 0 };
    duplicate.graph[1] = duplicate.graph[0];
    simplify (duplicate);
    if (! sg::discovery::active (duplicate)[5]) return 19;

    Program feedback {};
    feedback.graph[0] = { Op::sum, 0, 1 };
    feedback.graph[1] = { Op::leaky, 4, 2 };
    feedback.graph[2] = { Op::saturate, 5, 0 };
    feedback.output = 6;
    feedback.scale = 0.8;
    const auto probeSignal = research::scoutSignals (48000, 51, research::Objective::dynamics);
    const auto derivative = levelObjective (feedback, probeSignal, 0.12);
    auto plus = feedback, minus = feedback;
    plus.scale += 1e-5; minus.scale -= 1e-5;
    const double numerical = (levelObjective (plus, probeSignal, 0.12).value
                            - levelObjective (minus, probeSignal, 0.12).value) / 2e-5;
    if (std::abs (numerical - derivative.slope) > 1e-7) return 20;
    refineLevel (feedback, probeSignal);
    if (levelObjective (feedback, probeSignal, 0.12).value > derivative.value) return 21;
    if (! research::verifyExport (feedback, false, 48000, active).valid
        || ! research::verifyExport (typed, true, 48000, active).valid
        || research::verifyExport (feedback, false, 48000, [] { return true; }).valid) return 22;
    const auto gradientProbe = std::span (probeSignal).first (64);
    const auto reverse = reverseLevel (feedback, gradientProbe, 0.12, 64);
    for (int j = 0; j < 3; ++j)
        if (std::abs (reverse[j] - levelObjective (feedback, gradientProbe, 0.12, static_cast<Continuous> (j)).slope) > 1e-9)
            return 23;
    Program nonlinear {};
    nonlinear.graph[0] = { Op::saturate, 0, 0 };
    nonlinear.graph[1] = { Op::sum, 4, 4 };
    nonlinear.output = 5; nonlinear.scale = 0.5;
    const auto condensed = distill (nonlinear, 864, active);
    if (! condensed || condensed->after != 1 || condensed->validationError > 1e-5) return 24;
    feedback.exposeDrive = feedback.exposeFeedback = true;
    if (! research::verifyExport (feedback, false, 48000, active).valid
        || ! sg::cpp::parse (source (feedback, true)).ok()) return 25;
    evolve::Policy policy;
    for (int i = 0; i < 10; ++i) policy.observe (feedback, true, true);
    evolve::Policy reopened;
    if (! reopened.decode (policy.encode()) || reopened.encode() != policy.encode()
        || reopened.spectral (0) || ! reopened.spectral (1)) return 26;
    feedback.graph[1].weightA = 1.12;
    feedback.graph[1].weightB = 0.74;
    const auto weightedGradient = reverseLevel (feedback, gradientProbe, 0.12, 64);
    for (int edge : { 2, 3 })
    {
        auto above = feedback, below = feedback;
        edgeWeight (above, edge) += 1e-5;
        edgeWeight (below, edge) -= 1e-5;
        const double finite = (levelObjective (above, gradientProbe, 0.12).value
                             - levelObjective (below, gradientProbe, 0.12).value) / 2e-5;
        const auto forward = levelObjective (feedback, gradientProbe, 0.12, Continuous::none, edge);
        if (std::abs (weightedGradient[3 + edge] - finite) > 1e-7
            || std::abs (forward.slope - finite) > 1e-7) return 27;
    }
    evolve::Genome weighted { feedback, 9 };
    evolve::Genome restoredWeights;
    if (! evolve::decode (evolve::encode (weighted), restoredWeights)
        || restoredWeights.program.graph[1].weightB != feedback.graph[1].weightB) return 28;
    feedback.exposedEdges[2] = feedback.exposedEdges[3] = true;
    if (! research::verifyExport (feedback, false, 48000, active).valid
        || ! sg::cpp::parse (source (feedback, true)).ok()) return 29;
    namespace dynamic = sg::discovery::graph;
    dynamic::Genome cell;
    cell.inputs = { Domain::signal };
    cell.parameters = { { 0.35, 0, 0.9 } };
    const auto history = dynamic::append (cell, { dynamic::Kind::history });
    const auto coefficient = dynamic::append (cell, { dynamic::Kind::parameter });
    const auto recurrence = dynamic::append (cell, { dynamic::Kind::operation, Op::product, Domain::signal, history, coefficient });
    const auto result = dynamic::append (cell, { dynamic::Kind::operation, Op::sum, Domain::signal, 0, recurrence });
    cell.instructions[history - 1].a = result;
    cell.outputs = { result };
    dynamic::Genome host;
    host.inputs = { Domain::signal, Domain::signal };
    const std::array<size_t, 1> inA { 0 }, inB { 1 };
    const auto left = dynamic::insert (host, cell, inA);
    const auto right = dynamic::insert (host, cell, inB);
    if (! left || ! right) return 30;
    host.outputs = { left->front(), right->front() };
    if (! host.valid() || host.parameters.size() != 2) return 31;
    dynamic::Voice independentVoice (host);
    std::array<Tangent, 2> computed;
    const std::array<double, 2> impulse { 1, 0 }, silentInput { 0, 0 };
    if (! independentVoice.step (host, impulse, computed, 0) || computed[0].value != 1
        || ! independentVoice.step (host, silentInput, computed, 0) || computed[0].value != 0.35
        || computed[0].slope != 1 || computed[1].value != 0 || computed[1].slope != 0) return 32;
    const std::array<double, 6> samples { 1, 0, 0, 0, 0, 0 };
    const std::array<double, 6> targetRender { 1, 0, 0.6, 0, 0.36, 0 };
    if (! dynamic::refine (host, samples, targetRender, 3, active) || host.parameters[0].value <= 0.35
        || host.parameters[1].value != 0.35) return 33;
    const auto dynamicScript = dynamic::source (host, false), dynamicCpp = dynamic::source (host, true);
    if (! dynamicScript || ! dynamicCpp || ! sg::script::compile (*dynamicScript)->ok()
        || ! sg::cpp::parse (*dynamicCpp).ok()) return 34;
    dynamic::Individual restoredGraph;
    const dynamic::Individual expanded { host, 5, 2, 3 };
    if (! dynamic::decode (dynamic::encode (expanded), restoredGraph)
        || dynamic::encode (restoredGraph) != dynamic::encode (expanded)
        || dynamic::decode ("G1 5 2 3 9999 0 0 0", restoredGraph)) return 35;
    auto migrated = dynamic::seedGraph (feedback, true);
    if (! migrated.valid() || migrated.inputs.size() != 2 || migrated.outputs.size() != 1) return 36;
    const auto zeroGuide = [](const auto&, const auto&) { return 0.0f; };
    const auto generation = dynamic::evolve ({}, 16, 23, 0, 48000, research::Objective::dynamics, true, active, zeroGuide);
    if (generation.population.size() != 16 || generation.measured != 16) return 37;
    const auto alreadyMeasured = dynamic::evolve (generation.population, 16, 23, 1, 48000,
        research::Objective::dynamics, true, active, zeroGuide, {}, [](const auto&) { return false; });
    if (! alreadyMeasured.shortlist.empty() || alreadyMeasured.population.size() != 16) return 61;
    for (const auto& member : generation.population)
        if (! member.graph.valid() || member.graph.inputs.size() < 2 || member.graph.inputs.size() > 8) return 38;
    const auto instrumentCode = dynamic::source (migrated, false, true);
    if (! instrumentCode || ! dynamic::verifyGenerated (migrated, research::scriptFactory (*instrumentCode),
                                                         48000, true, active)) return 39;
    auto evolving = migrated;
    std::mt19937 mutationRng(1234);
    for(int k=0;k<128;++k) { dynamic::mutate(evolving,mutationRng); if(!evolving.valid()) return 40; }
    std::mt19937 sourceRng(42);
    const auto multi = dynamic::seedGraph(feedback,true,8,true,&sourceRng);
    if (!multi.valid() || multi.inputs.size()!=8) return 41;
    const auto multiCode=dynamic::source(multi,false,true);
    if (!multiCode || !dynamic::verifyGenerated(multi,research::scriptFactory(*multiCode),48000,true,active)) return 42;
    std::mt19937 neuralRng (72);
    const auto neural = dynamic::neuralSeed (neuralRng);
    if (! neural.valid() || neural.parameters.size() < 4 || ! dynamic::source (neural, false, false)) return 62;
    dynamic::Genome ramp;
    ramp.inputs = { Domain::signal };
    ramp.outputs = { 0 };
    const auto mask = dynamic::spectralMask (ramp);
    if (! mask) return 63;
    dynamic::Voice binState (*mask);
    std::array<Tangent, 2> binOut;
    if (! binState.step (*mask, std::array { 2.0, -4.0, 512.0 }, binOut)
        || std::abs (binOut[0].value - 3.0) > 1e-10 || std::abs (binOut[1].value + 6.0) > 1e-10) return 64;
    const auto binCode = dynamic::source (*mask, false, false, true);
    const auto binPatch = binCode ? dynamic::spectralPatch (*binCode, 48000) : std::nullopt;
    if (! binPatch || binPatch->cables.size() != 7) return 65;
    const auto complexMask = dynamic::spectralMask (ramp, true);
    if (! complexMask || complexMask->inputs.size() != 5) return 66;
    dynamic::Voice complexState (*complexMask);
    if (! complexState.step (*complexMask, std::array { 1.0, 0.0, 512.0, 2.0, 0.0 }, binOut)
        || std::abs (binOut[0].value - 1.875 * std::cos (0.5)) > 1e-10
        || std::abs (binOut[1].value - 1.875 * std::sin (0.5)) > 1e-10) return 67;
    const auto complexCode = dynamic::source (*complexMask, false, false, true);
    const auto complexPatch = complexCode ? dynamic::spectralPatch (*complexCode, 48000) : std::nullopt;
    if (! complexPatch || complexPatch->cables.size() != 11) return 68;
    for (int seed = 0; seed < 32; ++seed)
    {
        std::mt19937 rng (seed);
        if (! dynamic::scratchSeed (rng).valid()) return 69;
    }
    const auto protectedGraph = dynamic::guardedScratch (ramp);
    if (! protectedGraph || ! dynamic::source (*protectedGraph, false)) return 70;
    dynamic::Voice guardedVoice (*protectedGraph);
    std::array<Tangent, 1> guardedOutput;
    for (int t = 0; t < 8192; ++t)
        if (! guardedVoice.step (*protectedGraph, std::array { 2.0 }, guardedOutput)
            || std::abs (guardedOutput[0].value) > 0.85) return 71;
    if (std::abs (guardedOutput[0].value) > 1e-6) return 72;
    namespace osc = sg::discovery::graph::oscillator;
    dynamic::Genome phaseShape;
    phaseShape.inputs={Domain::signal};
    const auto harmonic=[&](int k)
    {
        const auto scale=dynamic::append(phaseShape,{dynamic::Kind::constant,Op::sum,Domain::signal,0,0,k*osc::tau});
        const auto angle=dynamic::append(phaseShape,{dynamic::Kind::operation,Op::product,Domain::signal,0,scale});
        return dynamic::append(phaseShape,{dynamic::Kind::operation,Op::sine,Domain::signal,angle});
    };
    const auto fundamental=harmonic(1), seventh=harmonic(7);
    phaseShape.outputs={fundamental};
    if(osc::harmonicProduct(phaseShape,"pure")) return 73;
    phaseShape.outputs={dynamic::append(phaseShape,{dynamic::Kind::operation,Op::sum,Domain::signal,fundamental,seventh})};
    const auto spectralOsc=osc::harmonicProduct(phaseShape,"two-partial");
    if(!spectralOsc || !sg::script::compile(spectralOsc->script)->ok() || !sg::cpp::parse(spectralOsc->cpp).ok()) return 74;
    const auto measured=osc::analyse(phaseShape,1024);
    if(!measured || std::abs(measured->sine[6]-1)>1e-5 || measured->residual>1e-6) return 75;
    const auto delayedPhase=dynamic::append(phaseShape,{dynamic::Kind::history,Op::sum,Domain::signal,fundamental});
    phaseShape.outputs={dynamic::append(phaseShape,{dynamic::Kind::operation,Op::saturate,Domain::signal,delayedPhase})};
    dynamic::prune(phaseShape);
    const auto generated=osc::liveProduct(phaseShape,"history",{},{});
    if(!generated || !sg::script::compile(generated->script)->ok() || !sg::cpp::parse(generated->cpp).ok()
       || osc::harmonicProduct(phaseShape,"history") || generated->script.find("FACTOR")!=std::string::npos) return 76;
    dynamic::Individual ancestor{phaseShape,42,3,7,{"Module: Test Source","Genome: abc"}}, restoredAncestor;
    if(!dynamic::decode(dynamic::encode(ancestor),restoredAncestor) ||
       restoredAncestor.dependencies!=ancestor.dependencies || dynamic::encode(ancestor)!=dynamic::encode(restoredAncestor)) return 77;
    const auto periodicFactory=sg::research::scriptFactory(spectralOsc->script);
    if(!osc::measure(periodicFactory,48000,17,true,[]{return false;}).behavior.valid ||
       !sg::research::verifyVoiceIsolation(periodicFactory,44100,[]{return false;})) return 78;
    if(osc::measure(periodicFactory,48000,17,true,[]{return true;}).behavior.valid) return 79;
    return 0;
}
