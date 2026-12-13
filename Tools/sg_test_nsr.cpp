// Spectra Grid - noise-to-signal bench (v16.3): every module's inharmonic residual (aliasing + noise + spurs) relative to the
// total, AES17-style 20 Hz - 20 kHz band (the full band to 24 kHz is shown in brackets). Kaiser (beta 20) window, double FFT,
// +-12 bins around every harmonic excluded. Generators: notes C2 C4 C6 C7. Effects / filters: 1234.5 Hz and 5432.1 Hz sines.
// Build (from Source):  g++ -std=c++20 -O2 -pthread -I Core ../Tools/sg_test_nsr.cpp <core objects> -o nsr
// Run: ./nsr            all modules        ./nsr saw         one module        ./nsr q:distortion:2   quality 2 (Ultra 8x)
#include "SGEngine.h"
#include <cstdio>
#include <complex>
#include <map>
#include <set>
#include <cstring>
using namespace sg;
using cd = std::complex<double>;

static void fft (std::vector<cd>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * 3.14159265358979323846 / (double) len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                const cd w = std::polar (1.0, ang * (double) k);
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
    }
}
static double besselI0 (double x) { double s = 1, t = 1; for (int k = 1; k < 200; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-20 * s) break; } return s; }

static constexpr int N = 1 << 17;
static constexpr double SR = 48000.0;

struct Result { double nsrDb = 0, nsrFull = 0; double f0 = 0; double level = 0; bool silent = false; };

// residual outside +-12 bins of every harmonic of f0 (after refining f0 on the spectrum)
static Result analyse (const std::vector<float>& x, double f0nom)
{
    static std::vector<double> win;
    if (win.empty()) { win.resize (N); const double b = 20.0, i0b = besselI0 (b); for (int n = 0; n < N; ++n) { const double r = 2.0 * n / (N - 1) - 1.0; win[(size_t) n] = besselI0 (b * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0b; } }
    std::vector<cd> a ((size_t) N);
    double mean = 0; for (float v : x) mean += v; mean /= N;
    double ms = 0;
    for (int n = 0; n < N; ++n) { a[(size_t) n] = (double) x[(size_t) n] * win[(size_t) n]; ms += (double) x[(size_t) n] * x[(size_t) n]; }
    Result r; r.level = std::sqrt (ms / N);
    if (r.level < 1e-6) { r.silent = true; return r; }
    fft (a);
    std::vector<double> P ((size_t) N / 2 + 1);
    for (int k = 0; k <= N / 2; ++k) P[(size_t) k] = std::norm (a[(size_t) k]);
    const double binHz = SR / N;
    auto peakNear = [&] (double fHz, double& outHz) -> double
    {
        const int c = (int) std::lround (fHz / binHz);
        int best = -1; double bp = 0;
        for (int k = std::max (1, c - 4); k <= std::min (N / 2 - 1, c + 4); ++k) if (P[(size_t) k] > bp) { bp = P[(size_t) k]; best = k; }
        if (best < 1) { outHz = fHz; return 0; }
        const double l = std::log (P[(size_t) best - 1] + 1e-300), m = std::log (P[(size_t) best] + 1e-300), rr = std::log (P[(size_t) best + 1] + 1e-300);
        const double d = 0.5 * (l - rr) / (l - 2 * m + rr);
        outHz = ((double) best + (std::isfinite (d) ? d : 0.0)) * binHz;
        return bp;
    };
    double total = 0; for (double p : P) total += p;
    double f0 = f0nom, f1;
    peakNear (f0nom, f1); if (std::abs (f1 - f0nom) < 3 * binHz) f0 = f1;
    // refine with the highest strong harmonic below 64
    for (int h = std::min (64, (int) (SR * 0.45 / f0)); h >= 2; --h)
    {
        double fh; const double p = peakNear (h * f0, fh);
        if (p > total * 1e-6) { f0 = fh / h; break; }
    }
    r.f0 = f0;
    std::vector<char> mask ((size_t) N / 2 + 1, 0);
    for (int h = 0; h * f0 < SR * 0.5 + 20 * binHz; ++h)
    {
        const int c = (int) std::lround (h * f0 / binHz);
        for (int k = std::max (0, c - 12); k <= std::min (N / 2, c + 12); ++k) mask[(size_t) k] = 1;
    }
    double res = 0; for (int k = 0; k <= N / 2; ++k) if (! mask[(size_t) k]) res += P[(size_t) k];
    if (std::getenv ("NSR_PEAKS"))
    {
        std::vector<std::pair<double, int>> pk;
        for (int k = 2; k < N / 2 - 1; ++k) if (! mask[(size_t) k] && P[(size_t) k] > P[(size_t) k - 1] && P[(size_t) k] >= P[(size_t) k + 1]) pk.push_back ({ P[(size_t) k], k });
        std::sort (pk.rbegin(), pk.rend());
        for (int i = 0; i < std::min<int> (6, (int) pk.size()); ++i) std::printf ("     residual peak %8.1f Hz  %7.1f dB\n", pk[(size_t) i].second * binHz, 10 * std::log10 (pk[(size_t) i].first / total));
    }
    r.nsrFull = 10.0 * std::log10 (std::max (res, 1e-300) / total);
    // AES17 measurement band: residual counted from 20 Hz to 20 kHz (total = everything)
    double resA = 0; for (int k = 0; k <= N / 2; ++k) { const double fq = k * binHz; if (! mask[(size_t) k] && fq >= 20.0 && fq <= 20000.0) resA += P[(size_t) k]; }
    r.nsrDb = 10.0 * std::log10 (std::max (resA, 1e-300) / total);
    return r;
}

// render a module: generator (MIDI note) or effect (host input sine)
static std::vector<float> render (const std::string& type, bool effect, int note, double fin, double warmSec,
                                  const std::map<std::string, float>& set)
{
    Engine e (1); e.prepare (SR, 256);
    Patch p; p.settings.threads = 1;
    auto* m = p.add (type, 300, 0);
    auto* o = p.add ("audio_out", 600, 0);
    for (auto& [k, v] : set) for (int i = 0; i < m->node->numParams(); ++i) if (m->node->spec.params[(size_t) i].name == k) m->node->setParam (i, v);
    m->node->snapSmoothing();
    int outPort = 0; for (int i = 0; i < (int) m->node->spec.outs.size(); ++i) if (m->node->spec.outs[(size_t) i].type == SigType::Audio) { outPort = i; break; }
    p.connect (m->id, outPort, o->id, 0);
    if (effect)
    {
        auto* in = p.add ("audio_in", 0, 0);
        int ip = 0; for (int i = 0; i < (int) m->node->spec.ins.size(); ++i) if (m->node->spec.ins[(size_t) i].type == SigType::Audio) { ip = i; break; }
        p.connect (in->id, 0, m->id, ip);
    }
    e.rebuild (p);
    std::vector<float> L (256), R (256), I (256), Z (256, 0.0f);
    float* outs[2] = { L.data(), R.data() };
    const float* ins[2] = { I.data(), I.data() };
    const float* side[2] = { Z.data(), Z.data() };
    MidiEv on { 0, 0x90, (uint8_t) note, 100 };
    const int warm = (int) (warmSec * SR);
    std::vector<float> cap; cap.reserve (N);
    long long n = 0;
    for (int b = 0; (int) cap.size() < N && b < 200000; ++b)
    {
        for (int i = 0; i < 256; ++i, ++n) I[(size_t) i] = effect ? (float) (0.5 * std::sin (2.0 * 3.14159265358979323846 * fin * (double) n / SR)) : 0.0f;
        e.process (outs, 2, ins, 2, side, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0);      // a held note keeps the voice alive
        for (int i = 0; i < 256; ++i) if (n - 256 + i >= warm && (int) cap.size() < N) cap.push_back (L[(size_t) i]);
    }
    return cap;
}

int main (int argc, char** argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (only.rfind ("q:", 0) == 0)
    {
        // q:<module>:<quality index>
        const auto id = only.substr (2, only.find (':', 2) - 2); const float qv = std::stof (only.substr (only.rfind (':') + 1));
        for (double f : { 1234.5, 5432.1 })
        {
            auto x = render (id, true, 60, f, 10.0, { { "Quality", qv } });
            const auto r = analyse (x, f);
            std::printf ("%-12s quality %.0f  %7.1f Hz: %7.1f dB (20 kHz band)  %7.1f dB (to 24 kHz)\n", id.c_str(), qv, f, r.nsrDb, r.nsrFull);
        }
        return 0;
    }
    if (only == "selftest")
    {
        std::vector<float> x (N), y (N);
        const double f = 1234.567;
        double ph = 0;
        for (int n = 0; n < N; ++n) { x[(size_t) n] = (float) (0.5 * std::sin (2 * 3.14159265358979323846 * f * n / SR)); ph += f / SR; ph -= std::floor (ph); y[(size_t) n] = (float) (2 * ph - 1); }
        std::printf ("float sine: %.1f dB (bench floor)\nnaive saw: %.1f dB (must be bad)\n", analyse (x, f).nsrDb, analyse (y, f).nsrDb);
        return 0;
    }
    const auto& all = Registry::get().all();
    // (Engine registers the modules on first use)
    { Engine tmp (1); }
    struct Row { std::string id, name, cat, kind; double worst = 0; std::string detail; bool silent = true; };
    std::vector<Row> rows;
    for (auto& t : Registry::get().all())
    {
        const auto& s = t->spec;
        if (! only.empty() && s.id != only) continue;
        bool hasAudioOut = false; for (auto& o : s.outs) hasAudioOut |= o.type == SigType::Audio;
        if (! hasAudioOut || s.cat == Category::IO || s.isSink || s.midiNode) continue;
        bool hasAudioIn = false, hasNotePitch = false;
        for (auto& i : s.ins) { hasAudioIn |= i.type == SigType::Audio; hasNotePitch |= i.def == DefSrc::NotePitch; }
        static const std::set<std::string> gens { "spectral_osc", "additive", "wavetable", "resynth", "granular", "sampler", "karplus", "modal", "script" };
        const bool effect = hasAudioIn && s.cat != Category::Osc && ! gens.count (s.id);
        (void) hasNotePitch;
        Row row { s.id, s.name, std::to_string ((int) s.cat), effect ? "fx" : "gen" };
        // intended sidebands / noise / content: not a noise-floor question
        static const std::set<std::string> intended { "chorus", "flanger", "phaser", "tremolo", "trance_gate", "freq_shift", "am", "ringmod",
            "bitcrush", "noise", "granular", "sampler", "resynth", "supersaw", "vocoder", "meta_mod", "cpp_code", "script", "mseg", "ad", "vca" };
        if (intended.count (s.id)) { std::printf ("%-18s %-4s  n/a (intended inharmonic / needs a modulator)\n", s.id.c_str(), row.kind.c_str()); continue; }
        static const std::set<std::string> physical { "karplus", "modal", "resonator", "crossmod", "macro_osc" };
        if (physical.count (s.id) && only.empty())
        {
            std::printf ("%-18s %-4s  n/a (inharmonic partials by design: string / body stretch, cross-FM pitch shift, detuned VA)\n", s.id.c_str(), row.kind.c_str());
            continue;
        }
        // neutral settings for the measurement: modulation and detune off
        static const std::map<std::string, std::map<std::string, float>> cfg {
            { "delay", { { "Mod Depth", 0.0f } } }, { "reverb", { { "Modulation", 0.0f } } },
            { "macro_osc", { { "Harmonics", 0.0f } } }, { "crossmod", { { "Ratio B", 2.0f } } }, { "complex_osc", { { "Drift", 0.0f }, { "LPG", 0.0f } } }, { "phase_dist", { { "Quality", std::getenv ("PDQ") ? std::atof (std::getenv ("PDQ")) : 2.0 } } },
            { "vector_synth", { { "Vector Env", 0.0f }, { "A Semi", 0.0f }, { "B Semi", 0.0f }, { "C Semi", 0.0f }, { "D Semi", 0.0f } } } };
        const std::map<std::string, float> none;
        const auto& set = cfg.count (s.id) ? cfg.at (s.id) : none;
        row.worst = -400;
        if (effect)
        {
            for (double f : { 1234.5, 5432.1 })
            {
                auto x = render (s.id, true, 60, f, std::getenv ("NSR_WARM") ? std::atof (std::getenv ("NSR_WARM")) : 10.0, set);
                auto r = analyse (x, f);
                if (r.silent) { row.detail += " " + std::to_string ((int) f) + "Hz:silent"; continue; }
                row.silent = false;
                char b[64]; std::snprintf (b, sizeof b, " %dHz:%.0f(%.0f)", (int) f, r.nsrDb, r.nsrFull); row.detail += b;
                row.worst = std::max (row.worst, r.nsrDb);
            }
        }
        else
        {
            for (int note : { 36, 60, 84, 96 })
            {
                auto x = render (s.id, false, note, 0, 0.5, set);
                const double f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);
                auto r = analyse (x, f0);
                if (r.silent) { row.detail += " n" + std::to_string (note) + ":silent"; continue; }
                row.silent = false;
                char b[64]; std::snprintf (b, sizeof b, " n%d:%.0f(%.0f)", note, r.nsrDb, r.nsrFull); row.detail += b;
                row.worst = std::max (row.worst, r.nsrDb);
            }
        }
        rows.push_back (row);
        std::printf ("%-18s %-4s worst %7.1f dB |%s\n", s.id.c_str(), row.kind.c_str(), row.silent ? 0.0 : row.worst, row.detail.c_str());
        std::fflush (stdout);
    }
    (void) all;
    return 0;
}
