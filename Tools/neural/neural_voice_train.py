#!/usr/bin/env python3
"""Train a Neural Voice model for Open Grid (DDSP-style decoder) and export it as .ognn.

    pip install torch numpy soundfile
    python neural_voice_train.py --audio my_voice_folder --out my_voice.ognn --minutes 20

What it learns: from (pitch, loudness) per frame, the harmonic amplitudes and the noise band levels of the
voice / instrument in your recordings. In Open Grid (Pitch Shifter -> Mode = Neural Voice, or Formant Shifter ->
Engine = Neural Voice, then drop the .ognn file on the module) the model re-voices any input at any pitch with
the timbre it learned.

The synthesiser here mirrors the C++ engine (Source/Core/SGNeuralVoice.h) exactly in its controls:
  48 kHz, hop 256, 64 harmonics (sine amplitudes = amplitude * normalised distribution),
  32 log-spaced constant-Q noise bands from 60 Hz to 0.45 * sr (levels = band RMS).
Features also mirror the engine: YIN pitch on a 2048 window, loudness = 20 log10(RMS).
Needs a few minutes (better: 10-30) of monophonic, dry recordings of one voice or instrument.
"""
import argparse, glob, math, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ognn

SR, HOP, WIN, N_HARM, N_NOISE = 48000, 256, 2048, 64, 32

# --------------------------------------------------------------------------------------------- features (NumPy)
def yin(frame, sr=SR, fmin=50.0, fmax=1500.0, thr=0.15):
    W = len(frame); H = W // 2
    x = frame.astype(np.float64)
    d = np.zeros(H)
    for tau in range(1, H):
        diff = x[:H] - x[tau:tau + H]
        d[tau] = np.dot(diff, diff)
    cm = np.ones(H); cs = np.cumsum(d[1:]); cm[1:] = d[1:] * np.arange(1, H) / np.maximum(cs, 1e-12)
    lo, hi = int(sr / fmax), min(H - 2, int(sr / fmin))
    tau = None
    for t in range(lo, hi):
        if cm[t] < thr:
            while t + 1 < hi and cm[t + 1] < cm[t]: t += 1
            tau = t; break
    if tau is None:
        tau = lo + int(np.argmin(cm[lo:hi]))
    clarity = 1 - cm[tau]
    a, b, c = cm[tau - 1], cm[tau], cm[tau + 1]; den = a - 2 * b + c
    off = 0.5 * (a - c) / den if abs(den) > 1e-12 else 0.0
    return sr / (tau + np.clip(off, -0.5, 0.5)), clarity

def features(audio):
    """per-hop f0 (Hz, 0 = unvoiced) and loudness (dB), frame t covers samples [t*HOP, t*HOP + WIN)"""
    n = (len(audio) - WIN) // HOP + 1
    f0 = np.zeros(n, np.float32); ld = np.zeros(n, np.float32)
    for t in range(n):
        fr = audio[t * HOP: t * HOP + WIN]
        rms = math.sqrt(float(np.mean(fr ** 2)) + 1e-12)
        ld[t] = 20 * math.log10(max(rms, 1e-6))
        f, c = yin(fr)
        f0[t] = f if (c > 0.55 and rms > 3e-5) else 0.0
    # hold the pitch through short unvoiced gaps (same as the engine), the network also needs a pitch there
    last = 0.0
    for t in range(n):
        if f0[t] > 0: last = f0[t]
        elif last > 0: f0[t] = -last          # negative = unvoiced, pitch kept for the input
    return f0, ld

def load_audio(folder, minutes):
    import soundfile as sf
    files = sorted(glob.glob(os.path.join(folder, "**", "*.wav"), recursive=True) + glob.glob(os.path.join(folder, "**", "*.flac"), recursive=True))
    if not files: sys.exit(f"no .wav / .flac files under {folder}")
    out, total = [], 0
    for f in files:
        x, sr = sf.read(f, dtype="float32", always_2d=True); x = x.mean(axis=1)
        if sr != SR:
            t = np.arange(0, len(x) * SR / sr) * sr / SR
            x = np.interp(t, np.arange(len(x)), x).astype(np.float32)
        out.append(x); total += len(x)
        if total > minutes * 60 * SR: break
    return out

# --------------------------------------------------------------------------------------------- model + synth (torch)
def build(torch, hidden=256, n_in=2):
    nn = torch.nn
    class Decoder(nn.Module):
        def __init__(self):
            super().__init__()
            self.inp = nn.Linear(n_in, hidden); self.gru = nn.GRU(hidden, hidden, batch_first=True)
            self.mid = nn.Linear(hidden, hidden); self.out = nn.Linear(hidden, 1 + N_HARM + N_NOISE)
        def forward(self, x):                       # x: [B, T, n_in]
            h = torch.nn.functional.leaky_relu(self.inp(x), 0.01)
            h, _ = self.gru(h)
            h = torch.nn.functional.leaky_relu(self.mid(h), 0.01)
            y = self.out(h)
            return 2 * torch.sigmoid(y) ** math.log(10) + 1e-7    # exp-sigmoid, as act 5 in the engine
    return Decoder()

def noise_bank():
    lo, hi = 60.0, 0.45 * SR
    fc = lo * (hi / lo) ** ((np.arange(N_NOISE) + 0.5) / N_NOISE)
    bw = fc * ((hi / lo) ** (1.0 / N_NOISE) - 1.0)
    return fc, bw

def synth(torch, ctrl, f0, n_samples):
    """differentiable copy of the engine's synthesiser. ctrl: [B, T, 1+H+N], f0: [B, T] (Hz, <= 0 unvoiced)"""
    B, T, _ = ctrl.shape
    amp, dist, noise = ctrl[..., :1], ctrl[..., 1:1 + N_HARM], ctrl[..., 1 + N_HARM:]
    voiced = (f0 > 0).float().unsqueeze(-1)
    f = f0.abs()
    h = torch.arange(1, N_HARM + 1, device=ctrl.device).float()
    ok = ((h * f.unsqueeze(-1)) < 0.47 * SR).float()
    dist = dist * ok; dist = dist / (dist.sum(-1, keepdim=True) + 1e-9)
    a = amp * dist * voiced                                    # [B, T, H] sine amplitudes
    up = lambda v: torch.nn.functional.interpolate(v.transpose(1, 2), size=n_samples, mode="linear", align_corners=False).transpose(1, 2)
    a_s, f_s = up(a), up(f.unsqueeze(-1))[..., 0]
    phase = torch.cumsum(2 * math.pi * f_s / SR, dim=1)
    harm = (a_s * torch.sin(phase.unsqueeze(-1) * h)).sum(-1)
    # noise: white noise shaped in the frequency domain by the 32 band-passes (independent bands -> powers add)
    fc, bw = noise_bank()
    nfft = 1 << int(math.ceil(math.log2(n_samples)))
    freqs = torch.fft.rfftfreq(nfft, 1 / SR).to(ctrl.device)
    Q = torch.tensor(fc / bw, device=ctrl.device).float(); fcs = torch.tensor(fc, device=ctrl.device).float()
    resp = 1 / torch.sqrt(1 + (Q.unsqueeze(-1) * (freqs / fcs.unsqueeze(-1) - fcs.unsqueeze(-1) / freqs.clamp(min=1.0))) ** 2)   # |H_b(f)|
    norm = torch.tensor(1 / np.sqrt(0.5 * np.pi * bw / (0.5 * SR)), device=ctrl.device).float()
    g = up(noise) * norm                                       # [B, n, N] band gains per sample
    out = harm
    white = torch.randn(B, N_NOISE, nfft, device=ctrl.device)
    shaped = torch.fft.irfft(torch.fft.rfft(white) * resp.unsqueeze(0), n=nfft)[..., :n_samples]   # [B, N, n]
    out = out + (shaped.transpose(1, 2) * g).sum(-1)
    return out

def spectral_loss(torch, y, x):
    loss = 0
    for n in (2048, 1024, 512, 256, 128, 64):
        w = torch.hann_window(n, device=y.device)
        Y = torch.stft(y, n, n // 4, window=w, return_complex=True).abs(); X = torch.stft(x, n, n // 4, window=w, return_complex=True).abs()
        loss = loss + (Y - X).abs().mean() + (torch.log(Y + 1e-7) - torch.log(X + 1e-7)).abs().mean()
    return loss

# --------------------------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--audio", required=True, help="folder with .wav / .flac recordings (mono voice or instrument)")
    ap.add_argument("--out", required=True, help="output .ognn file")
    ap.add_argument("--minutes", type=float, default=30); ap.add_argument("--steps", type=int, default=30000)
    ap.add_argument("--hidden", type=int, default=256); ap.add_argument("--batch", type=int, default=16)
    ap.add_argument("--frames", type=int, default=250, help="frames per training example (250 = 1.3 s)")
    a = ap.parse_args()
    import torch
    dev = "cuda" if torch.cuda.is_available() else ("mps" if torch.backends.mps.is_available() else "cpu")
    print("loading audio ..."); clips = load_audio(a.audio, a.minutes)
    print("analysing pitch and loudness (same YIN as the plug-in) ...")
    data = []
    for x in clips:
        f0, ld = features(x)
        if (f0 != 0).mean() > 0.2: data.append((x, f0, ld))
    if not data: sys.exit("no pitched material found")
    model = build(torch, a.hidden).to(dev)
    opt = torch.optim.Adam(model.parameters(), lr=1e-3)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, a.steps)
    T = a.frames; L = T * HOP
    rng = np.random.default_rng(0)
    for step in range(a.steps):
        xs, fs, ls = [], [], []
        while len(xs) < a.batch:
            x, f0, ld = data[rng.integers(len(data))]
            if len(f0) <= T + 1: continue
            t0 = int(rng.integers(len(f0) - T))
            # frame t describes the window ending at its hop: the synthesised hop t sits at the window centre
            s0 = t0 * HOP + WIN // 2 - HOP
            if s0 < 0 or s0 + L > len(x): continue
            xs.append(x[s0:s0 + L]); fs.append(f0[t0:t0 + T]); ls.append(ld[t0:t0 + T])
        x = torch.tensor(np.stack(xs), device=dev); f0 = torch.tensor(np.stack(fs), device=dev); ld = torch.tensor(np.stack(ls), device=dev)
        pitch = 69 + 12 * torch.log2(f0.abs().clamp(min=1.0) / 440)
        inp = torch.stack([(pitch / 127).clamp(0, 1), ((ld + 120) / 120).clamp(0, 1)], -1)
        y = synth(torch, model(inp), f0, L)
        loss = spectral_loss(torch, y, x)
        opt.zero_grad(); loss.backward(); torch.nn.utils.clip_grad_norm_(model.parameters(), 2.0); opt.step(); sched.step()
        if step % 200 == 0: print(f"step {step:6d}  loss {loss.item():.4f}")
    sd = {k: v.detach().cpu().numpy().astype(np.float32) for k, v in model.state_dict().items()}
    layers = [
        {"type": "dense", "act": "lrelu", "W": sd["inp.weight"], "b": sd["inp.bias"]},
        {"type": "gru", "W_ih": sd["gru.weight_ih_l0"], "W_hh": sd["gru.weight_hh_l0"], "b_ih": sd["gru.bias_ih_l0"], "b_hh": sd["gru.bias_hh_l0"]},
        {"type": "dense", "act": "lrelu", "W": sd["mid.weight"], "b": sd["mid.bias"]},
        {"type": "dense", "act": "exp_sigmoid", "W": sd["out.weight"], "b": sd["out.bias"]},
    ]
    ognn.write(a.out, layers, 2, N_HARM, N_NOISE)
    print(f"saved {a.out} - drop it on a Pitch Shifter (Mode = Neural Voice) or Formant Shifter (Engine = Neural Voice)")

if __name__ == "__main__":
    main()
