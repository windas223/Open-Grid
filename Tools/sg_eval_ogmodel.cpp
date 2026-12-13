// v29.29 OG Model fidelity bench: the same corpus and metrics as sg_eval_resynth (Spectra X), rebuilt by the shared
// OG Model (analysis + Player) at the original pitch; also re-pitch / freeze sanity and CPU.
#define main resynth_main
#include "sg_eval_resynth.cpp"
#undef main
#include "SGModel.h"
#include <chrono>
static Sig renderOG (const ogmodel::Model& m, double secs, float rho, double advance, ogmodel::Settings st = {})
{
    ogmodel::Player p; p.start (m, 0.0, 1); st.rho = rho;
    Sig y; float l[64], r[64];
    for (int i = 0; i < (int) (secs * sr) / 64; ++i) { p.render (m, st, l, r, 64, advance, sr); for (int t = 0; t < 64; ++t) y.push_back (0.5f * (l[t] + r[t])); }
    return y;
}
int main (int argc, char**)
{
    auto items = corpus();
    double tl = 0, ts = 0, ta = 0, tr = 0; int nn = 0;
    const bool noTr = argc > 1;
    std::printf ("%-24s %-9s %10s %8s %8s %6s\n", "sound", "kind", "LSD (dB)", "SpecConv", "partials", "onsets");
    for (auto& it : items)
    {
        auto t0 = std::chrono::steady_clock::now();
        auto m = ogmodel::analyse (it.s.data(), it.s.data(), (int) it.s.size(), sr);
        ta += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        ogmodel::Settings st; if (noTr) st.transients = 0; if (std::getenv ("NOBW")) st.noisiness = 0;
        t0 = std::chrono::steady_clock::now();
        auto y = renderOG (*m, (double) it.s.size() / sr, 1.0f, 1.0, st);
        tr += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        const auto s = compare (it.s, y);
        tl += s.lsd; ts += s.sc; ++nn;
        std::printf ("%-24s %-9s %10.2f %8.3f %8zu %6zu  noise %s %.1f%%\n", it.name.c_str(), it.kind.c_str(), s.lsd, s.sc, m->tracks.size(), m->onsets.size(), m->noiseless ? "OFF" : "on", 100.0 * m->noiseShare);
    }
    std::printf ("%-24s %-9s %10.2f %8.3f\n", "MEAN", "", tl / nn, ts / nn);
    std::printf ("analysis %.2f s for %d x 1.6 s; playback %.1f %% of one core per voice\n", ta, nn, 100.0 * tr / (nn * 1.6));
}
