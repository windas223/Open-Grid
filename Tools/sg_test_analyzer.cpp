// v45: Signal Analyzer - loudness (EBU test), true peak, correlation, doctor (response, latency, THD, dynamics)
#include "SGAnalyzer.h"
#include <cstdio>
#include <functional>

using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

struct Rig
{
    std::unique_ptr<Node> n; SignalAnalyzerNode* a; float sr = 48000.0f; int B = 256;
    std::vector<float> ib = std::vector<float> (4 * 256), ob = std::vector<float> (8 * 256);
    Rig() { n = Registry::get().create ("signal_analyzer"); a = dynamic_cast<SignalAnalyzerNode*> (n.get()); n->prepare (sr); }
    void set (const char* nm, float v) { for (int i = 0; i < n->numParams(); ++i) if (n->spec.params[(size_t) i].name == nm) n->setParam (i, v); }
    // in(t) -> L/R; device(test sample) -> return
    void run (int samples, const std::function<void (int64_t, float&, float&)>& in, const std::function<float (float)>& device = {})
    {
        const float* ip[4] { ib.data(), ib.data() + 256, ib.data() + 512, ib.data() + 768 };
        float* op[8]; for (int k = 0; k < 8; ++k) op[k] = ob.data() + k * 256;
        std::vector<float> lastTest (256, 0.0f);
        for (int pos = 0; pos < samples; pos += B)
        {
            for (int i = 0; i < B; ++i)
            {
                float l = 0, r = 0; if (in) in (t + i, l, r);
                ib[(size_t) i] = l; ib[256 + (size_t) i] = r;
                const float ret = device ? device (lastTest[(size_t) i]) : 0.0f;  // the device sees the previous block's test signal (1 block latency)
                ib[512 + (size_t) i] = ret; ib[768 + (size_t) i] = ret;
            }
            GlobalInfo gi; n->beginBlock (gi);
            Ctx c; c.n = B; c.sr = sr; c.perVoice = false;
            n->process (c, ip, op);
            std::copy (ob.begin() + 512, ob.begin() + 768, lastTest.begin());
            t += B;
        }
    }
    int64_t t = 0;
};

int main()
{
    const double tw = 6.283185307179586;
    {
        // EBU Tech 3341 case 1: 1 kHz sine, -23 dBFS peak in both channels = -23.0 LUFS
        Rig r; const float a = std::pow (10.0f, -23.0f / 20.0f);
        r.run (48000 * 12, [&] (int64_t t, float& l, float& rr) { l = rr = a * (float) std::sin (tw * 1000.0 * (double) t / 48000.0); });
        const float I = r.a->mInt.load(), M = r.a->mMom.load(), S = r.a->mShort.load();
        CHECK (std::abs (I + 23.0f) < 0.1f && std::abs (M + 23.0f) < 0.1f && std::abs (S + 23.0f) < 0.1f, "EBU 1 kHz -23 dBFS: I %.2f, M %.2f, S %.2f LUFS", I, M, S);
        CHECK (r.a->mLra.load() < 0.5f, "steady tone: LRA %.2f LU", r.a->mLra.load());
        CHECK (std::abs (r.a->mCorr.load() - 1.0f) < 0.01f, "identical channels: correlation %.3f", r.a->mCorr.load());
    }
    {
        // gating: 20 s at -36 LUFS then 20 s at -16 -> integrated close to the loud part (relative gate drops the quiet one)
        Rig r; const float q = std::pow (10.0f, -36.0f / 20.0f), ld = std::pow (10.0f, -16.0f / 20.0f);
        r.run (48000 * 40, [&] (int64_t t, float& l, float& rr) { const float a = t < 48000 * 20 ? q : ld; l = rr = a * (float) std::sin (tw * 1000.0 * (double) t / 48000.0); });
        CHECK (std::abs (r.a->mInt.load() + 16.0f) < 0.3f, "relative gate: -36 / -16 LUFS halves -> I %.2f LUFS", r.a->mInt.load());
        CHECK (r.a->mLra.load() > 15.0f && r.a->mLra.load() < 21.0f, "loudness range of the two halves: %.1f LU", r.a->mLra.load());
    }
    {
        // true peak: fs/4 sine at 45 degrees: samples at 0.707, real peak 1.0
        Rig r;
        r.run (48000, [&] (int64_t t, float& l, float& rr) { l = rr = (float) std::sin (tw * 0.25 * (double) t + tw / 8.0); });
        const float tp = 20.0f * std::log10 (r.a->mTPmax.load()), sp = 20.0f * std::log10 (r.a->mPeakMax.load());
        CHECK (std::abs (tp) < 0.4f && std::abs (sp + 3.01f) < 0.05f, "true peak %.2f dBTP vs sample peak %.2f dBFS", tp, sp);
        Rig inv;
        inv.run (48000, [&] (int64_t t, float& l, float& rr) { l = (float) std::sin (tw * 300.0 * (double) t / 48000.0); rr = -l; });
        CHECK (inv.a->mCorr.load() < -0.99f, "inverted channels: correlation %.3f", inv.a->mCorr.load());
    }
    {
        // doctor, noise: a one-pole low-pass device -> falling response, latency = the device's 1 block
        Rig r; r.set ("Signal", 1); r.set ("Test Level", -6);
        float lp = 0;
        AnalyzerAnalysis A;
        for (int k = 0; k < 40; ++k) { r.run (8192, {}, [&] (float x) { lp += (x - lp) * 0.2f; return lp; }); A.update (*r.a); }
        auto at = [&] (float hz) { int b = 0; for (int i = 0; i < AnalyzerAnalysis::kDocPts; ++i) if (std::abs (std::log (AnalyzerAnalysis::freqAt (i, AnalyzerAnalysis::kDocPts) / hz)) < std::abs (std::log (AnalyzerAnalysis::freqAt (b, AnalyzerAnalysis::kDocPts) / hz))) b = i; return A.respDb[(size_t) b]; };
        // exact one-pole: |H| = a / |1 - (1-a) e^-jw|
        auto exact = [] (double hz) { const double w = 6.283185307179586 * hz / 48000.0; return 20.0 * std::log10 (0.2 / std::abs (std::complex<double> (1.0) - 0.8 * std::polar (1.0, -w))); };
        CHECK (A.returnLive && std::abs (at (100) - exact (100)) < 0.5 && std::abs (at (5000) - exact (5000)) < 0.7 && std::abs (at (15000) - exact (15000)) < 1.0,
               "noise response matches the filter: 100 Hz %.2f (%.2f), 5 kHz %.2f (%.2f), 15 kHz %.2f (%.2f) dB", at (100), exact (100), at (5000), exact (5000), at (15000), exact (15000));
        CHECK (std::abs (A.latency - 256.0f) <= 1.0f, "latency of the device measured: %.0f samples", A.latency);
    }
    {
        // doctor, sine: a tanh saturator -> THD and odd harmonics
        Rig r; r.set ("Signal", 2); r.set ("Test Freq", 1000); r.set ("Test Level", 0);
        AnalyzerAnalysis A;
        r.run (48000, {}, [] (float x) { return std::tanh (3.0f * x) * 0.5f; });
        A.update (*r.a);
        CHECK (A.thd > 5.0f && A.harm[2] > A.harm[1] + 30.0f, "sine into tanh: THD %.1f %%, H3 %.1f dB vs H2 %.1f dB", A.thd, A.harm[2], A.harm[1]);
        Rig c; c.set ("Signal", 2); c.set ("Test Level", -6); AnalyzerAnalysis B;
        c.run (48000, {}, [] (float x) { return x * 0.5f; }); B.update (*c.a);
        CHECK (B.thd < 0.01f && std::abs (B.docGain + 6.02f) < 0.1f, "clean gain: THD %.4f %%, gain %.2f dB", B.thd, B.docGain);
    }
    {
        // doctor, level ramp: a hard limiter at -20 dBFS -> flat above the threshold
        Rig r; r.set ("Signal", 4); r.set ("Test Level", 0); r.set ("Test Freq", 1000);
        const float th = std::pow (10.0f, -20.0f / 20.0f);
        AnalyzerAnalysis A;
        for (int k = 0; k < 300; ++k) { r.run (2048, {}, [th] (float x) { return std::clamp (x, -th, th); }); A.update (*r.a); }
        const float below = A.dynOut[30], above = A.dynOut[55];
        CHECK (std::abs (below + 30.0f) < 2.0f && above < -14.0f && above > -22.0f, "dynamics curve: in -30 -> out %.1f dB, in -5 -> out %.1f dB (limited)", below, above);
    }
    {
        // views: spectrum peak at the tone, scope locked
        Rig r; AnalyzerAnalysis A;
        r.run (48000, [&] (int64_t t, float& l, float& rr) { l = rr = 0.5f * (float) std::sin (tw * 440.0 * (double) t / 48000.0); });
        A.update (*r.a);
        int best = 0; for (int i = 0; i < AnalyzerAnalysis::kPts; ++i) if (A.specDb[(size_t) i] > A.specDb[(size_t) best]) best = i;
        const float f = AnalyzerAnalysis::freqAt (best, AnalyzerAnalysis::kPts);
        CHECK (std::abs (f / 440.0f - 1.0f) < 0.02f, "spectrum peak at %.1f Hz", f);
        CHECK (std::abs (A.scopeHz - 440.0f) < 5.0f && ! A.scope.empty() && A.scope.back() <= 0.05f, "scope pitch lock %.1f Hz, window ends on a rising zero crossing", A.scopeHz);
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
