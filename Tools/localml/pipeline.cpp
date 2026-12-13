// Local training pipeline for every SGLocalML task (onset, tempo, downbeat, pitch, tone/noise). Runs offline / in
// the background, never on the audio thread. Sources:
//   MIDI-aligned renders (exact labels), controlled DSP transformations (gain, tilt, noise, room, offset; weight 0.8),
//   user corrections (LocalML store, confidence-weighted), DSP teacher labels on unlabelled real audio (weight 0.2),
//   annotated real recordings (CSV "seconds" per line next to the audio: name.f32 + name.onsets.txt).
// Each task is trained, calibrated and gated (deploy only with enough real validation rows that beat DSP).
//   g++ -std=c++20 -O2 -I Source/Core Tools/localml/pipeline.cpp Source/Core/SGStretch.cpp -o pipeline
//   ./pipeline <renders> [userStoreDir] [real.f32:stereo ...]
#include "SGStretch.h"
#include "SGLocalML.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace sg; using namespace sg::ml;
struct R { uint32_t s; float u() { s = s * 1664525u + 1013904223u; return (float) (s >> 8) / 16777216.0f; } float r (float a, float b) { return a + (b - a) * u(); } };
static float dspPitch (const float* x, int n, float sr)       // the classical teacher: autocorrelation peak 60..1000 Hz
{
    double best = -1; int bl = 0;
    for (int L = (int) (sr / 1000); L < (int) (sr / 60) && L * 2 < n; ++L) { double s = 0; for (int i = 0; i + L < n; i += 2) s += x[i] * x[i + L]; if (s > best) { best = s; bl = L; } }
    return bl > 0 ? sr / bl : 0.0f;
}
int main (int argc, char** argv)
{
    const int renders = argc > 1 ? atoi (argv[1]) : 120;
    const float sr = 44100.0f;
    std::vector<data::Row> rows;
    R rng { 11 };
    int nTransform = 0;
    for (int c = 0; c < renders; ++c)
    {
        // a "MIDI file": tempo, 4/4, drums (kick 1 + 3, snare 2 + 4, hats on 8ths), a monophonic bass / lead line
        const double bpm = rng.r (75, 165), beat = 60.0 / bpm * sr; const int bars = 4;
        const int len = (int) (beat * 4 * bars + sr * 0.5);
        std::vector<float> x ((size_t) len, 0.0f); std::vector<double> truthOn;
        struct Note { double t; float f; double dur; };
        std::vector<Note> notes;
        for (int b = 0; b < bars * 4; ++b)
        {
            const double t = b * beat + 0.05 * sr;
            const bool kick = (b % 4 == 0) || (b % 4 == 2 && rng.u() < 0.7f), snare = b % 4 == 1 || b % 4 == 3;
            for (int h = 0; h < 2; ++h) { const double th = t + h * beat * 0.5; truthOn.push_back (th);
                for (int n = 0; n < (int) (0.04 * sr) && th + n < len; ++n) x[(size_t) (th + n)] += 0.08f * rng.r (-1, 1) * std::exp (-n / (0.01f * sr)); }
            if (kick) for (int n = 0; n < (int) (0.3 * sr) && t + n < len; ++n) x[(size_t) (t + n)] += (b % 4 == 0 ? 0.7f : 0.45f) * std::sin (6.283f * (55.0f + 60.0f * std::exp (-n / (0.02f * sr))) * n / sr) * std::exp (-n / (0.12f * sr));
            if (snare) for (int n = 0; n < (int) (0.2 * sr) && t + n < len; ++n) x[(size_t) (t + n)] += 0.35f * rng.r (-1, 1) * std::exp (-n / (0.05f * sr));
            if (rng.u() < 0.7f) notes.push_back ({ t, 55.0f * std::pow (2.0f, std::floor (rng.r (0, 24)) / 12.0f), beat * rng.r (0.4f, 1.0f) });
        }
        for (auto& nt : notes) { double ph = 0; for (int n = 0; n < (int) nt.dur && nt.t + n < len; ++n) { ph += 6.283 * nt.f / sr; float y = 0; for (int k = 1; k < 6; ++k) y += std::sin ((float) ph * k) / k; x[(size_t) (nt.t + n)] += 0.25f * y * std::min (1.0f, n / (0.005f * sr)) * std::exp (-n / (0.3f * sr)); } }
        // controlled DSP transformation (half the renders): gain, tilt, noise, short room, time offset
        const bool tf = rng.u() < 0.5f;
        if (tf)
        {
            ++nTransform; const float g = rng.r (0.3f, 1.2f), tilt = rng.r (-0.6f, 0.6f), noise = std::pow (10.0f, rng.r (-70, -35) / 20.0f);
            float lp = 0; std::vector<float> y = x;
            for (int n = 0; n < len; ++n) { lp += (x[(size_t) n] - lp) * 0.2f; y[(size_t) n] = g * (x[(size_t) n] + tilt * (x[(size_t) n] - lp)) + noise * rng.r (-1, 1); if (n > 1500) y[(size_t) n] += 0.25f * y[(size_t) n - 1500]; }
            x.swap (y);
        }
        const auto origin = tf ? data::Origin::Transform : data::Origin::MidiRender;
        const float w = data::originWeight (origin);
        const uint64_t src = 1000 + (uint64_t) c;
        auto A = stretch::Analysis::analyze (x.data(), x.data(), len, sr, nullptr, 60, false);
        // onset rows: DSP candidates labelled by the MIDI truth
        for (size_t i = 0; i < A->onsets.size(); ++i)
        {
            data::Row r; r.task = data::Task::Onset; r.origin = origin; r.source = src; r.w = w; r.x.resize (kOnsetFeatures);
            onsetFeatures (x.data(), len, A->onsets[i], sr, A->onsetStrength[i], r.x.data());
            r.y = 0; for (double t : truthOn) if (std::abs (t - A->onsets[i]) < 0.03 * sr) r.y = 1;
            rows.push_back (r);
        }
        // tempo rows: DSP tempo and its half / double, labelled by the true tempo
        for (double m : { 1.0, 0.5, 2.0 })
        {
            const double cand = A->beat.bpm * m; if (cand < 40 || cand > 300) continue;
            data::Row r; r.task = data::Task::Tempo; r.origin = origin; r.source = src; r.w = w;
            r.x = features::tempo (A->onsets, sr, cand); r.x.push_back (m == 1.0 ? 1.0f : 0.0f); r.y = std::abs (cand / bpm - 1.0) < 0.03 ? 1.0f : 0.0f; rows.push_back (r);
        }
        // downbeat rows: every true beat, label 1 on beat 1 of a bar
        for (int b = 0; b < bars * 4 - 1; ++b)
        {
            data::Row r; r.task = data::Task::Downbeat; r.origin = origin; r.source = src; r.w = w;
            r.x = features::downbeat (x.data(), len, b * beat + 0.05 * sr, beat, sr); r.y = b % 4 == 0 ? 1.0f : 0.0f; rows.push_back (r);
        }
        // pitch rows: the DSP f0 of each note and its octave neighbours, labelled by the MIDI pitch
        for (auto& nt : notes)
        {
            const int a = (int) nt.t + (int) (0.06 * sr), n = 2048; if (a + n >= len) continue;
            const float f = dspPitch (x.data() + a, n, sr); if (f <= 0) continue;
            for (float m : { 1.0f, 0.5f, 2.0f })
            {
                data::Row r; r.task = data::Task::Pitch; r.origin = origin; r.source = src; r.w = w;
                r.x = features::pitch (x.data() + a, n, sr, f * m); r.x.push_back (m == 1.0f ? 1.0f : 0.0f); r.y = std::abs (std::log2 (f * m / nt.f)) < 0.04f ? 1.0f : 0.0f; rows.push_back (r);
            }
        }
        // tone / noise rows: frames of a pure note render vs a pure noise render (separate sources)
        for (int k = 0; k < 6; ++k)
        {
            std::vector<float> fr (1024); const float f0 = rng.r (60, 900), nz = rng.u();
            for (int n = 0; n < 1024; ++n) fr[(size_t) n] = std::sin (6.283f * f0 * n / sr) * (1 - nz) + nz * rng.r (-1, 1);
            data::Row r; r.task = data::Task::ToneNoise; r.origin = origin; r.source = src; r.w = w; r.x = features::toneNoise (fr.data(), 1024); r.y = nz < 0.4f ? 1.0f : 0.0f; rows.push_back (r);
        }
    }
    // user corrections (real, confidence-weighted)
    int nUser = 0;
    if (argc > 2) { learn::storePath() = argv[2]; for (auto& u : learn::loadRows()) { data::Row r; r.task = data::Task::Onset; r.origin = u.w >= 0.99f ? data::Origin::UserAdded : data::Origin::UserDeleted; r.source = 7; r.x.assign (u.f, u.f + kOnsetFeatures); r.y = u.y; r.w = u.w; rows.push_back (r); ++nUser; } }
    // DSP teacher labels on unlabelled real audio (weak, training only)
    int nTeacher = 0;
    for (int a = 3; a < argc; ++a)
    {
        std::string spec = argv[a]; const auto cc = spec.find (':'); const bool st = spec.substr (cc + 1) == "stereo";
        FILE* f = fopen (spec.substr (0, cc).c_str(), "rb"); if (! f) continue;
        std::vector<float> v; float b[4096]; size_t k; while ((k = fread (b, 4, 4096, f)) > 0) v.insert (v.end(), b, b + k); fclose (f);
        std::vector<float> m; for (size_t i = 0; i + (st ? 1 : 0) < v.size(); i += st ? 2 : 1) m.push_back (st ? 0.5f * (v[i] + v[i + 1]) : v[i]);
        auto A = stretch::Analysis::analyze (m.data(), m.data(), (int) m.size(), sr, nullptr, 60, false);
        const double per = A->beat.period / 4, fb = A->beat.firstBeat;
        for (size_t i = 0; i < A->onsets.size(); ++i)
        {
            const double p = A->onsets[i]; if (per <= 1) break;
            data::Row r; r.task = data::Task::Onset; r.origin = data::Origin::Teacher; r.source = 50000 + (uint64_t) a; r.w = data::originWeight (r.origin);
            r.x.resize (kOnsetFeatures); onsetFeatures (m.data(), (int) m.size(), p, sr, A->onsetStrength[i], r.x.data());
            r.y = std::abs (p - (fb + std::round ((p - fb) / per) * per)) < 0.012 * sr ? 1.0f : 0.0f; rows.push_back (r); ++nTeacher;
        }
    }
    std::printf ("dataset: %zu rows (%d renders, %d transformed, %d user corrections, %d teacher rows)\n", rows.size(), renders, nTransform, nUser, nTeacher);
    // baselines = the classical DSP decision on each row
    auto baseOnset = [] (const data::Row&) { return true; };                                   // DSP keeps every candidate
    auto baseFirst = [] (const data::Row& r) { return r.x.back() > 0.5f; };                    // the DSP's own estimate (not its half / double)
    auto baseDown = [] (const data::Row& r) { return r.x[0] > 3.0f; };                         // low-band rise
    auto baseTone = [] (const data::Row& r) { return r.x[3] > 0.5f; };                         // periodicity
    const std::function<bool (const data::Row&)> bases[] { baseOnset, baseFirst, baseDown, baseFirst, baseTone };
    for (int t = 0; t < (int) data::Task::Count; ++t)
    {
        Model m; const auto rep = train::run (rows, (data::Task) t, bases[t], m);
        std::printf ("%-10s train %5d  val %4d (real %3d)  hard %4d  F1 %.3f vs DSP %.3f  calib err %.2f %%  -> %s\n",
                     data::taskName ((data::Task) t), rep.train, rep.val, rep.valReal, rep.hard, rep.f1, rep.f1Baseline, 100 * rep.ece, rep.why.c_str());
    }
}
