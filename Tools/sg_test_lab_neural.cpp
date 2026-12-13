#include "SGLabNeural.h"
#include <cstdio>
#include <set>
#include <map>

int main()
{
    using namespace sg::lab;
    const auto catalog = discover();
    const auto find = [&] (const char* id)
    {
        return std::find_if (catalog.begin(), catalog.end(), [id] (const auto& op) { return op.type == id; });
    };
    const auto gain = find ("gain"), ad = find ("ad"), svf = find ("svf_cqlf"), fold = find ("wavefolder");
    if (gain == catalog.end() || ad == catalog.end() || svf == catalog.end() || fold == catalog.end()) return 1;
    Neural trained, untrained, legacyModel, fixedPairwise;
    std::vector<Neural::Record> heldout;
    std::map<uint64_t, double> benchTime;
    std::map<uint64_t, uint64_t> topologyOf;
    double trainingMs = 0;
    const std::vector<Operation> ops { *gain, *ad, *svf, *fold };
    for (const auto& a : ops)
        for (const auto& b : ops)
            for (float rate : { 44100.0f, 48000.0f, 96000.0f })
            {
                const Graph graph { a, b };
                const auto start = std::chrono::steady_clock::now();
                const auto report = sg::bench::run ([&]() -> std::unique_ptr<sg::Node>
                {
                    auto patch = lower (graph, catalog);
                    if (patch.nodes.empty()) return {};
                    return std::make_unique<BenchGraph> (std::move (patch));
                }, { rate, true });
                if (report.results.empty()) return 2;
                auto measured = report;
                if (! std::any_of (report.wave.begin(), report.wave.end(), [](float v) { return std::abs (v) > 1.0e-5f; }))
                    measured.add ("Search", "Audibility", "Silent", sg::bench::Fail);
                const auto id = Neural::fingerprint (graph, rate);
                const auto topology = Neural::fingerprint (graph, 48000);
                if (topology % 4 == 0)
                {
                    heldout.push_back ({ id, Neural::encode (graph, rate), Neural::targets (measured), Neural::messagesFor (graph) });
                    benchTime[id] = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
                    topologyOf[id] = topology;
                }
                else
                {
                    const auto t = std::chrono::steady_clock::now();
                    trained.observe (graph, rate, measured, 12);
                    legacyModel.observe (graph, rate, measured, 12, false, false);
                    fixedPairwise.observe (graph, rate, measured, 12, true, false);
                    trainingMs += std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t).count();
                }
            }
    if (! trained.ready() || heldout.size() < 6) return 3;
    const auto metrics = [&] (const Neural& model)
    {
        auto order = heldout;
        const auto score = [&] (const auto& x)
        {
            const auto p = model.prediction (x);
            return 2 * p[0] + 0.5f * p[1] + 0.25f * p[2] - 0.2f * p[3];
        };
        std::stable_sort (order.begin(), order.end(), [&] (const auto& a, const auto& b) { return score (a) > score (b); });
        int hits = 0; double error = 0;
        for (size_t i = 0; i < order.size(); ++i)
        {
            if (i < order.size() / 2 && order[i].y[0] > 0.5f) ++hits;
            const auto p = model.prediction (order[i]);
            for (size_t k = 0; k < p.size(); ++k) error += std::abs (p[k] - order[i].y[k]);
        }
        return std::pair (hits, error / (order.size() * 4));
    };
    const auto before = metrics (untrained), after = metrics (trained);
    const int allGood = int (std::count_if (heldout.begin(), heldout.end(), [](const auto& r) { return r.y[0] > 0.5f; }));
    const double unranked = double (allGood) * (heldout.size() / 2) / heldout.size();
    trained.setCapacity (4096);
    Neural restored;
    if (! restored.restore (trained.serialize()) || restored.updates != trained.updates || restored.capacity != 4096 ||
        restored.prediction (heldout.front()) != trained.prediction (heldout.front()) ||
        restored.restore ("OpenGridLabNeural 99 0 0 0")) return 4;
    std::printf ("%zu replay, %zu held-out, %zu Bench slots; unranked expected %.2f passes, untrained %d, trained %d; MAE %.4f -> %.4f\n",
                 trained.replay.size(), heldout.size(), heldout.size() / 2, unranked, before.first, after.first, before.second, after.second);
    auto versionOne = legacyModel.serialize();
    const auto newline = versionOne.find ('\n');
    versionOne.erase (versionOne.rfind (' ', newline), newline - versionOne.rfind (' ', newline));
    versionOne.replace (versionOne.find (" 2 "), 3, " 1 ");
    Neural legacy;
    if (! legacy.restore (versionOne) || legacy.capacity != Neural::defaultCapacity
        || legacy.predict (heldout.front().x) != legacyModel.predict (heldout.front().x)) return 6;

    Neural expanded;
    expanded.setCapacity (4096);
    for (uint64_t i = 0; i < 600; ++i)
    {
        auto row = trained.replay[i % trained.replay.size()];
        row.id = 10000000 + i;
        expanded.replay.push_back (row);
    }
    expanded.train (2);
    Neural expandedCopy;
    if (! expandedCopy.restore (expanded.serialize()) || expandedCopy.replay.size() != 600
        || expandedCopy.updates != 2 || expandedCopy.validatedRanking (true)) return 7;
    expandedCopy.setCapacity (512);
    if (expandedCopy.replay.size() != 512 || expandedCopy.replay.front().id != 10000088) return 8;

    constexpr int trials = 24, budget = 3;
    int baseline = 0, guided = 0, legacyHits = 0, legacyDiversity = 0, fixedHits = 0, fixedDiversity = 0, baselineDiversity = 0, guidedDiversity = 0;
    double baseMs = 0, guidedMs = 0, legacyMs = 0, fixedMs = 0, guidanceMs = 0, deltaSq = 0;
    for (int seed = 0; seed < trials; ++seed)
    {
        auto proposals = heldout;
        std::mt19937 rng (seed * 419 + 29);
        std::shuffle (proposals.begin(), proposals.end(), rng);
        proposals.resize (std::min<size_t> (8, proposals.size()));
        const auto evaluate = [&] (const auto& order, double& ms, int& diversity)
        {
            int count = 0;
            std::set<uint64_t> unique;
            for (int i = 0; i < budget; ++i)
            {
                const auto& r = order[i];
                ms += benchTime.at (r.id);
                if (r.y[0] > 0.5f) { ++count; unique.insert (topologyOf.at (r.id)); }
            }
            diversity += int (unique.size());
            return count;
        };
        const int a = evaluate (proposals, baseMs, baselineDiversity);
        auto oldOrder = proposals;
        const auto legacyScore = [&] (const auto& x)
        {
            const auto p = legacyModel.predict (x.x);
            return 2 * p[0] + 0.5f * p[1] + 0.25f * p[2] - 0.2f * p[3];
        };
        std::stable_sort (oldOrder.begin() + 1, oldOrder.end(), [&] (const auto& x, const auto& y)
            { return legacyScore (x) > legacyScore (y); });
        legacyHits += evaluate (oldOrder, legacyMs, legacyDiversity);
        auto fixedOrder = proposals;
        std::stable_sort (fixedOrder.begin() + 1, fixedOrder.end(), [&] (const auto& x, const auto& y)
            { return fixedPairwise.priority (x.x) > fixedPairwise.priority (y.x); });
        fixedHits += evaluate (fixedOrder, fixedMs, fixedDiversity);
        const auto guideStart = std::chrono::steady_clock::now();
        // Both policies receive the same proposals. Keep one exploration slot.
        std::stable_sort (proposals.begin() + 1, proposals.end(), [&] (const auto& x, const auto& y)
            { return trained.prediction (x)[0] > trained.prediction (y)[0]; });
        guidanceMs += std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - guideStart).count();
        const int b = evaluate (proposals, guidedMs, guidedDiversity);
        baseline += a; guided += b; deltaSq += double ((b - a) * (b - a));
    }
    const double mean = double (guided - baseline) / trials;
    const double deviation = std::sqrt (std::max (0.0, deltaSq / trials - mean * mean));
    std::printf ("Replay of %d paired seeds, %d slots each, entire topologies held out\n", trials, budget);
    std::printf ("Baseline %d/%d passes, neural %d/%d; paired delta %.3f +/- %.3f passes (SD)\n",
                 baseline, trials * budget, guided, trials * budget, mean, deviation);
    std::printf ("Previous multi-head ranking %d/%d passes; mean passing topology diversity %.3f\n",
                 legacyHits, trials * budget, double (legacyDiversity) / trials);
    std::printf ("Fixed pairwise %d/%d passes\n", fixedHits, trials * budget);
    std::printf ("Mean unique passing topologies %.3f -> %.3f; cost-estimated passes/s %.2f -> %.2f\n",
                 double (baselineDiversity) / trials, double (guidedDiversity) / trials,
                 1000 * baseline / baseMs, 1000 * guided / (guidedMs + guidanceMs));
    std::printf ("Recorded training for both models %.3f ms; replay ranking %.3f ms (cost estimate excludes training)\n", trainingMs, guidanceMs);
    int ties = 0, descriptorTies = 0, embeddingTies = 0, comparable = 0;
    double brier = 0;
    for (const auto& x : heldout)
    {
        const auto error = trained.prediction (x)[0] - x.y[0];
        brier += error * error;
        if (x.y[0] < 0.5f) continue;
        for (const auto& y : heldout)
            if (y.y[0] < 0.5f)
            {
                ++comparable;
                ties += x.x == y.x;
                descriptorTies += x.x == y.x && x.messages == y.messages;
                embeddingTies += trained.embedding (x.x, x.messages) == trained.embedding (y.x, y.messages);
            }
    }
    std::printf ("Acceptance Brier %.4f; exact feature ties on %d/%d pass-fail pairs\n",
                 brier / heldout.size(), ties, comparable);
    std::printf ("Exact typed descriptor ties: %d; trained embedding ties: %d\n", descriptorTies, embeddingTies);
    if (descriptorTies != 0 || trained.embeddings == Neural{}.embeddings) return 10;
    auto patch = lower ({ *gain, *svf }, catalog);
    auto initialMessages = Neural::messagesFor (patch);
    if (initialMessages.empty()) return 11;
    const auto old = patch.cables.back();
    patch.cables.back().dstPort = 9;
    if (initialMessages == Neural::messagesFor (patch)) return 12;
    patch.cables.back() = old;
    const auto onepole = find ("onepole"), vca = find ("vca"), shaper = find ("distortion");
    if (onepole == catalog.end() || vca == catalog.end() || shaper == catalog.end()) return 13;
    std::vector<Neural::Record> transfer;
    const std::vector<Operation> unseen { *onepole, *vca, *shaper };
    for (const auto& a : unseen)
        for (const auto& b : unseen)
        {
            const Graph graph { a, b, *onepole };
            auto report = sg::bench::run ([&]() -> std::unique_ptr<sg::Node>
            {
                auto patch = lower (graph, catalog);
                if (patch.nodes.empty()) return {};
                return std::make_unique<BenchGraph> (std::move (patch));
            }, { 48000, true });
            if (report.results.empty()) return 14;
            if (! std::any_of (report.wave.begin(), report.wave.end(), [](float v) { return std::abs (v) > 1.0e-5f; }))
                report.add ("Search", "Audibility", "Silent", sg::bench::Fail);
            transfer.push_back ({ Neural::fingerprint (graph, 48000), Neural::encode (graph, 48000),
                                  Neural::targets (report), Neural::messagesFor (graph) });
        }
    int transferPlain = 0, transferGuided = 0;
    for (int seed = 0; seed < trials; ++seed)
    {
        auto proposals = transfer;
        std::mt19937 rng (61 + seed * 331);
        std::shuffle (proposals.begin(), proposals.end(), rng);
        const auto count = [&] { return int (std::count_if (proposals.begin(), proposals.begin() + budget,
                                     [](const auto& p) { return p.y[0] > 0.5f; })); };
        transferPlain += count();
        std::stable_sort (proposals.begin() + 1, proposals.end(), [&] (const auto& x, const auto& y)
            { return trained.prediction (x)[0] > trained.prediction (y)[0]; });
        transferGuided += count();
    }
    std::printf ("Independent three-stage transfer corpus (9 new topologies, disjoint module types): %d/%d ordinary, %d/%d guided\n",
                 transferPlain, trials * budget, transferGuided, trials * budget);
    // Check the pairwise gradient independently with equal pointwise targets.
    sg::Mlp pairModel;
    pairModel.configure (1, 8, 42);
    float x[2][4] { { 1, 0, 0, 0 }, { -1, 0, 0, 0 } };
    float y[2][4] { { .5f, .5f, .5f, .5f }, { .5f, .5f, .5f, .5f } };
    const int ids[2] { 0, 1 };
    for (int i = 0; i < 48; ++i) pairModel.trainStep (x, y, ids, 2, 0.01f, 0, 1);
    float pa[sg::Mlp::kMaxL + 2][sg::Mlp::kMaxH] {}, pb[sg::Mlp::kMaxL + 2][sg::Mlp::kMaxH] {};
    pairModel.forward (x[0], pa, 0);
    pairModel.forward (x[1], pb, 0);
    if (pa[2][0] <= pb[2][0]) return 9;
    return std::isfinite (after.second) && trained.seen (trained.replay.front().id) ? 0 : 5;
}
