// The built-in brush alphas of the texturing's library, made by code (no image files): basic shapes, splats, sprays,
// scratches, cracks, stains, drips, grunge, chalk and bristles, stitches, bolts, a fingerprint, rope, pores. Each one a
// 256 x 256 grayscale image (1 inside the shape), made on first use (texlib.c caches them).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "meshmaps.h"

#define AS 256

typedef enum AlphaKind {
    AK_SQUARE = 0, AK_POLY, AK_STAR, AK_RING, AK_CROSS, AK_HEART, AK_SPLAT, AK_SPRAY, AK_SCRATCH, AK_CRACK, AK_STAIN,
    AK_DRIP, AK_GRUNGE, AK_CHALK, AK_BRISTLES, AK_STITCH, AK_BOLT, AK_FINGERPRINT, AK_ROPE, AK_PORES, AK_NOISE,
    AK_LEAF, AK_GRADIENT, AK_DOTS
} AlphaKind;

typedef struct AlphaDef {
    const char* id;
    const char* name;
    const char* cat;
    const char* tags;
    int kind;
    int n;         // sides, points, a count
    unsigned seed;
} AlphaDef;

// clang-format off
static const AlphaDef ALPHAS[] = {
    { "square", N_("Quadrado"), N_("Básico"), "square quadrado", AK_SQUARE, 0, 0 },
    { "triangle", N_("Triângulo"), N_("Básico"), "triangle triângulo", AK_POLY, 3, 0 },
    { "pentagon", N_("Pentágono"), N_("Básico"), "pentagon pentágono", AK_POLY, 5, 0 },
    { "hexagon", N_("Hexágono"), N_("Básico"), "hexagon hexágono", AK_POLY, 6, 0 },
    { "octagon", N_("Octógono"), N_("Básico"), "octagon octógono", AK_POLY, 8, 0 },
    { "star_4", N_("Estrela de 4 pontas"), N_("Básico"), "star estrela", AK_STAR, 4, 0 },
    { "star_5", N_("Estrela de 5 pontas"), N_("Básico"), "star estrela", AK_STAR, 5, 0 },
    { "star_6", N_("Estrela de 6 pontas"), N_("Básico"), "star estrela", AK_STAR, 6, 0 },
    { "star_8", N_("Estrela de 8 pontas"), N_("Básico"), "star estrela", AK_STAR, 8, 0 },
    { "ring", N_("Anel"), N_("Básico"), "ring anel", AK_RING, 0, 0 },
    { "cross", N_("Cruz"), N_("Básico"), "cross cruz plus", AK_CROSS, 0, 0 },
    { "heart", N_("Coração"), N_("Básico"), "heart coração", AK_HEART, 0, 0 },
    { "gradient_linear", N_("Gradiente"), N_("Básico"), "gradient gradiente", AK_GRADIENT, 0, 0 },
    { "splat_1", N_("Respingo 1"), N_("Respingos"), "splat respingo", AK_SPLAT, 9, 1 },
    { "splat_2", N_("Respingo 2"), N_("Respingos"), "splat respingo", AK_SPLAT, 12, 2 },
    { "splat_3", N_("Respingo 3"), N_("Respingos"), "splat respingo", AK_SPLAT, 7, 3 },
    { "splat_4", N_("Respingo 4"), N_("Respingos"), "splat respingo", AK_SPLAT, 15, 4 },
    { "splat_5", N_("Respingo 5"), N_("Respingos"), "splat respingo", AK_SPLAT, 10, 5 },
    { "spray_1", N_("Spray 1"), N_("Respingos"), "spray", AK_SPRAY, 160, 11 },
    { "spray_2", N_("Spray 2"), N_("Respingos"), "spray", AK_SPRAY, 320, 12 },
    { "spray_3", N_("Spray 3"), N_("Respingos"), "spray", AK_SPRAY, 80, 13 },
    { "dots_1", N_("Pontinhos 1"), N_("Respingos"), "dots pontinhos", AK_DOTS, 40, 14 },
    { "dots_2", N_("Pontinhos 2"), N_("Respingos"), "dots pontinhos", AK_DOTS, 90, 15 },
    { "scratch_1", N_("Arranhão 1"), N_("Arranhões"), "scratch arranhão", AK_SCRATCH, 6, 21 },
    { "scratch_2", N_("Arranhão 2"), N_("Arranhões"), "scratch arranhão", AK_SCRATCH, 14, 22 },
    { "scratch_3", N_("Arranhão 3"), N_("Arranhões"), "scratch arranhão", AK_SCRATCH, 3, 23 },
    { "scratch_4", N_("Arranhão 4"), N_("Arranhões"), "scratch arranhão", AK_SCRATCH, 24, 24 },
    { "crack_1", N_("Rachadura 1"), N_("Rachaduras"), "crack rachadura", AK_CRACK, 5, 31 },
    { "crack_2", N_("Rachadura 2"), N_("Rachaduras"), "crack rachadura", AK_CRACK, 8, 32 },
    { "crack_3", N_("Rachadura 3"), N_("Rachaduras"), "crack rachadura", AK_CRACK, 12, 33 },
    { "crack_4", N_("Rachadura 4"), N_("Rachaduras"), "crack rachadura", AK_CRACK, 3, 34 },
    { "stain_1", N_("Mancha 1"), N_("Manchas"), "stain mancha", AK_STAIN, 0, 41 },
    { "stain_2", N_("Mancha 2"), N_("Manchas"), "stain mancha", AK_STAIN, 1, 42 },
    { "stain_3", N_("Mancha 3"), N_("Manchas"), "stain mancha", AK_STAIN, 2, 43 },
    { "stain_ring", N_("Mancha de anel"), N_("Manchas"), "stain ring mancha anel coffee café", AK_STAIN, 3, 44 },
    { "drip_1", N_("Escorrido 1"), N_("Escorridos"), "drip escorrido leak", AK_DRIP, 4, 51 },
    { "drip_2", N_("Escorrido 2"), N_("Escorridos"), "drip escorrido leak", AK_DRIP, 7, 52 },
    { "drip_3", N_("Escorrido 3"), N_("Escorridos"), "drip escorrido leak", AK_DRIP, 2, 53 },
    { "grunge_1", N_("Grunge 1"), N_("Sujeira"), "grunge sujeira dirt", AK_GRUNGE, 0, 61 },
    { "grunge_2", N_("Grunge 2"), N_("Sujeira"), "grunge sujeira dirt", AK_GRUNGE, 1, 62 },
    { "grunge_3", N_("Grunge 3"), N_("Sujeira"), "grunge sujeira dirt", AK_GRUNGE, 2, 63 },
    { "grunge_4", N_("Grunge 4"), N_("Sujeira"), "grunge sujeira dirt", AK_GRUNGE, 3, 64 },
    { "noise_1", N_("Ruído 1"), N_("Sujeira"), "noise ruído", AK_NOISE, 0, 65 },
    { "noise_2", N_("Ruído 2"), N_("Sujeira"), "noise ruído", AK_NOISE, 1, 66 },
    { "chalk_1", N_("Giz 1"), N_("Pincel"), "chalk giz", AK_CHALK, 0, 71 },
    { "chalk_2", N_("Giz 2"), N_("Pincel"), "chalk giz", AK_CHALK, 1, 72 },
    { "bristles_1", N_("Cerdas 1"), N_("Pincel"), "bristles cerdas", AK_BRISTLES, 24, 73 },
    { "bristles_2", N_("Cerdas 2"), N_("Pincel"), "bristles cerdas dry seco", AK_BRISTLES, 12, 74 },
    { "bristles_3", N_("Cerdas 3"), N_("Pincel"), "bristles cerdas", AK_BRISTLES, 40, 75 },
    { "stitch", N_("Ponto de costura"), N_("Tecido"), "stitch costura", AK_STITCH, 0, 0 },
    { "stitch_cross", N_("Ponto cruz"), N_("Tecido"), "stitch cross ponto cruz", AK_STITCH, 1, 0 },
    { "rope", N_("Corda"), N_("Tecido"), "rope corda", AK_ROPE, 0, 0 },
    { "bolt", N_("Parafuso"), N_("Mecânico"), "bolt parafuso screw", AK_BOLT, 0, 0 },
    { "bolt_cross", N_("Parafuso Phillips"), N_("Mecânico"), "bolt phillips parafuso", AK_BOLT, 1, 0 },
    { "rivet", N_("Rebite"), N_("Mecânico"), "rivet rebite", AK_BOLT, 2, 0 },
    { "hex_nut", N_("Porca sextavada"), N_("Mecânico"), "nut porca hexagon", AK_BOLT, 3, 0 },
    { "fingerprint", N_("Impressão digital"), N_("Orgânico"), "fingerprint digital", AK_FINGERPRINT, 0, 81 },
    { "pores_1", N_("Poros 1"), N_("Orgânico"), "pores poros skin pele", AK_PORES, 0, 82 },
    { "pores_2", N_("Poros 2"), N_("Orgânico"), "pores poros skin pele", AK_PORES, 1, 83 },
    { "leaf", N_("Folha"), N_("Orgânico"), "leaf folha", AK_LEAF, 0, 84 },
};
// clang-format on
#define ALPHA_COUNT ((int)(sizeof ALPHAS / sizeof ALPHAS[0]))

int texlib_alpha_count(void) { return ALPHA_COUNT; }
const char* texlib_alpha_id(int i) { return ALPHAS[i].id; }
const char* texlib_alpha_name(int i) { return ALPHAS[i].name; }
const char* texlib_alpha_category(int i) { return ALPHAS[i].cat; }
const char* texlib_alpha_tags(int i) { return ALPHAS[i].tags; }
int texlib_alpha_find(const char* id) {
    for (int i = 0; id && i < ALPHA_COUNT; i++)
        if (strcmp(ALPHAS[i].id, id) == 0) return i;
    return -1;
}

static unsigned rng_next(unsigned* s) {
    unsigned x = *s ? *s : 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}
static float rnd(unsigned* s) { return (rng_next(s) & 0xffffff) / 16777215.0f; }

static float hashf(int x, int y, unsigned seed) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xffffff) / 16777215.0f;
}
static float vnoise(float x, float y, unsigned seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float tx = x - x0, ty = y - y0;
    tx = tx * tx * (3 - 2 * tx);
    ty = ty * ty * (3 - 2 * ty);
    float a = hashf(x0, y0, seed), b = hashf(x0 + 1, y0, seed), c = hashf(x0, y0 + 1, seed), d = hashf(x0 + 1, y0 + 1, seed);
    return (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty;
}
static float fbm(float x, float y, int oct, unsigned seed) {
    float s = 0, a = .5f, n = 0;
    for (int o = 0; o < oct; o++) {
        s += vnoise(x, y, seed + (unsigned)o * 17u) * a;
        n += a;
        x *= 2;
        y *= 2;
        a *= .5f;
    }
    return s / n;
}
static float smooth_edge(float d, float w) { // 1 inside (d < 0), soft over w
    float t = 0.5f - d / w;
    return t < 0 ? 0 : t > 1 ? 1 : t * t * (3 - 2 * t);
}
static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    float l2 = vx * vx + vy * vy, t = l2 > 0 ? (wx * vx + wy * vy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float dx = px - (ax + vx * t), dy = py - (ay + vy * t);
    return sqrtf(dx * dx + dy * dy);
}
static float poly_sdf(float x, float y, int n, float r, float rot) {
    float a = atan2f(y, x) - rot, sector = 6.2831853f / n;
    float k = cosf(sector * 0.5f);
    float t = fmodf(a + 6.2831853f * 4, sector) - sector * 0.5f;
    float d = sqrtf(x * x + y * y) * cosf(t);
    return d - r * k;
}

static void max_into(float* img, int x, int y, float v) {
    if (x < 0 || y < 0 || x >= AS || y >= AS) return;
    float* p = &img[(size_t)y * AS + x];
    if (v > *p) *p = v;
}

static void stamp_disc(float* img, float cx, float cy, float r, float soft) {
    int x0 = (int)floorf(cx - r - 2), x1 = (int)ceilf(cx + r + 2), y0 = (int)floorf(cy - r - 2), y1 = (int)ceilf(cy + r + 2);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = x + .5f - cx, dy = y + .5f - cy;
            max_into(img, x, y, smooth_edge(sqrtf(dx * dx + dy * dy) - r, soft));
        }
}

static void stamp_line(float* img, float ax, float ay, float bx, float by, float w, float soft) {
    int x0 = (int)floorf(fminf(ax, bx) - w - 2), x1 = (int)ceilf(fmaxf(ax, bx) + w + 2);
    int y0 = (int)floorf(fminf(ay, by) - w - 2), y1 = (int)ceilf(fmaxf(ay, by) + w + 2);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) max_into(img, x, y, smooth_edge(seg_dist(x + .5f, y + .5f, ax, ay, bx, by) - w, soft));
}

bool texlib_alpha_make(int i, TexImage* out) {
    if (i < 0 || i >= ALPHA_COUNT || !teximage_alloc(out, AS, AS, 1)) return false;
    const AlphaDef* a = &ALPHAS[i];
    float* img = out->data;
    unsigned s = a->seed * 2654435761u + 1u;
    const float c = AS * 0.5f, R = AS * 0.42f;
    switch (a->kind) {
    case AK_SQUARE:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float d = fmaxf(fabsf(x + .5f - c), fabsf(y + .5f - c)) - R;
                img[y * AS + x] = smooth_edge(d, 2);
            }
        break;
    case AK_POLY:
    case AK_STAR:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c;
                float d;
                if (a->kind == AK_POLY) d = poly_sdf(px, py, a->n, R, 1.5707963f);
                else { // star: radius varies with the angle between an outer and an inner one
                    float ang = atan2f(py, px) - 1.5707963f, sector = 6.2831853f / a->n;
                    float t = fabsf(fmodf(ang + 6.2831853f * 4, sector) / sector - 0.5f) * 2.0f; // 1 at a point
                    float rr = R * (0.45f + 0.55f * t * t);
                    d = sqrtf(px * px + py * py) - rr;
                }
                img[y * AS + x] = smooth_edge(d, 2);
            }
        break;
    case AK_RING:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, d = fabsf(sqrtf(px * px + py * py) - R * 0.8f) - R * 0.15f;
                img[y * AS + x] = smooth_edge(d, 2);
            }
        break;
    case AK_CROSS:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = fabsf(x + .5f - c), py = fabsf(y + .5f - c);
                float d = fminf(fmaxf(px - R * 0.22f, py - R), fmaxf(py - R * 0.22f, px - R));
                img[y * AS + x] = smooth_edge(d, 2);
            }
        break;
    case AK_HEART:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = (x + .5f - c) / R, py = (y + .5f - c) / R * 1.1f + 0.15f;
                float v = powf(px * px + py * py - 0.6f, 3) - px * px * py * py * py * 0.9f;
                img[y * AS + x] = v <= 0 ? 1.0f : 0.0f;
            }
        break;
    case AK_GRADIENT:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) img[y * AS + x] = (float)y / (AS - 1);
        break;
    case AK_SPLAT: {
        stamp_disc(img, c, c, R * 0.45f, 3);
        for (int k = 0; k < a->n; k++) {
            float ang = rnd(&s) * 6.2831853f, dist = R * (0.35f + rnd(&s) * 0.55f), r = R * (0.05f + rnd(&s) * 0.14f);
            float ex = c + cosf(ang) * dist, ey = c + sinf(ang) * dist;
            stamp_line(img, c + cosf(ang) * R * 0.3f, c + sinf(ang) * R * 0.3f, ex, ey, r * 0.5f, 3);
            stamp_disc(img, ex, ey, r, 2);
            if (rnd(&s) > 0.5f) stamp_disc(img, c + cosf(ang) * (dist + r * 2.5f), c + sinf(ang) * (dist + r * 2.5f), r * 0.4f, 2);
        }
        for (int y = 0; y < AS; y++) // a ragged edge
            for (int x = 0; x < AS; x++) {
                float v = img[y * AS + x];
                img[y * AS + x] = v > 0 ? fminf(1.0f, v * (0.85f + 0.3f * fbm(x * 0.05f, y * 0.05f, 3, a->seed))) : 0;
            }
        break;
    }
    case AK_SPRAY:
    case AK_DOTS:
        for (int k = 0; k < a->n; k++) {
            float ang = rnd(&s) * 6.2831853f, dist = sqrtf(rnd(&s)) * R;
            float r = a->kind == AK_SPRAY ? 0.8f + rnd(&s) * 2.5f : 2 + rnd(&s) * 7;
            stamp_disc(img, c + cosf(ang) * dist, c + sinf(ang) * dist, r, 1.5f);
        }
        break;
    case AK_SCRATCH:
        for (int k = 0; k < a->n; k++) {
            float ang = 0.3f + (rnd(&s) - 0.5f) * 0.6f, len = R * (0.6f + rnd(&s) * 1.2f);
            float ox = c + (rnd(&s) - 0.5f) * R * 1.4f, oy = c + (rnd(&s) - 0.5f) * R * 1.4f;
            float dx = cosf(ang) * len * 0.5f, dy = sinf(ang) * len * 0.5f;
            stamp_line(img, ox - dx, oy - dy, ox + dx, oy + dy, 0.6f + rnd(&s) * 1.4f, 1.5f);
        }
        break;
    case AK_CRACK: { // random walks branching from the center
        for (int b = 0; b < a->n; b++) {
            float x = c, y = c, ang = rnd(&s) * 6.2831853f, w = 2.5f;
            int steps = 18 + (int)(rnd(&s) * 20);
            for (int k = 0; k < steps; k++) {
                float nx = x + cosf(ang) * 6, ny = y + sinf(ang) * 6;
                stamp_line(img, x, y, nx, ny, w, 1.2f);
                x = nx;
                y = ny;
                ang += (rnd(&s) - 0.5f) * 0.9f;
                w *= 0.95f;
                if ((x - c) * (x - c) + (y - c) * (y - c) > R * R) break;
            }
        }
        break;
    }
    case AK_STAIN:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py) / R;
                float n = fbm(x * 0.02f, y * 0.02f, 4, a->seed);
                float edge = r - (0.7f + 0.35f * (n - 0.5f) * 2);
                float v;
                if (a->n == 3) v = smooth_edge(fabsf(edge + 0.05f) - 0.04f, 0.04f) * 0.9f; // a ring
                else v = smooth_edge(edge, 0.08f) * (0.5f + 0.5f * fbm(x * 0.06f, y * 0.06f, 3, a->seed + 9)) +
                         smooth_edge(fabsf(edge) - 0.02f, 0.03f) * 0.4f;
                img[y * AS + x] = fminf(1.0f, v);
            }
        break;
    case AK_DRIP: {
        for (int k = 0; k < a->n; k++) {
            float x = c + (rnd(&s) - 0.5f) * R * 1.4f, len = R * (0.6f + rnd(&s) * 1.2f), w = 4 + rnd(&s) * 8;
            float top = c + R * 0.9f;
            stamp_line(img, x, top, x + (rnd(&s) - 0.5f) * 6, top - len, w * 0.5f, 2);
            stamp_disc(img, x, top - len, w * 0.7f, 2);
        }
        for (int x = 0; x < AS; x++) // the band they hang from
            for (int y = (int)(c + R * 0.8f); y < (int)(c + R); y++) max_into(img, x, y, 0.9f * smooth_edge(fabsf(x + .5f - c) - R, 4));
        break;
    }
    case AK_GRUNGE:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py) / R;
                float n = fbm(x * (0.02f + a->n * 0.01f), y * (0.02f + a->n * 0.01f), 5, a->seed);
                float v = (n - 0.45f) * 4.0f;
                v = v < 0 ? 0 : v > 1 ? 1 : v;
                img[y * AS + x] = v * smooth_edge(r - 0.85f, 0.2f);
            }
        break;
    case AK_NOISE:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py) / R;
                float n = a->n ? hashf(x, y, a->seed) : fbm(x * 0.08f, y * 0.08f, 3, a->seed);
                img[y * AS + x] = n * smooth_edge(r - 0.9f, 0.15f);
            }
        break;
    case AK_CHALK:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py) / R;
                float grain = hashf(x, y, a->seed) * 0.6f + fbm(x * 0.1f, y * 0.1f, 2, a->seed) * 0.6f;
                img[y * AS + x] = (grain > 0.55f - a->n * 0.1f ? 1.0f : 0.0f) * smooth_edge(r - 0.9f, 0.1f);
            }
        break;
    case AK_BRISTLES:
        for (int k = 0; k < a->n; k++) {
            float x = c + (rnd(&s) - 0.5f) * R * 1.7f, w = 1.5f + rnd(&s) * 3.5f, len = R * (0.4f + rnd(&s) * 0.5f);
            stamp_line(img, x, c - len, x, c + len, w, 1.5f);
        }
        break;
    case AK_STITCH:
        if (a->n == 1) {
            stamp_line(img, c - R * 0.6f, c - R * 0.6f, c + R * 0.6f, c + R * 0.6f, R * 0.08f, 2);
            stamp_line(img, c - R * 0.6f, c + R * 0.6f, c + R * 0.6f, c - R * 0.6f, R * 0.08f, 2);
        } else {
            stamp_line(img, c - R * 0.7f, c, c + R * 0.7f, c, R * 0.12f, 2);
        }
        break;
    case AK_BOLT:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py);
                float v = a->n == 3 ? smooth_edge(poly_sdf(px, py, 6, R * 0.9f, 0), 2) * (1.0f - smooth_edge(r - R * 0.4f, 2))
                                    : smooth_edge(r - R * 0.9f, 2) * (0.7f + 0.3f * (1.0f - r / R)); // a dome
                if (a->n == 0) v *= 1.0f - smooth_edge(fabsf(py) - R * 0.09f, 2) * (r < R * 0.75f); // a slot
                if (a->n == 1) v *= 1.0f - smooth_edge(fminf(fabsf(px), fabsf(py)) - R * 0.08f, 2) * (r < R * 0.6f);
                img[y * AS + x] = v;
            }
        break;
    case AK_FINGERPRINT:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = (x + .5f - c) / R, py = (y + .5f - c) / R * 0.8f, r = sqrtf(px * px + py * py);
                float warp = fbm(x * 0.02f, y * 0.02f, 2, a->seed) * 0.3f;
                float ridges = 0.5f + 0.5f * sinf((r + warp) * 55.0f);
                img[y * AS + x] = (ridges > 0.5f ? 1.0f : 0.0f) * smooth_edge(r - 0.95f, 0.1f);
            }
        break;
    case AK_ROPE:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float py = (y + .5f - c) / (R * 0.35f);
                float band = fabsf(py) < 1 ? 1.0f : 0.0f;
                float twist = 0.5f + 0.5f * sinf((x * 0.12f + py * 2.0f));
                img[y * AS + x] = band * (0.4f + 0.6f * twist);
            }
        break;
    case AK_PORES:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = x + .5f - c, py = y + .5f - c, r = sqrtf(px * px + py * py) / R;
                float n = hashf(x / (3 + a->n * 2), y / (3 + a->n * 2), a->seed);
                img[y * AS + x] = (n > 0.85f ? 1.0f : 0.0f) * smooth_edge(r - 0.9f, 0.2f);
            }
        break;
    case AK_LEAF:
        for (int y = 0; y < AS; y++)
            for (int x = 0; x < AS; x++) {
                float px = (x + .5f - c) / R, py = (y + .5f - c) / R;
                float w = 0.45f * (1.0f - py * py) * (py > -1 && py < 1);
                float v = fabsf(px) < w ? 1.0f : 0.0f;
                if (fabsf(px) < 0.02f && py > -1.1f && py < 1) v = 0.6f; // the vein
                img[y * AS + x] = v;
            }
        break;
    default: break;
    }
    return true;
}
