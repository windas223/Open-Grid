"""Open Grid neural model format (.ognn) - writer and NumPy reference forward pass.

Layout (little-endian): b"OGNN" u32 version=1, u32 nLayers, u32 nIn, u32 nOut, u32 nHarm, u32 nNoise,
then per layer: u32 type (0 Dense, 1 GRU, 2 Activation), u32 in, u32 out, u32 act, float32 weights:
  Dense: W[out][in], b[out]
  GRU  : W_ih[3*out][in], W_hh[3*out][out], b_ih[3*out], b_hh[3*out]   (PyTorch nn.GRU layout, gates r, z, n)
act: 0 none, 1 relu, 2 leaky relu (0.01), 3 sigmoid, 4 tanh, 5 exp-sigmoid (DDSP scale function)
Inputs : [0] MIDI pitch / 127, [1] (loudness dB + 120) / 120, [2] log2 formant factor (optional)
Outputs: [0] amplitude, [1..nHarm] harmonic distribution, [nHarm+1..] noise band levels (linear RMS per band)
"""
import struct
import numpy as np

ACT = {"none": 0, "relu": 1, "lrelu": 2, "sigmoid": 3, "tanh": 4, "exp_sigmoid": 5}

def act(a, x):
    if a == 1: return np.maximum(x, 0)
    if a == 2: return np.where(x > 0, x, 0.01 * x)
    if a == 3: return 1 / (1 + np.exp(-x))
    if a == 4: return np.tanh(x)
    if a == 5: s = 1 / (1 + np.exp(-x)); return 2 * s ** np.log(10) + 1e-7
    return x

def write(path, layers, n_in, n_harm, n_noise):
    """layers: list of dicts {type: 'dense'|'gru'|'act', act: name, W, b} / {W_ih, W_hh, b_ih, b_hh} / {size}"""
    n_out = 1 + n_harm + n_noise
    with open(path, "wb") as f:
        f.write(b"OGNN"); f.write(struct.pack("<6I", 1, len(layers), n_in, n_out, n_harm, n_noise))
        width = n_in
        for L in layers:
            a = ACT[L.get("act", "none")]
            if L["type"] == "dense":
                W = np.asarray(L["W"], np.float32); b = np.asarray(L["b"], np.float32)
                assert W.shape == (b.shape[0], width)
                f.write(struct.pack("<4I", 0, width, W.shape[0], a)); f.write(W.tobytes()); f.write(b.tobytes()); width = W.shape[0]
            elif L["type"] == "gru":
                Wi = np.asarray(L["W_ih"], np.float32); Wh = np.asarray(L["W_hh"], np.float32)
                bi = np.asarray(L["b_ih"], np.float32); bh = np.asarray(L["b_hh"], np.float32)
                H = Wh.shape[1]; assert Wi.shape == (3 * H, width) and Wh.shape == (3 * H, H)
                f.write(struct.pack("<4I", 1, width, H, a))
                for t in (Wi, Wh, bi, bh): f.write(t.tobytes())
                width = H
            else:
                f.write(struct.pack("<4I", 2, width, width, a))
        assert width == n_out, f"last layer must have {n_out} outputs"

class Reference:
    """NumPy forward pass identical to the C++ runtime (keeps GRU state between frames)."""
    def __init__(self, layers): self.layers = layers; self.h = {}
    def __call__(self, x):
        for i, L in enumerate(self.layers):
            a = ACT[L.get("act", "none")]
            if L["type"] == "dense": x = act(a, np.asarray(L["W"]) @ x + L["b"])
            elif L["type"] == "gru":
                Wi, Wh, bi, bh = (np.asarray(L[k]) for k in ("W_ih", "W_hh", "b_ih", "b_hh"))
                H = Wh.shape[1]; h = self.h.get(i, np.zeros(H, np.float32))
                gi = Wi @ x + bi; gh = Wh @ h + bh
                r = 1 / (1 + np.exp(-(gi[:H] + gh[:H]))); z = 1 / (1 + np.exp(-(gi[H:2*H] + gh[H:2*H])))
                n = np.tanh(gi[2*H:] + r * gh[2*H:]); h = (1 - z) * n + z * h
                self.h[i] = h; x = act(a, h)
            else: x = act(a, x)
        return x
