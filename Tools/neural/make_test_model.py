# writes a random model + reference outputs (used by sg_test_neural_voice)
import sys, numpy as np
sys.path.insert(0, __import__("os").path.dirname(__file__))
import ognn
rng = np.random.default_rng(7)
n_in, n_harm, n_noise, H = 3, 16, 8, 24
layers = [
    {"type": "dense", "act": "lrelu", "W": rng.normal(0, .5, (32, n_in)), "b": rng.normal(0, .1, 32)},
    {"type": "gru", "W_ih": rng.normal(0, .3, (3 * H, 32)), "W_hh": rng.normal(0, .3, (3 * H, H)), "b_ih": rng.normal(0, .1, 3 * H), "b_hh": rng.normal(0, .1, 3 * H)},
    {"type": "dense", "act": "exp_sigmoid", "W": rng.normal(0, .5, (1 + n_harm + n_noise, H)), "b": rng.normal(0, .1, 1 + n_harm + n_noise)},
]
layers = [{k: (np.asarray(v, np.float32) if not isinstance(v, str) else v) for k, v in L.items()} for L in layers]
ognn.write(sys.argv[1], layers, n_in, n_harm, n_noise)
ref = ognn.Reference(layers)
xs = rng.uniform(0, 1, (20, n_in)).astype(np.float32)
with open(sys.argv[2], "w") as f:
    for x in xs:
        y = ref(x)
        f.write(" ".join(f"{v:.9g}" for v in x) + " | " + " ".join(f"{v:.9g}" for v in y) + "\n")
