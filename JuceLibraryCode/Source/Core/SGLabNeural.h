#pragma once

#include "SGDspLab.h"
#include "SGMlp.h"
#include <bit>
#include <map>
#include <string_view>
#include <iomanip>
#include <locale>
#include <sstream>

namespace sg::lab
{
struct Neural
{
    using Vector = std::array<float, 4>;
    static constexpr int defaultCapacity = 512, maximumCapacity = 16384;
    int capacity = defaultCapacity;
    using Messages = std::vector<uint16_t>;
    static constexpr int buckets = 1024, maxMessages = 64, embeddingWidth = 3;
    struct Record { uint64_t id; Vector x, y; Messages messages {}; };
    std::array<std::array<float, embeddingWidth>, buckets> embeddings {};
    static_assert (Mlp::kIn == 4 && Mlp::kOut == 4);
    Mlp model;
    std::vector<Record> replay;
    int updates = 0;
    bool ready() const { return replay.size() >= 12 && updates > 0; }
    Neural() { model.configure (1, 12, 13469); }

    // Pool ordered graph signatures and one-hop upstream interactions.
    // This fixed encoder uses registry metadata and never instantiates a candidate.
    static Vector encode (const Graph& graph, float rate)
    {
        if (graph.empty()) return {};
        float nonlinear = 0, memory = 0, interaction = 0, previous = 0;
        for (const auto& op : graph)
            if (const auto* type = Registry::get().find (op.type))
            {
                const auto& s = type->spec;
                const float drive = s.cat == Category::Shaper ? 1.0f
                    : std::any_of (s.params.begin(), s.params.end(), [](const auto& p) { return p.name == "Drive"; }) ? 0.6f : 0.0f;
                const float complexity = s.cat == Category::FFT || s.cat == Category::Spectral ? 1.0f
                    : (s.cat == Category::FX || s.cat == Category::Granular) ? 0.65f : 0.2f;
                nonlinear += drive;
                memory += complexity;
                interaction += previous * (0.2f + complexity);
                previous = drive + 0.25f * complexity;
            }
        const float count = static_cast<float> (graph.size());
        return { count / maximumOperations, nonlinear / count, memory / count,
                 std::clamp (interaction / count + (rate - 48000.0f) / 384000.0f, -1.0f, 1.0f) };
    }

    static uint64_t tag (std::string_view name, uint64_t h = 14695981039346656037ull)
    {
        for (unsigned char c : name) h = (h ^ c) * 1099511628211ull;
        return h;
    }

    static uint64_t mixTag (uint64_t h, uint64_t v)
    {
        h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        return h;
    }

    static void message (Messages& result, uint64_t h)
    {
        // Mix upper bits before reducing to a shared learnable table.
        h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33;
        if (result.size() < maxMessages) result.push_back (uint16_t (h % buckets));
    }

    static uint64_t edgeTag (uint64_t from, uint64_t to, int out, int in, SigType source, SigType dest)
    {
        auto h = mixTag (tag ("directed edge"), from);
        h = mixTag (h, to);
        h = mixTag (h, uint64_t (out));
        h = mixTag (h, uint64_t (in));
        return mixTag (h, uint64_t (source) * 16 + uint64_t (dest));
    }

    static uint64_t operationTag (const Operation& op)
    {
        auto h = tag (op.type);
        for (const auto& [parameter, value] : op.parameters)
        {
            h = mixTag (h, uint64_t (parameter));
            h = mixTag (h, std::bit_cast<uint32_t> (value));
        }
        return h;
    }

    static Messages messagesFor (const Graph& graph)
    {
        Messages result;
        for (size_t i = 0; i < graph.size(); ++i)
        {
            const auto& op = graph[i];
            const auto h = operationTag (op);
            message (result, mixTag (tag ("node"), h));
            if (i != 0)
            {
                const auto& previous = graph[i - 1];
                message (result, edgeTag (operationTag (previous), h, previous.output, op.input,
                                         previous.outputType, op.inputType));
            }
        }
        std::sort (result.begin(), result.end());
        return result;
    }

    static Messages messagesFor (const Patch& patch)
    {
        if (patch.nodes.size() + patch.cables.size() > maxMessages) return {};
        Messages result;
        std::map<int, uint64_t> signatures;
        for (const auto& n : patch.nodes)
        {
            if (! n.node) continue;
            auto h = tag (n.type);
            h = mixTag (h, n.global || n.node->spec.forceGlobal);
            h = mixTag (h, n.node->spec.breaksCycle);
            h = mixTag (h, n.parent >= 0);
            for (int i = 0; i < n.node->numParams(); ++i)
                h = mixTag (h, std::bit_cast<uint32_t> (n.node->p (i)));
            signatures.emplace (n.id, h);
            message (result, mixTag (tag ("node"), h));
        }
        for (const auto& c : patch.cables)
        {
            const auto from = signatures.find (c.srcNode), to = signatures.find (c.dstNode);
            if (from == signatures.end() || to == signatures.end()) continue;
            const auto& outs = patch.find (c.srcNode)->node->spec.outs;
            const auto& ins = patch.find (c.dstNode)->node->spec.ins;
            if (c.srcPort < 0 || c.srcPort >= int (outs.size()) || c.dstPort < 0 || c.dstPort >= int (ins.size())) continue;
            message (result, edgeTag (from->second, to->second, c.srcPort, c.dstPort,
                                      outs[c.srcPort].type, ins[c.dstPort].type));
        }
        std::sort (result.begin(), result.end());
        return result;
    }

    Vector embedding (Vector anchor, const Messages& messages) const
    {
        if (messages.empty()) return anchor;
        const float scale = 1.0f / std::sqrt (float (messages.size()));
        for (int k = 0; k < embeddingWidth; ++k)
        {
            float sum = 0;
            for (const auto m : messages) sum += embeddings[m][k];
            anchor[k] = std::clamp (anchor[k] + std::tanh (sum * scale), -2.0f, 2.0f);
        }
        return anchor;
    }
    Vector embedding (const Graph& graph, float rate) const { return embedding (encode (graph, rate), messagesFor (graph)); }
    Vector prediction (const Record& row) const { return predict (embedding (row.x, row.messages)); }

    static uint64_t fingerprint (const Graph& graph, float rate)
    {
        uint64_t h = 14695981039346656037ull;
        const auto byte = [&] (unsigned char b) { h = (h ^ b) * 1099511628211ull; };
        for (const auto& op : graph)
        {
            for (unsigned char c : op.type) byte (c);
            byte (0xff);
            for (unsigned char c : std::to_string (op.input) + "/" + std::to_string (op.output)) byte (c);
            for (const auto& [i, value] : op.parameters)
                for (unsigned char c : std::to_string (i) + ":" + std::to_string (value)) byte (c);
            byte (0xfe);
        }
        for (unsigned char c : std::to_string (rate)) byte (c);
        return h;
    }

    static Vector targets (const bench::Report& report)
    {
        return { report.fails == 0 ? 1.0f : 0.0f,
                 1.0f / (1.0f + report.warns),
                 std::clamp (report.aliasDb, -160.0f, 0.0f) / -160.0f,
                 std::clamp (std::log1p (std::max (0.0f, report.nsPerSample)) / 12.0f, 0.0f, 1.0f) };
    }

    Vector predict (const Vector& x) const
    {
        float a[Mlp::kMaxL + 2][Mlp::kMaxH] {};
        model.forward (x.data(), a, 0);
        return { a[2][0], a[2][1], a[2][2], a[2][3] };
    }

    float priority (const Vector& features) const
    {
        const auto y = predict (features);
        // Optimize yield per fixed Bench slot. The other heads remain
        // auxiliary predictions, with no power to reverse acceptance order.
        return y[0];
    }

    float priority (const Graph& graph, float rate) const { return priority (embedding (graph, rate)); }
    bool seen (uint64_t id) const
    {
        return std::any_of (replay.begin(), replay.end(), [id] (const auto& r) { return r.id == id; });
    }

    float information (const Vector& anchor, const Messages& messages = {}) const
    {
        const auto features = embedding (anchor, messages);
        float nearest = 4.0f;
        for (const auto& row : replay)
        {
            if ((row.x[3] < -0.6f) != (anchor[3] < -0.6f)) continue;
            const auto previous = embedding (row.x, row.messages);
            float distance = 0;
            for (std::size_t i = 0; i < features.size(); ++i)
                distance += (previous[i] - features[i]) * (previous[i] - features[i]);
            nearest = std::min (nearest, distance);
        }
        const float confidence = predict (features)[0] - 0.5f;
        // Coverage plus proximity to the acceptance boundary. This score is
        // a sampling heuristic, not a calibrated probability of model error.
        return std::sqrt (nearest) + 0.25f * (1.0f - 2.0f * std::abs (confidence));
    }

    void setCapacity (int limit)
    {
        capacity = std::clamp (limit, defaultCapacity, maximumCapacity);
        if (replay.size() > static_cast<std::size_t> (capacity))
            replay.erase (replay.begin(), replay.end() - capacity);
    }

    void observe (const Graph& graph, float rate, const bench::Report& report, int steps, bool pairwise = true, bool useMessages = true)
    { observe (fingerprint (graph, rate), encode (graph, rate), report, steps, pairwise,
               useMessages ? messagesFor (graph) : Messages {}); }

    void observe (uint64_t id, const Vector& features, const bench::Report& report, int steps, bool pairwise = true, Messages messages = {})
    {
        if (report.results.empty()) return;
        if (auto existing = std::find_if (replay.begin(), replay.end(), [id](const auto& r) { return r.id == id; });
            existing != replay.end())
        {
            existing->y = targets (report);
            if (! messages.empty()) existing->messages = std::move (messages);
        }
        else
        {
            if (replay.size() >= static_cast<std::size_t> (capacity))
            {
                // Retain examples from both accepted and rejected classes.
                auto victim = std::find_if (replay.begin(), replay.end(), [&](const auto& r)
                    { return (r.y[0] > 0.5f) == (report.fails == 0); });
                replay.erase (victim == replay.end() ? replay.begin() : victim);
            }
            replay.push_back ({ id, features, targets (report), std::move (messages) });
        }
        train (steps, pairwise);
    }

    void train (int steps, bool pairwise = true)
    {
        constexpr int batchSize = 16;
        float x[batchSize][4] {}, y[batchSize][4] {};
        std::vector<int> eligible;
        std::vector<double> weights;
        int accepted = 0;
        for (const auto& r : replay) if (r.id % 5 != 0 && r.y[0] > 0.5f) ++accepted;
        for (int i = 0; i < static_cast<int> (replay.size()); ++i)
        {
            const auto& r = replay[i];
            if (r.id % 5 == 0) continue;
            const auto p = prediction (r);
            double error = 0;
            for (int k = 0; k < 4; ++k) error += std::abs (p[k] - r.y[k]);
            double balance = r.y[0] > 0.5f ? std::sqrt (double (replay.size()) / std::max (1, accepted)) : 1.0;
            weights.push_back ((0.15 + error / 4) * balance);
            eligible.push_back (i);
        }
        if (eligible.size() < 4) return;
        // Pair within the same domain, so a graph pass cannot win by
        // learning to distinguish equation features from graph features.
        std::array<std::vector<int>, 2> winners, losers;
        for (int i : eligible)
        {
            const auto& e = replay[i];
            (e.y[0] > 0.5f ? winners : losers)[e.x[3] < -0.6f].push_back (i);
        }
        std::vector<int> domains;
        for (int i = 0; i < 2; ++i)
            if (! winners[i].empty() && ! losers[i].empty()) domains.push_back (i);
        const int pairs = pairwise && ! domains.empty() ? 4 : 0;
        std::mt19937 rng (1249 + updates);
        std::discrete_distribution<int> priority (weights.begin(), weights.end());
        int indices[batchSize];
        for (int i = 0; i < batchSize; ++i) indices[i] = i;
        for (int t = 0; t < std::clamp (steps, 0, 128); ++t)
        {
            int domain = 0;
            const Record* batch[batchSize] {};
            for (int j = 0; j < batchSize; ++j)
            {
                if (pairs != 0 && j >= batchSize - 2 * pairs && j % 2 == 0)
                    domain = domains[rng() % domains.size()];
                int selected = eligible[j % 4 == 0 ? rng() % eligible.size() : priority (rng)];
                if (j >= batchSize - 2 * pairs)
                {
                    // A mixed-domain batch can still contain pairs from either domain.
                    const auto& pool = (j % 2 == 0 ? winners : losers)[domain];
                    selected = pool[rng() % pool.size()];
                }
                const auto& e = replay[selected];
                batch[j] = &e;
                const auto z = embedding (e.x, e.messages);
                std::copy (z.begin(), z.end(), x[j]);
                std::copy (e.y.begin(), e.y.end(), y[j]);
            }
            float gradient[batchSize][4] {};
            model.trainStep (x, y, indices, batchSize, 0.008f, 0, pairs, gradient);
            // Sparse message-table SGD, with derivatives from the shared
            // network. Repeated messages receive the sum of their gradients.
            for (int j = 0; j < batchSize; ++j)
            {
                const auto& row = *batch[j];
                if (row.messages.empty()) continue;
                const float scale = 1.0f / std::sqrt (float (row.messages.size()));
                for (int k = 0; k < embeddingWidth; ++k)
                {
                    if (std::abs (x[j][k]) >= 2) continue;
                    const float activation = x[j][k] - row.x[k];
                    const float step = 0.12f * gradient[j][k] * scale * (1 - activation * activation);
                    for (const auto m : row.messages)
                        embeddings[m][k] = std::clamp (embeddings[m][k] - step, -2.0f, 2.0f);
                }
            }
            ++updates;
        }
    }

    bool validatedRanking (bool equations = false) const
    {
        std::vector<std::pair<float, bool>> examples;
        int accepted = 0;
        for (const auto& row : replay)
            if (row.id % 5 == 0 && (row.x[3] < -0.6f) == equations)
            {
                const bool pass = row.y[0] > 0.5f;
                examples.emplace_back (priority (embedding (row.x, row.messages)), pass);
                accepted += int (pass);
            }
        const auto n = examples.size();
        if (n < 12 || accepted == 0 || accepted == static_cast<int> (n)) return false;
        std::stable_sort (examples.begin(), examples.end(), [](auto a, auto b) { return a.first > b.first; });
        const auto slots = n / 2;
        const auto found = std::count_if (examples.begin(), examples.begin() + slots, [](auto v) { return v.second; });
        const double expected = double (accepted) * slots / n;
        return double (found) >= expected + 1.0;
    }

    std::pair<int, float> validation() const
    {
        int count = 0; float total = 0;
        for (const auto& r : replay)
            if (r.id % 5 == 0)
            {
                const auto output = prediction (r);
                for (std::size_t i = 0; i < output.size(); ++i)
                    total += std::abs (output[i] - r.y[i]);
                ++count;
            }
        return { count, count > 0 ? total / (4 * count) : 0.0f };
    }

    std::string serialize() const
    {
        std::ostringstream o;
        o.imbue (std::locale::classic());
        const bool learnedMessages = std::any_of (replay.begin(), replay.end(), [](const auto& r) { return ! r.messages.empty(); })
            || std::any_of (embeddings.begin(), embeddings.end(), [](const auto& entry)
                           { return std::any_of (entry.begin(), entry.end(), [](float value) { return value != 0; }); });
        o << std::setprecision (9) << "OpenGridLabNeural " << (learnedMessages ? 3 : 2) << ' '  << updates << ' ' << model.adamT << ' ' << replay.size() << ' ' << capacity << '\n';
        for (const auto* bank : { &model.W, &model.m, &model.v })
            for (int l = 0; l <= model.layers; ++l)
                for (int i = 0; i < model.nW (l) + model.width (l + 1); ++i) o << (*bank)[l][i] << ' ';
        o << '\n';
        if (learnedMessages)
        {
            for (const auto& entry : embeddings) for (float value : entry) o << value << ' ';
            o << '\n';
        }
        for (const auto& row : replay)
        {
            o << row.id;
            for (float x : row.x) o << ' ' << x;
            for (float y : row.y) o << ' ' << y;
            if (learnedMessages)
            {
                o << ' ' << row.messages.size();
                for (auto m : row.messages) o << ' ' << m;
            }
            o << '\n';
        }
        return o.str();
    }

    bool restore (const std::string& text)
    {
        std::istringstream in (text);
        in.imbue (std::locale::classic());
        Neural fresh;
        std::string tag;
        int version = 0, count = 0;
        if (!(in >> tag >> version >> fresh.updates >> fresh.model.adamT >> count)
            || tag != "OpenGridLabNeural" || (version < 1 || version > 3) || count < 0 || count > maximumCapacity
            || fresh.updates < 0 || fresh.updates > 100000000 || fresh.model.adamT != fresh.updates) return false;
        if (version >= 2 && (!(in >> fresh.capacity) || fresh.capacity < defaultCapacity || fresh.capacity > maximumCapacity)) return false;
        if (count > fresh.capacity) return false;
        const auto read = [&](float& f) { return bool (in >> f) && std::isfinite (f) && std::abs (f) <= 1000; };
        for (auto* bank : { &fresh.model.W, &fresh.model.m, &fresh.model.v })
            for (int l = 0; l <= fresh.model.layers; ++l)
                for (int i = 0; i < fresh.model.nW (l) + fresh.model.width (l + 1); ++i)
                    if (! read ((*bank)[l][i]) || (bank == &fresh.model.v && (*bank)[l][i] < 0)) return false;
        if (version == 3)
            for (auto& entry : fresh.embeddings)
                for (auto& value : entry) if (! read (value) || std::abs (value) > 2) return false;
        for (int i = 0; i < count; ++i)
        {
            Record row {};
            if (!(in >> row.id)) return false;
            for (auto& f : row.x) if (! read (f) || std::abs (f) > 1) return false;
            for (auto& f : row.y) if (! read (f) || f < 0 || f > 1) return false;
            if (version == 3)
            {
                int n = 0;
                if (!(in >> n) || n < 0 || n > maxMessages) return false;
                for (int j = 0; j < n; ++j)
                {
                    int m = 0;
                    if (!(in >> m) || m < 0 || m >= buckets) return false;
                    row.messages.push_back (uint16_t (m));
                }
            }
            fresh.replay.push_back (std::move (row));
        }
        *this = std::move (fresh);
        return true;
    }
};
}
