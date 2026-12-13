#!/usr/bin/env python3
"""Train SGBeatNet (dilated TCN, beat + downbeat) with numpy only, export Source/Core/SGBeatNetWeights.inc.
usage: train.py out.inc minutes train1.bin [train2.bin ...] --val val.bin
"""
import sys, time, struct
import numpy as np

def load(path):
    clips = []
    with open(path, 'rb') as f:
        while True:
            h = f.read(8)
            if len(h) < 8: break
            T, D = struct.unpack('ii', h)
            x = np.frombuffer(f.read(4 * T * D), np.float32).reshape(T, D).astype(np.float16)
            b = np.frombuffer(f.read(T), np.uint8); d = np.frombuffer(f.read(T), np.uint8)
            clips.append((x, b, d))
    return clips

def elu(z): return np.where(z > 0, z, np.expm1(np.minimum(z, 0)))
def delu(z, y): return np.where(z > 0, 1.0, y + 1.0)

def shift(x, s):
    """y[..., t] = x[..., t + s] (zero outside)"""
    if s == 0: return x
    y = np.zeros_like(x)
    if s > 0: y[..., :-s] = x[..., s:]
    else: y[..., -s:] = x[..., :s]
    return y

class Net:
    def __init__(s, D, C=20, dil=(1, 2, 4, 8, 16, 32, 64, 128, 256, 512), seed=0, O=2):
        r = np.random.default_rng(seed)
        s.D, s.C, s.dil, s.O = D, C, list(dil), O
        L = len(dil)
        s.p = {
            'wIn': r.normal(0, np.sqrt(2 / D), (C, D)), 'bIn': np.zeros(C),
            'wDil': r.normal(0, np.sqrt(2 / (3 * C)), (L, C, C, 3)), 'bDil': np.zeros((L, C)),
            'wRes': r.normal(0, np.sqrt(1 / C) * 0.3, (L, C, C)), 'bRes': np.zeros((L, C)),
            'wOut': r.normal(0, np.sqrt(1 / C), (O, C)), 'bOut': np.array([-3.0, -4.0]) if O == 2 else np.zeros(O),
        }
        s.p = {k: v.astype(np.float32) for k, v in s.p.items()}
        s.m = {k: np.zeros_like(v) for k, v in s.p.items()}
        s.v = {k: np.zeros_like(v) for k, v in s.p.items()}
        s.t = 0

    def forward(s, X):          # X: (D, B, T) normalised
        p, C = s.p, s.C
        D, B, T = X.shape
        cache = {}
        z0 = (p['wIn'] @ X.reshape(D, -1)).reshape(C, B, T) + p['bIn'][:, None, None]
        x = elu(z0); cache['z0'] = z0; cache['x0'] = x
        xs = [x]; hs = []; zs = []
        for l, d in enumerate(s.dil):
            z = p['bDil'][l][:, None, None].copy()
            z = z + sum((p['wDil'][l][:, :, k] @ shift(x, (k - 1) * d).reshape(C, -1)).reshape(C, B, T) for k in range(3))
            h = elu(z)
            x = x + (p['wRes'][l] @ h.reshape(C, -1)).reshape(C, B, T) + p['bRes'][l][:, None, None]
            zs.append(z); hs.append(h); xs.append(x)
        o = (p['wOut'] @ x.reshape(C, -1)).reshape(s.O, B, T) + p['bOut'][:, None, None]
        cache.update(xs=xs, hs=hs, zs=zs, X=X)
        return o, cache

    def backward(s, go, cache):  # go: dL/do (2, B, T)
        p, C = s.p, s.C
        g = {k: np.zeros_like(v) for k, v in p.items()}
        xs, hs, zs, X = cache['xs'], cache['hs'], cache['zs'], cache['X']
        _, B, T = go.shape
        x = xs[-1]
        g['wOut'] = go.reshape(s.O, -1) @ x.reshape(C, -1).T
        g['bOut'] = go.sum(axis=(1, 2))
        gx = (p['wOut'].T @ go.reshape(s.O, -1)).reshape(C, B, T)
        for l in reversed(range(len(s.dil))):
            d = s.dil[l]; h = hs[l]; z = zs[l]; xin = xs[l]
            g['wRes'][l] = gx.reshape(C, -1) @ h.reshape(C, -1).T
            g['bRes'][l] = gx.sum(axis=(1, 2))
            gh = (p['wRes'][l].T @ gx.reshape(C, -1)).reshape(C, B, T)
            gz = gh * delu(z, h)
            g['bDil'][l] = gz.sum(axis=(1, 2))
            gzf = gz.reshape(C, -1)
            gxin = gx.copy()
            for k in range(3):
                sh = (k - 1) * d
                g['wDil'][l][:, :, k] = gzf @ shift(xin, sh).reshape(C, -1).T
                # d/dx of W_k shift(x, sh): shift back by -sh
                gxin += shift((p['wDil'][l][:, :, k].T @ gzf).reshape(C, B, T), -sh)
            gx = gxin
        gz0 = gx * delu(cache['z0'], cache['x0'])
        D = X.shape[0]
        g['wIn'] = gz0.reshape(C, -1) @ X.reshape(D, -1).T
        g['bIn'] = gz0.sum(axis=(1, 2))
        return g

    def adam(s, g, lr, b1=0.9, b2=0.999, wd=1e-5):
        s.t += 1
        for k in s.p:
            gk = np.clip(g[k], -5, 5) + wd * s.p[k]
            s.m[k] = b1 * s.m[k] + (1 - b1) * gk
            s.v[k] = b2 * s.v[k] + (1 - b2) * gk * gk
            mh = s.m[k] / (1 - b1 ** s.t); vh = s.v[k] / (1 - b2 ** s.t)
            s.p[k] -= lr * mh / (np.sqrt(vh) + 1e-8)

def batch(clips, idx, crop, mu, isd, rng):
    D = clips[0][0].shape[1]
    X = np.zeros((D, len(idx), crop), np.float32); Y = np.zeros((2, len(idx), crop), np.float32); W = np.zeros((2, len(idx), crop), np.float32)
    for j, i in enumerate(idx):
        x, b, d = clips[i]
        T = x.shape[0]
        st = rng.integers(0, max(1, T - crop + 1)); n = min(crop, T - st)
        X[:, j, :n] = ((x[st:st + n].astype(np.float32) - mu) * isd).T
        for c, lab in enumerate((b, d)):
            l = lab[st:st + n]
            Y[c, j, :n] = np.where(l == 2, 1.0, np.where(l == 1, 0.5, 0.0))
            W[c, j, :n] = 1.0
        # random gain in the log domain is implicit (normalised features); small feature noise
    X += rng.normal(0, 0.05, X.shape).astype(np.float32)
    return X, Y, W

def loss_grad(o, Y, W, pw=(1.0, 2.0)):
    p = 1 / (1 + np.exp(-o))
    w = W * np.array(pw, np.float32)[:, None, None]
    eps = 1e-7
    L = -(w * (Y * np.log(p + eps) + (1 - Y) * np.log(1 - p + eps))).sum() / W.sum()
    go = w * (p - Y) / W.sum()
    return L, go

def export(net, mu, isd, path):
    p = net.p
    def arr(name, a):
        a = np.asarray(a, np.float32).ravel()
        return 'const float %s[%d] = {\n%s\n};\n' % (name, a.size, ',\n'.join(', '.join('%.8ef' % v for v in a[i:i + 8]) for i in range(0, a.size, 8)))
    with open(path, 'w') as f:
        f.write('// generated by Tools/beatnet/train.py - SGBeatNet weights (dilated TCN, beat + downbeat)\n')
        f.write('constexpr int kD = %d, kC = %d, kL = %d, kO = %d;\n' % (net.D, net.C, len(net.dil), net.O))
        f.write('const int dil[%d] = { %s };\n' % (len(net.dil), ', '.join(map(str, net.dil))))
        f.write(arr('mu', mu)); f.write(arr('isd', isd))
        f.write(arr('wIn', p['wIn'])); f.write(arr('bIn', p['bIn']))
        f.write(arr('wDil', p['wDil'])); f.write(arr('bDil', p['bDil']))   # [l][co][ci][k]
        f.write(arr('wRes', p['wRes'])); f.write(arr('bRes', p['bRes']))
        f.write(arr('wOut', p['wOut'])); f.write(arr('bOut', p['bOut']))

def main():
    out, minutes = sys.argv[1], float(sys.argv[2])
    args = sys.argv[3:]
    vi = args.index('--val'); trainF, valF = args[:vi], args[vi + 1]
    tr = sum((load(f) for f in trainF), []); va = load(valF)
    print('clips', len(tr), 'val', len(va), flush=True)
    allx = np.concatenate([c[0][::10].astype(np.float32) for c in tr])
    mu = allx.mean(0); isd = 1 / (allx.std(0) + 1e-3)
    net = Net(tr[0][0].shape[1])
    rng = np.random.default_rng(1)
    Xv, Yv, Wv = batch(va, list(range(min(64, len(va)))), 1200, mu, isd, np.random.default_rng(5))
    t0 = time.time(); step = 0; best = 1e9
    lr0 = 3e-3
    while time.time() - t0 < minutes * 60:
        frac = (time.time() - t0) / (minutes * 60)
        lr = lr0 * (0.5 * (1 + np.cos(np.pi * frac))) + 1e-4
        idx = rng.integers(0, len(tr), 16)
        X, Y, W = batch(tr, idx, 600, mu, isd, rng)
        o, c = net.forward(X)
        L, go = loss_grad(o, Y, W)
        net.adam(net.backward(go, c), lr)
        step += 1
        if step % 100 == 0:
            ov, _ = net.forward(Xv)
            Lv, _ = loss_grad(ov, Yv, Wv)
            print('step %d  %.1f min  train %.4f  val %.4f  lr %.4f' % (step, (time.time() - t0) / 60, L, Lv, lr), flush=True)
            if Lv < best: best = Lv; export(net, mu, isd, out)
    ov, _ = net.forward(Xv); Lv, _ = loss_grad(ov, Yv, Wv)
    if Lv < best: export(net, mu, isd, out)
    print('done best val', min(best, Lv))

if __name__ == '__main__':
    main()
