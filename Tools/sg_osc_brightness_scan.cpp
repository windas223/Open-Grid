#include "SGEngine.h"
#include "SGBench.h"
#include <cstdio>
#include <map>
using namespace sg;
// per-note high-frequency fidelity: harmonic levels (relative to H1) vs the same harmonic index at a low reference note
int main (int argc, char** argv)
{
    Engine eng; (void) eng;
    auto& R = Registry::get();
    std::vector<std::string> ids;
    if (argc > 1) for (int i = 1; i < argc; ++i) ids.push_back (argv[i]);
    else for (auto& t : R.all()) if ((getenv ("SPEC") ? t->spec.cat == Category::Spectral : t->spec.cat == Category::Osc) && ! t->spec.hidden) ids.push_back (t->spec.id);
    const float sr = (float) (getenv ("SR") ? atof (getenv ("SR")) : 48000.0);
    const int N = 16384;
    for (auto& id : ids)
    {
        auto meas = [&] (int note, std::vector<double>& hdb, double& f0)
        {
            auto n = R.create (id); if (! n) return false;
            if (getenv ("DRAWN"))
            {
                auto* dt = dynamic_cast<DrawnWaveTarget*> (n.get());
                if (dt == nullptr) return false;
                std::vector<float> cyc (512); for (int i = 0; i < 512; ++i) cyc[(size_t) i] = 1.0f - 2.0f * (float) i / 512.0f;
                dt->setDrawnCycle (cyc);
                for (int i = 0; i < n->numParams(); ++i) if (n->spec.params[(size_t) i].name == "Wave Source" || n->spec.params[(size_t) i].name == "Source") n->setParam (i, 1.0f);
            }
            bench::detail::Rig r (std::move (n), sr); r.setNote ((float) note); r.n->noteOn (0, r.vi);
            r.render (6000 + N, {});
            auto P = bench::detail::power (r.L, 6000, N);
            f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);
            const double bin = sr / (double) N;
            hdb.clear();
            for (int k = 1; k * f0 < sr * 0.5 - 4 * bin; ++k)
            {
                const int c = (int) std::lround (k * f0 / bin); double s = 0;
                for (int d = -3; d <= 3; ++d) if (c + d > 0 && c + d <= N / 2) s += P[(size_t) (c + d)];
                hdb.push_back (10.0 * std::log10 (s + 1e-30));
            }
            if (hdb.empty()) return false;
            const double h1 = hdb[0]; for (auto& v : hdb) v -= h1;
            return true;
        };
        std::vector<double> ref; double f0r;
        if (! meas (33, ref, f0r)) continue;
        printf ("%-16s", id.c_str());
        std::string bad; double worst = 0; int worstNote = 0; double topMin = 1.0;
        for (int note = 36; note <= 108; ++note)
        {
            std::vector<double> h; double f0;
            if (! meas (note, h, f0)) continue;
            double sum = 0, sref = 0; int cnt = 0; double top = 0;
            for (int k = 2; k <= (int) h.size(); ++k)
            {
                const double f = k * f0;
                if (k <= (int) ref.size() && ref[(size_t) k - 1] > -70.0 && h[(size_t) k - 1] > ref[(size_t) k - 1] - 30.0) top = f;
                if (f < 5000.0 || f > 0.95 * sr * 0.5 || k > (int) ref.size()) continue;
                if (ref[(size_t) k - 1] < -70.0) continue;
                sum += std::pow (10.0, h[(size_t) k - 1] / 10.0); sref += std::pow (10.0, ref[(size_t) k - 1] / 10.0); ++cnt;
            }
            if (cnt > 0) sum = 10.0 * std::log10 ((sum + 1e-30) / (sref + 1e-30)) * cnt;
            if (note >= 60 && note <= 100) topMin = std::min (topMin, top / (sr * 0.5));
            if (cnt == 0) continue;
            const double dev = sum / cnt;
            if (dev < worst) { worst = dev; worstNote = note; }
            if (dev < -1.5) { char b[32]; snprintf (b, 32, " %d:%.1f", note, dev); bad += b; }
        }
        printf (" worst HF %.2f dB @%d, lowest top partial (notes 60-100) %.0f%% of Nyquist |%s\n", worst, worstNote, topMin * 100, bad.c_str());
    }
}
