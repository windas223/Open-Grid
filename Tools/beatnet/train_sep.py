#!/usr/bin/env python3
"""Percussive / tonal separation net for SGStretch (same TCN as SGBeatNet, one sigmoid per band = percussive share).
usage: train_sep.py out.inc minutes train1.bin [...] --val val.bin"""
import sys, time, struct
import numpy as np
import train as T

def load(path, B=55):
    clips = []
    with open(path, 'rb') as f:
        while True:
            h = f.read(8)
            if len(h) < 8: break
            n, D = struct.unpack('ii', h)
            x = np.frombuffer(f.read(4 * n * D), np.float32).reshape(n, D).astype(np.float16)
            m = np.frombuffer(f.read(n * B), np.uint8).reshape(n, B)
            w = np.frombuffer(f.read(n * B), np.uint8).reshape(n, B)
            clips.append((x, m, w))
    return clips

def batch(clips, idx, crop, mu, isd, rng, B=55):
    D = clips[0][0].shape[1]
    X = np.zeros((D, len(idx), crop), np.float32); Y = np.zeros((B, len(idx), crop), np.float32); W = np.zeros((B, len(idx), crop), np.float32)
    for j, i in enumerate(idx):
        x, m, w = clips[i]; n0 = x.shape[0]
        st = rng.integers(0, max(1, n0 - crop + 1)); n = min(crop, n0 - st)
        X[:, j, :n] = ((x[st:st + n].astype(np.float32) - mu) * isd).T
        Y[:, j, :n] = m[st:st + n].T / 255.0
        W[:, j, :n] = w[st:st + n].T / 255.0
    X += rng.normal(0, 0.05, X.shape).astype(np.float32)
    return X, Y, W

def loss_grad(o, Y, W):
    p = 1 / (1 + np.exp(-o)); eps = 1e-7; Z = W.sum() + 1e-9
    L = -(W * (Y * np.log(p + eps) + (1 - Y) * np.log(1 - p + eps))).sum() / Z
    return L, W * (p - Y) / Z

def mae(o, Y, W):
    p = 1 / (1 + np.exp(-o)); return (W * np.abs(p - Y)).sum() / W.sum()

def main():
    out, minutes = sys.argv[1], float(sys.argv[2]); a = sys.argv[3:]; vi = a.index('--val')
    tr = sum((load(f) for f in a[:vi]), []); va = load(a[vi + 1])
    print('clips', len(tr), 'val', len(va), flush=True)
    allx = np.concatenate([c[0][::10].astype(np.float32) for c in tr]); mu = allx.mean(0); isd = 1 / (allx.std(0) + 1e-3)
    net = T.Net(tr[0][0].shape[1], C=32, dil=(1, 2, 4, 8, 16), O=55)
    rng = np.random.default_rng(1)
    Xv, Yv, Wv = batch(va, list(range(min(64, len(va)))), 800, mu, isd, np.random.default_rng(5))
    t0 = time.time(); step = 0; best = 1e9
    while time.time() - t0 < minutes * 60:
        frac = (time.time() - t0) / (minutes * 60); lr = 3e-3 * 0.5 * (1 + np.cos(np.pi * frac)) + 1e-4
        X, Y, W = batch(tr, rng.integers(0, len(tr), 16), 400, mu, isd, rng)
        o, c = net.forward(X); L, go = loss_grad(o, Y, W); net.adam(net.backward(go, c), lr); step += 1
        if step % 100 == 0:
            ov, _ = net.forward(Xv); Lv, _ = loss_grad(ov, Yv, Wv)
            print('step %d %.1f min train %.4f val %.4f valMAE %.3f' % (step, (time.time() - t0) / 60, L, Lv, mae(ov, Yv, Wv)), flush=True)
            if Lv < best: best = Lv; T.export(net, mu, isd, out)
    print('done best', best)

if __name__ == '__main__': main()
