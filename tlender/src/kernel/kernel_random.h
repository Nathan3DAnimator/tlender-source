// Random numbers: Owen-scrambled Sobol (0,2)-sequence in 2D pairs (Burley 2020, "Practical
// Hash-based Owen Scrambling"). Every random number is a pure function of (pixel seed, sample,
// dimension), so the CPU and GPU draw exactly the same numbers for the same path.
#ifndef KERNEL_RANDOM_H
#define KERNEL_RANDOM_H

#include "kernel_compat.h"

KFN kuint hash_u32(kuint x) { // lowbias32 (Wellons)
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

KFN kuint hash_combine(kuint a, kuint b) { return hash_u32(a ^ (b + 0x9e3779b9u + (a << 6u) + (a >> 2u))); }

KFN kuint laine_karras_permutation(kuint x, kuint seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

KFN kuint nested_uniform_scramble(kuint x, kuint seed) {
    return kreverse_bits(laine_karras_permutation(kreverse_bits(x), seed));
}

// Second dimension of the Sobol sequence (the first is the bit-reversed index).
KFN kuint sobol_dim1(kuint index) {
    kuint v = 0x80000000u, r = 0u;
    for (int k = 0; k < 32; k++) {
        if (index == 0u) break;
        if ((index & 1u) != 0u) r ^= v;
        index >>= 1u;
        v ^= v >> 1u;
    }
    return r;
}

KFN float u32_to_unit(kuint x) { return KFLOAT(x >> 8u) * (1.0f / 16777216.0f); }

KFN float2 sobol_burley_2d(kuint index, kuint seed) {
    kuint s = hash_u32(seed);
    kuint i = nested_uniform_scramble(index, s);
    kuint x = nested_uniform_scramble(kreverse_bits(i), hash_combine(s, 1u));
    kuint y = nested_uniform_scramble(sobol_dim1(i), hash_combine(s, 2u));
    return make_float2(u32_to_unit(x), u32_to_unit(y));
}

// Dimensions used by the path tracer: 2 for the camera, then RNG_BOUNCE_DIMS per path vertex.
#define RNG_FILTER 0
#define RNG_LENS 1
#define RNG_BOUNCE_BASE 2
#define RNG_BOUNCE_DIMS 12
#define RNG_LOBE 0       // x: lobe selection, y: Russian roulette
#define RNG_BSDF 1       // direction
#define RNG_LIGHT_PICK 2 // x: light selection, y: volume channel
#define RNG_LIGHT 3      // point on the light
#define RNG_VOLUME 4     // x: scatter distance, y: channel
#define RNG_PHASE 5
#define RNG_VOL_LIGHT_PICK 6
#define RNG_VOL_LIGHT 7
#define RNG_SSS_ENTRY 8
#define RNG_RX_SHADOW 9  // Render X: x: shadow ray roulette
#define RNG_RX_CACHE 10  // Render X: jitter of the cache lookup
#define RNG_SSS_BASE 0x40000000 // random walk steps get their own dimension range
#define RNG_TIME 0x30000000     // motion blur: x: the time in the shutter

KFN float2 path_rng_2d(kuint seed, int sample_index, int dim) {
    return sobol_burley_2d(KUINT(sample_index), hash_combine(seed, KUINT(dim)));
}

KFN int path_dim(int vertex, int k) { return RNG_BOUNCE_BASE + vertex * RNG_BOUNCE_DIMS + k; }

// Blue noise across the screen (Cycles 4.2's blue-noise sampling, after Ahmed & Wonka 2020, "Screen-Space Blue-Noise
// Diffusion of Monte Carlo Sampling Error via Hierarchical Ordering of Pixels"): every pixel draws from ONE sequence
// (a seed shared by all), at indices laid out along a Morton curve of the pixels whose base-4 digits are scrambled
// (each 2 x 2, 4 x 4 ... block keeps a block of consecutive indices). Neighbor pixels then take stratified points of the
// same sequence and their errors cancel at a distance: the noise is fine-grained (blue), which reads cleaner and
// denoises better. Each pixel takes the block of L = the job's samples rounded up to a power of 2 (Cycles' "blue-noise
// dithered"): the image is blue once its samples are all in (an F12 of N samples; the view at its sample limit). Only
// the path's dimensions: the camera's (pixel filter, lens, time) keep the pixel's own sequence — with the blue ones every
// pixel took nearly the same set of sub-pixel offsets, and tracking renders of textures lost their accuracy.
#define RNG_BLUE_SEED 0x5c2a7e13u

KFN kuint morton_2d(kuint x, kuint y) {
    kuint m = 0u;
    for (int b = 0; b < 16; b++)
        m |= (((x >> KUINT(b)) & 1u) << KUINT(2 * b)) | (((y >> KUINT(b)) & 1u) << KUINT(2 * b + 1));
    return m;
}

// Each base-4 digit of m flipped by a hash of the digits above it (a nested scramble of the quad tree of the pixels).
KFN kuint scramble_base4(kuint m, kuint seed) {
    kuint r = 0u;
    for (int k = 15; k >= 0; k--) {
        kuint above = k == 15 ? 0u : m >> KUINT(2 * k + 2);
        kuint d = (m >> KUINT(2 * k)) & 3u;
        kuint h = hash_combine(seed ^ (KUINT(k) * 0x9e3779b9u), above);
        r |= (d ^ (h & 3u)) << KUINT(2 * k);
    }
    return r;
}

// The pixel's random-number start: its seed and the index of a sample in the sequence (blue: L > 0, the samples of
// the job rounded up to a power of 2; 0: the pixel's own sequence, as before).
KSTRUCT(RngStart)
struct RngStart {
    kuint seed;
    int index;
};

KFN RngStart rng_start(int x, int y, int w, int smp, int L) {
    RngStart r;
    if (L <= 0) {
        r.seed = hash_u32(KUINT(y * w + x));
        r.index = smp;
        return r;
    }
    // every sample from the pixel's own block (its L points stay a net: a 1st sample from a sequence of its own broke
    // that, and the edges of tracking's textures came out noisier: tlender_tests tracking)
    kuint b = scramble_base4(morton_2d(KUINT(x), KUINT(y)), RNG_BLUE_SEED);
    r.seed = RNG_BLUE_SEED;
    r.index = KINT(b * KUINT(L) + KUINT(smp));
    return r;
}

#endif
