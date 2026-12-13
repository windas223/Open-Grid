// Public weights of SGTempoRank.h, trained on generated material only (no recorded or third-party audio):
//  - 1413 sample-pack-style loops in 220 generated packs (20 genres, 1-16 bars, drums / tops / percussion / bass /
//    chords / arps / leads / pads / full mixes), built from synthesised one-shots (kicks, snares, claps, hats, toms,
//    percussion, 808 / bass, plucks, keys, bells, stabs, pads), seamless or with tails, reverb, sidechain, saturation
//  - 120 generated songs (30-80 s: intro, verse, build-up, drop, break, outro; lead-in silence, fade-outs)
//  - 518 clips of Tools/beatnet/gen_data music (as is and cut to whole bars), 480 straight / swung / triplet drum loops
//  - two random off-grid crops of every clip longer than 6 s; clips without a detected pulse are left out
// Softmax over the candidates of each sample, L2-regularised (l2 = 1).
// A local build picks up SGTempoRankWeights.private.inc instead when that file exists (see SGTempoRank.h).
static_assert (kNumFeatures == 34);
const float kWeights[34] = {
    -3.409729f, -1.473499f, -1.321443f, 0.2370611f, 0.4291847f, 1.19723f, 2.393304f, 0.6939677f,
    0.8157928f, -0.1407447f, 0.08923187f, 0.5960711f, 0.303034f, 0.9185929f, 1.592924f, -0.7362667f,
    0.9423539f, 0.4168513f, 0.3143032f, 0.6968064f, 0.08081377f, 1.882342f, -0.6842979f, 4.4356f,
    -3.719382f, 5.631475f, -5.112718f, 4.597274f, 1.828844f, -1.215734f, 2.292736f, 0.1062068f,
    1.023728f, -0.6677539f
};
