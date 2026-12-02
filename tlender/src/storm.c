// The World's weather (storm.h): the wind, the storm cells where they are at a time, the strikes of lightning (their
// timing, their channels), the kernel's block of the lightning, the scene's storm lamps and the weather the rain reads.
#include "storm.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define STORM_PURE_ONLY
#include "kernel/kernel_types.h"
#include "kernel/kernel_storm.h"
#include "scene.h"
#include "shgroup.h"
#include "sky.h"
#include "world.h"

#define ST_PI 3.14159265358979323846f

static uint32_t sh(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static uint32_t sh2(uint32_t a, uint32_t b) { return sh(a * 0x9e3779b9u ^ sh(b + 0x632be5abu)); }
static float shf(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }
static float sat(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
static float smooth(float a, float b, float x) {
    float t = sat((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

void storm_settings_default(StormSettings* s) {
    memset(s, 0, sizeof *s);
    s->gusts = 0.0f;
    s->gust_period = 8.0f;
    s->shear = 0.0f; // none: the layer moves as one (storms set it)
    s->veer = 0.0f;
    s->cells = false;
    s->cell_count = 1;
    s->seed = 1;
    s->distance = 18000.0f;
    s->azimuth = 0.5f * ST_PI; // +Y: in front of Blender's default camera
    s->radius = 4500.0f;
    s->base = 900.0f;
    s->top = 11500.0f;
    s->spread = 9000.0f;
    s->intensity = 0.85f;
    s->darkness = 0.7f;
    s->definition = 0.7f;
    s->motion = 0.6f;
    s->anvil = true;
    s->anvil_size = 22000.0f;
    s->anvil_thickness = 1600.0f;
    s->overshoot = true;
    s->shelf = false;
    s->shelf_size = 1.6f;
    s->shelf_height = 350.0f;
    s->mammatus = false;
    s->mammatus_size = 1400.0f;
    s->mammatus_depth = 650.0f;
    s->shafts = true;
    s->shaft_density = 1.0f;
    s->shaft_width = 0.8f;
    s->virga = 0.0f;
    s->lightning = false;
    s->random = true;
    s->frequency = 6.0f;
    s->lseed = 1;
    s->ic_share = 0.5f;
    s->lintensity = 1.0f;
    s->color[0] = 0.78f, s->color[1] = 0.84f, s->color[2] = 1.0f; // the channel's blue-white (hot plasma, ~25000 K)
    s->branching = 0.6f;
    s->duration = 0.35f;
    s->strokes = 4;
    s->area = 4000.0f;
    s->ldistance = 12000.0f;
    s->lazimuth = 0.5f * ST_PI;
    s->width = 8.0f; // the bright core with its glare (the real channel is cm wide)
    s->glow = 1.0f;
    s->flash_radius = 2500.0f;
    s->light_scene = true;
    s->scene_light = 20.0f;
}

// --- Wind ---------------------------------------------------------------------------------------------------------
// Smooth 1D value noise (0..1).
static float vnoise1(float x, uint32_t seed) {
    float f = floorf(x), t = x - f;
    int i = (int)f;
    float a = shf(sh2((uint32_t)i, seed)), b = shf(sh2((uint32_t)(i + 1), seed));
    t = t * t * (3.0f - 2.0f * t);
    return a + (b - a) * t;
}

// The gusts' factor at a time: mostly near the mean, short peaks up to 1 + gusts, lulls a little below.
static float gust_factor(const StormSettings* st, float t) {
    if (st->gusts <= 0.0f) return 1.0f;
    float period = st->gust_period > 0.1f ? st->gust_period : 8.0f;
    float n = 0.65f * vnoise1(t / period, 17u) + 0.35f * vnoise1(t * 2.7f / period, 29u);
    return 1.0f + st->gusts * (1.25f * smooth(0.45f, 0.9f, n) - 0.25f);
}

vec3 storm_wind(const StormSettings* st, float wind_dir, float wind_speed, float height, float t) {
    float k = sat(height / 10000.0f);
    float speed = wind_speed * (1.0f + (st ? st->shear : 0.0f) * k);
    float dir = wind_dir + (st ? st->veer : 0.0f) * k;
    if (st && height < 3000.0f) speed *= 1.0f + (gust_factor(st, t) - 1.0f) * (1.0f - height / 3000.0f);
    return v3(cosf(dir) * speed, sinf(dir) * speed, 0.0f);
}

// --- Cells --------------------------------------------------------------------------------------------------------
static void resolve_cells(const StormSettings* st, float wind_dir, float wind_speed, float t, SkyStorm* o) {
    vec3 steer = storm_wind(st, wind_dir, wind_speed, 4000.0f, 0.0f);
    float sl = sqrtf(steer.x * steer.x + steer.y * steer.y);
    o->move_x = sl > 1e-3f ? steer.x / sl : cosf(wind_dir);
    o->move_y = sl > 1e-3f ? steer.y / sl : sinf(wind_dir);
    vec3 g = storm_wind(st, wind_dir, wind_speed, 0.0f, t), top = storm_wind(st, wind_dir, wind_speed, 10000.0f, 0.0f);
    o->wind_x = g.x, o->wind_y = g.y;
    o->shear_x = top.x - g.x, o->shear_y = top.y - g.y;
    o->cell_count = 0;
    if (!st->cells) return;
    float in = sat(st->intensity);
    float mx = steer.x * st->motion * t, my = steer.y * st->motion * t;
    float cx = cosf(st->azimuth) * st->distance + mx, cy = sinf(st->azimuth) * st->distance + my;
    float px = -o->move_y, py = o->move_x; // across the motion: a line of cells
    int n = st->cell_count < 1 ? 1 : st->cell_count > STORM_MAX_CELLS ? STORM_MAX_CELLS : st->cell_count;
    float depth = fmaxf(st->top - st->base, 1000.0f);
    for (int i = 0; i < n; i++) {
        SkyStormCell* c = &o->cell[i];
        uint32_t h = sh2((uint32_t)st->seed, (uint32_t)i + 101u);
        float along = 0.0f, across = 0.0f, size = 1.0f, tall = 1.0f;
        if (i > 0) {
            int k = (i + 1) / 2;
            across = (i & 1 ? 1.0f : -1.0f) * (float)k * st->spread * (0.85f + 0.3f * shf(h));
            along = (shf(sh(h)) - 0.5f) * 0.5f * st->spread;
            size = 0.55f + 0.35f * shf(sh(h + 7u));
            tall = 0.78f + 0.17f * shf(sh(h + 13u));
        }
        c->x = cx + px * across + o->move_x * along;
        c->y = cy + py * across + o->move_y * along;
        c->radius = fmaxf(st->radius * size * (0.65f + 0.35f * in), 200.0f);
        c->base = fmaxf(st->base, 50.0f);
        c->top = c->base + depth * tall * (0.55f + 0.45f * in);
        o->cell_count++;
    }
}

// --- Strikes ------------------------------------------------------------------------------------------------------
typedef struct StrikeTiming {
    float leader, tau, cc_amp, cc_tau;
    int n;
    float off[STORM_STROKES], amp[STORM_STROKES];
} StrikeTiming;

// A strike's leader, return strokes and continuing current from its seed (real flashes: a ~30 ms stepped leader, 3-4
// strokes 40-80 ms apart, the first the brightest; intra-cloud flashes softer and longer).
static void strike_timing(const SkyStorm* st, const SkyStrike* k, StrikeTiming* o) {
    memset(o, 0, sizeof *o);
    float ds = fmaxf(st->l_duration, 0.02f) / 0.35f;
    uint32_t h = sh(k->seed ^ 0x5bd1e995u);
    int maxs = st->l_strokes < 1 ? 1 : st->l_strokes > STORM_STROKES ? STORM_STROKES : st->l_strokes;
    if (k->kind == STORM_CLOUD_GROUND) {
        o->leader = (0.025f + 0.025f * shf(h)) * fminf(ds, 2.0f);
        o->tau = 0.022f * ds;
        o->n = 1 + (int)(powf(shf(sh(h + 1u)), 0.6f) * (float)maxs);
        if (o->n > maxs) o->n = maxs;
        float at = 0.0f;
        for (int i = 0; i < o->n; i++) {
            uint32_t hi = sh(h + 31u * (uint32_t)(i + 2));
            if (i > 0) at += (0.035f + 0.06f * shf(hi)) * ds;
            o->off[i] = at;
            o->amp[i] = i == 0 ? 1.0f : 0.35f + 0.5f * shf(sh(hi));
        }
        if (shf(sh(h + 3u)) < 0.45f) o->cc_amp = 0.12f, o->cc_tau = 0.12f * ds;
    } else {
        o->leader = 0.0f;
        o->tau = 0.05f * ds;
        o->n = 1 + (int)(shf(sh(h + 1u)) * 2.99f);
        if (o->n > maxs) o->n = maxs;
        float at = 0.0f;
        for (int i = 0; i < o->n; i++) {
            uint32_t hi = sh(h + 31u * (uint32_t)(i + 2));
            if (i > 0) at += (0.06f + 0.1f * shf(hi)) * ds;
            o->off[i] = at;
            o->amp[i] = 0.6f + 0.4f * shf(sh(hi));
        }
        o->cc_amp = 0.25f, o->cc_tau = 0.15f * ds;
    }
}

static float strike_length(const SkyStorm* st) { return fmaxf(st->l_duration, 0.02f) / 0.35f * 0.9f + 0.15f; }

static int cmp_strike(const void* a, const void* b) {
    float x = ((const SkyStrike*)a)->t0, y = ((const SkyStrike*)b)->t0;
    return x < y ? -1 : x > y;
}

// The cloud base and the in-cloud height of a strike at (x, y): its cell's, or the layer's.
static void strike_heights(const SkyStorm* o, float x, float y, float layer_base, float* base, float* mid) {
    *base = layer_base;
    *mid = layer_base + 1500.0f;
    float best = 1e30f;
    for (int i = 0; i < o->cell_count; i++) {
        const SkyStormCell* c = &o->cell[i];
        float d = ((x - c->x) * (x - c->x) + (y - c->y) * (y - c->y)) / (c->radius * c->radius);
        if (d < best) best = d, *base = c->base, *mid = c->base + 0.4f * (c->top - c->base);
    }
}

static void add_strike(const StormSettings* st, const SkyStorm* o, float layer_base, float t0, float x, float y, int kind, float intensity,
                       uint32_t seed, SkyStrike* out) {
    memset(out, 0, sizeof *out);
    out->t0 = t0;
    out->x = x, out->y = y;
    out->kind = kind;
    out->intensity = intensity;
    out->seed = seed;
    float base, mid;
    strike_heights(o, x, y, layer_base, &base, &mid);
    if (kind == STORM_CLOUD_GROUND) {
        out->z0 = 0.0f, out->z1 = base;
        float a = shf(sh(seed + 5u)) * 2.0f * ST_PI, r = 0.35f * base * shf(sh(seed + 9u));
        out->tx = cosf(a) * r, out->ty = sinf(a) * r;
    } else {
        out->z0 = out->z1 = mid;
    }
    (void)st;
}

static void resolve_strikes(const struct Scene* s, const StormSettings* st, SkyStorm* o, float layer_base, double t0, double t1) {
    o->strike_count = 0;
    if (!st->lightning) return;
    SkyStrike tmp[64];
    int n = 0;
    double from = t0 - strike_length(o), to = t1;
    float fps = s && s->fps > 0.0f ? s->fps : 24.0f;
    // at random: a Poisson process (a rate per minute) in slots of a second, placed around the cells
    float rate = fmaxf(st->frequency, 0.0f) / 60.0f;
    if (st->random && rate > 0.0f) {
        for (long slot = (long)floor(from); slot <= (long)floor(to) && n < 64; slot++) {
            uint32_t h = sh2((uint32_t)st->lseed * 7919u + 3u, (uint32_t)(slot + 1000000));
            float u = shf(h), p = expf(-rate), cdf = p;
            int count = 0;
            while (u > cdf && count < 6) { // the slot's count
                count++;
                p *= rate / (float)count;
                cdf += p;
            }
            for (int j = 0; j < count && n < 64; j++) {
                uint32_t hj = sh(h + 977u * (uint32_t)(j + 1));
                double tt = (double)slot + shf(hj);
                if (tt < from || tt > to) continue;
                int kind = shf(sh(hj + 1u)) < st->ic_share ? STORM_INTRA_CLOUD : STORM_CLOUD_GROUND;
                float x, y, a = shf(sh(hj + 2u)) * 2.0f * ST_PI, rr = sqrtf(shf(sh(hj + 3u)));
                if (o->cell_count > 0) {
                    int ci = (int)(shf(sh(hj + 4u)) * (float)o->cell_count);
                    if (ci >= o->cell_count) ci = o->cell_count - 1;
                    const SkyStormCell* c = &o->cell[ci];
                    float r = (0.85f * c->radius + 0.5f * st->area) * rr;
                    x = c->x + cosf(a) * r, y = c->y + sinf(a) * r;
                } else {
                    float cx = cosf(st->lazimuth) * st->ldistance, cy = sinf(st->lazimuth) * st->ldistance;
                    x = cx + cosf(a) * st->area * rr, y = cy + sinf(a) * st->area * rr;
                }
                float inten = 0.6f + 0.8f * shf(sh(hj + 6u));
                add_strike(st, o, layer_base, (float)tt, x, y, kind, inten, sh(hj + 8u), &tmp[n++]);
            }
        }
    }
    // keys
    for (int i = 0; i < st->key_count && i < STORM_MAX_KEYS && n < 64; i++) {
        const StormKey* k = &st->keys[i];
        double tt = (double)(k->frame - 1.0f) / fps;
        if (tt < from || tt > to) continue;
        float x = cosf(k->azimuth) * k->distance, y = sinf(k->azimuth) * k->distance;
        add_strike(st, o, layer_base, (float)tt, x, y, k->kind, k->intensity > 0.0f ? k->intensity : 1.0f,
                   sh2((uint32_t)k->seed + 1u, (uint32_t)i), &tmp[n++]);
    }
    qsort(tmp, (size_t)n, sizeof *tmp, cmp_strike);
    if (n > STORM_SKY_STRIKES) n = STORM_SKY_STRIKES;
    memcpy(o->strike, tmp, sizeof *tmp * (size_t)n);
    o->strike_count = n;
}

void storm_resolve(const struct Scene* s, const StormSettings* st, float wind_dir, float wind_speed, float t, double t0, double t1,
                   SkyStorm* o) {
    memset(o, 0, sizeof *o);
    if (!st) return;
    resolve_cells(st, wind_dir, wind_speed, t, o);
    o->darkness = sat(st->darkness);
    o->definition = sat(st->definition);
    o->intensity = sat(st->intensity);
    o->anvil = st->anvil, o->overshoot = st->overshoot, o->shelf = st->shelf, o->mammatus = st->mammatus, o->shafts = st->shafts;
    o->anvil_size = fmaxf(st->anvil_size, 0.0f), o->anvil_thickness = fmaxf(st->anvil_thickness, 50.0f);
    o->shelf_size = fmaxf(st->shelf_size, 0.0f), o->shelf_height = fmaxf(st->shelf_height, 0.0f);
    o->mammatus_size = fmaxf(st->mammatus_size, 100.0f), o->mammatus_depth = fmaxf(st->mammatus_depth, 0.0f);
    o->shaft_density = fmaxf(st->shaft_density, 0.0f), o->shaft_width = fmaxf(st->shaft_width, 0.05f), o->virga = sat(st->virga);
    if (!st->lightning) return;
    float li = fmaxf(st->lintensity, 0.0f);
    for (int k = 0; k < 3; k++) o->l_rgb[k] = fmaxf(st->color[k], 0.0f) * li * 2500.0f; // the channel: far brighter than a lit cloud
    o->l_glow = fmaxf(st->glow, 0.0f) * li * 0.8f;
    o->l_width = fmaxf(st->width, 0.1f);
    o->l_radius = fmaxf(st->flash_radius, 50.0f);
    o->l_branching = sat(st->branching);
    o->l_duration = fmaxf(st->duration, 0.02f);
    o->l_strokes = st->strokes;
    o->l_frame_dt = 1.0f / (s && s->fps > 0.0f ? s->fps : 24.0f);
    float layer_base = 1500.0f;
    if (s && s->world.tree) {
        NodeTree* flat = NULL; // a Sky inside a node group counts
        const NodeTree* t = shgroup_view(s->world.tree, &flat);
        int node = sky_world_node(t);
        if (node >= 0 && t->nodes[node].type == NODE_SKY) layer_base = t->nodes[node].in[SKYIN_CLOUD_ALTITUDE][0];
        free(flat);
    }
    resolve_strikes(s, st, o, layer_base, t0, t1);
}

void storm_strike_flash_cpu(const SkyStorm* st, int strike, float t, float dt, float* main, float* first, float* progress) {
    const SkyStrike* k = &st->strike[strike];
    StrikeTiming m;
    strike_timing(st, k, &m);
    vec3 f = storm_flash_terms(t - k->t0, dt, m.leader, m.tau, m.n, m.off[0], m.off[1], m.off[2], m.off[3], m.off[4], m.off[5], m.amp[0],
                               m.amp[1], m.amp[2], m.amp[3], m.amp[4], m.amp[5], m.cc_amp, m.cc_tau);
    if (main) *main = f.x * k->intensity;
    if (first) *first = f.y * k->intensity;
    if (progress) *progress = f.z;
}

// --- Channels -----------------------------------------------------------------------------------------------------
static vec3 rnd_dir2(uint32_t h) {
    float a = shf(h) * 2.0f * ST_PI;
    return v3(cosf(a), sinf(a), 0.0f);
}

// A tortuous path of n steps from a to b (a random walk tied to both ends: a Brownian bridge), into seg.
static int walk(vec3 a, vec3 b, int n, float tort, int level, float ztop, uint32_t seed, StormSegment* seg, int count, int cap, vec3* pts) {
    vec3 d = v3_sub(b, a);
    float step = v3_len(d) / (float)n;
    vec3 off[64];
    vec3 r = v3(0, 0, 0);
    if (n > 63) n = 63;
    off[0] = r;
    for (int k = 1; k <= n; k++) {
        vec3 j = rnd_dir2(sh(seed + 131u * (uint32_t)k));
        float m = step * tort * (0.4f + 0.8f * shf(sh(seed + 37u * (uint32_t)k)));
        r = v3_add(v3_scale(r, 0.75f), v3_scale(j, m));
        off[k] = r;
    }
    for (int k = 0; k <= n; k++) {
        float f = (float)k / (float)n;
        vec3 p = v3_add(a, v3_scale(d, f));
        p = v3_add(p, v3_sub(off[k], v3_scale(off[n], f))); // ends pinned
        pts[k] = p;
    }
    for (int k = 1; k <= n && count < cap; k++) {
        StormSegment* s = &seg[count++];
        s->a = pts[k - 1], s->b = pts[k];
        s->level = level;
        s->arrival = ztop > 0.0f ? sat((ztop - fminf(s->a.z, s->b.z)) / ztop) : 1.0f;
    }
    return count;
}

int storm_channel(const SkyStorm* st, int strike, StormSegment* seg, int cap) {
    const SkyStrike* k = &st->strike[strike];
    if (k->kind != STORM_CLOUD_GROUND || cap <= 0) return 0;
    if (cap > STORM_SEGS) cap = STORM_SEGS;
    vec3 top = v3(k->x + k->tx, k->y + k->ty, k->z1), ground = v3(k->x, k->y, k->z0);
    int nmain = 22;
    vec3 pts[64];
    int count = walk(top, ground, nmain, 0.75f, 0, k->z1, k->seed, seg, 0, cap, pts);
    vec3 mainp[64];
    memcpy(mainp, pts, sizeof(vec3) * (size_t)(nmain + 1));
    float step = v3_len(v3_sub(ground, top)) / (float)nmain;
    // branches from the main channel's upper part, mostly downward and outward, some branching again
    for (int i = 1; i < nmain - 3 && count < cap; i++) {
        uint32_t h = sh2(k->seed, (uint32_t)i * 17u + 3u);
        float f = (float)i / (float)nmain;
        if (shf(h) > st->l_branching * 0.55f * (1.1f - f)) continue;
        int nb = 2 + (int)(shf(sh(h + 1u)) * 6.0f * (1.0f - f) + 0.5f);
        vec3 out = rnd_dir2(sh(h + 2u));
        float len = step * (float)nb;
        vec3 end = v3_add(mainp[i], v3(out.x * len * 0.7f, out.y * len * 0.7f, -len * (0.55f + 0.3f * shf(sh(h + 3u)))));
        if (end.z < 0.0f) end.z = 0.0f;
        vec3 bp[64];
        int before = count;
        count = walk(mainp[i], end, nb, 0.6f, 1, k->z1, sh(h + 4u), seg, count, cap, bp);
        // a sub-branch now and then
        if (count < cap && nb >= 3 && shf(sh(h + 5u)) < st->l_branching * 0.5f) {
            int j = 1 + (int)(shf(sh(h + 6u)) * (float)(nb - 2));
            vec3 o2 = rnd_dir2(sh(h + 7u));
            float l2 = step * 2.5f;
            vec3 e2 = v3_add(bp[j], v3(o2.x * l2 * 0.7f, o2.y * l2 * 0.7f, -l2 * 0.6f));
            if (e2.z < 0.0f) e2.z = 0.0f;
            vec3 tmp[64];
            count = walk(bp[j], e2, 3, 0.5f, 2, k->z1, sh(h + 8u), seg, count, cap, tmp);
        }
        (void)before;
    }
    return count;
}

// --- The kernel's block -----------------------------------------------------------------------------------------------
static vec3 plane_u(vec3 n) {
    vec3 t = fabsf(n.z) < 0.999f ? v3(-n.y, n.x, 0.0f) : v3(1.0f, 0.0f, 0.0f);
    float l = v3_len(t);
    return l > 0.0f ? v3_scale(t, 1.0f / l) : v3(1, 0, 0);
}

static vec3 unit(vec3 v) {
    float l = v3_len(v);
    return l > 0.0f ? v3_scale(v, 1.0f / l) : v3(0, 0, 1);
}

int storm_kernel_block(const SkyStorm* st, float haze, float* out, int cap) {
    if (st->strike_count <= 0 || cap < LTB_HEADER) return 0;
    memset(out, 0, sizeof(float) * LTB_HEADER);
    out[LTB_DT] = st->l_frame_dt > 0.0f ? st->l_frame_dt : 1.0f / 24.0f;
    out[LTB_HAZE] = haze;
    int at = LTB_HEADER, count = 0;
    StormSegment seg[STORM_SEGS];
    for (int i = 0; i < st->strike_count && i < STORM_KERNEL_STRIKES; i++) {
        const SkyStrike* k = &st->strike[i];
        int ns = storm_channel(st, i, seg, STORM_SEGS);
        if (at + STK_SIZE + ns * SEG_SIZE > cap) break;
        float* h = out + at;
        memset(h, 0, sizeof(float) * STK_SIZE);
        StrikeTiming m;
        strike_timing(st, k, &m);
        h[STK_T0] = k->t0;
        h[STK_LEADER] = m.leader;
        h[STK_TAU] = m.tau;
        h[STK_N] = (float)m.n;
        for (int j = 0; j < STORM_STROKES; j++) h[STK_OFF + j] = m.off[j], h[STK_AMP + j] = m.amp[j];
        h[STK_CC_AMP] = m.cc_amp, h[STK_CC_TAU] = m.cc_tau;
        for (int c = 0; c < 3; c++) h[STK_RGB + c] = st->l_rgb[c] * k->intensity;
        h[STK_GLOW] = st->l_glow * k->intensity * (k->kind == STORM_INTRA_CLOUD ? 1.3f : 1.0f);
        vec3 center = k->kind == STORM_CLOUD_GROUND ? v3(k->x + k->tx, k->y + k->ty, k->z1 + 350.0f) : v3(k->x, k->y, k->z0);
        h[STK_CENTER] = center.x, h[STK_CENTER + 1] = center.y, h[STK_CENTER + 2] = center.z;
        h[STK_RADIUS] = st->l_radius * (k->kind == STORM_INTRA_CLOUD ? 1.4f : 1.0f);
        h[STK_KIND] = (float)k->kind;
        vec3 mid = v3(k->x + 0.5f * k->tx, k->y + 0.5f * k->ty, 0.5f * (k->z0 + k->z1));
        vec3 axis = unit(mid);
        h[STK_AXIS] = axis.x, h[STK_AXIS + 1] = axis.y, h[STK_AXIS + 2] = axis.z;
        float dist = v3_len(mid);
        h[STK_DIST] = dist;
        h[STK_WIDTH] = st->l_width / fmaxf(dist, 1.0f);
        vec3 tu = plane_u(axis), tv = v3_cross(axis, tu);
        float bx0 = 1e30f, bx1 = -1e30f, by0 = 1e30f, by1 = -1e30f;
        float* g = h + STK_SIZE;
        int kept = 0;
        for (int j = 0; j < ns; j++) {
            vec3 a = unit(seg[j].a), b = unit(seg[j].b);
            float ca = v3_dot(a, axis), cb = v3_dot(b, axis);
            if (ca < 0.3f || cb < 0.3f) continue;
            float* e = g + kept * SEG_SIZE;
            e[0] = v3_dot(a, tu) / ca, e[1] = v3_dot(a, tv) / ca;
            e[2] = v3_dot(b, tu) / cb, e[3] = v3_dot(b, tv) / cb;
            e[4] = (float)seg[j].level + 0.99f * sat(seg[j].arrival);
            bx0 = fminf(bx0, fminf(e[0], e[2])), bx1 = fmaxf(bx1, fmaxf(e[0], e[2]));
            by0 = fminf(by0, fminf(e[1], e[3])), by1 = fmaxf(by1, fmaxf(e[1], e[3]));
            kept++;
        }
        h[STK_NSEG] = (float)kept;
        if (!kept) bx0 = bx1 = by0 = by1 = 0.0f;
        h[STK_BBOX] = bx0, h[STK_BBOX + 1] = bx1, h[STK_BBOX + 2] = by0, h[STK_BBOX + 3] = by1;
        at += STK_SIZE + kept * SEG_SIZE;
        count++;
    }
    out[LTB_COUNT] = (float)count;
    return count ? at : 0;
}

// --- The scene ----------------------------------------------------------------------------------------------------
// The World's Sky node's wind (radians, m/s); false without a Sky node.
static bool scene_wind(const struct Scene* s, float* dir, float* speed) {
    *dir = 0.0f, *speed = 0.0f;
    NodeTree* flat = NULL;
    const NodeTree* t = s && s->world.tree ? shgroup_view(s->world.tree, &flat) : NULL;
    int node = sky_world_node(t);
    if (node >= 0 && t->nodes[node].type == NODE_SKY)
        *dir = t->nodes[node].in[SKYIN_WIND_DIR][0], *speed = t->nodes[node].in[SKYIN_WIND_SPEED][0];
    free(flat);
    return node >= 0;
}

static float scene_time(const struct Scene* s) { return (float)(s->frame_current - 1) / (s->fps > 0.0f ? s->fps : 24.0f); }

static int find_lamp(const struct Scene* s, int i) {
    char name[32];
    snprintf(name, sizeof name, "%s.%d", STORM_LAMP_NAME, i + 1);
    for (int o = 0; o < s->object_count; o++)
        if (s->objects[o].type == OBJ_LIGHT && strcmp(s->objects[o].name, name) == 0) return o;
    return -1;
}

bool storm_is_lamp(const struct Scene* s, int object) {
    if (!s || object < 0 || object >= s->object_count) return false;
    for (int i = 0; i < STORM_LAMPS; i++)
        if (find_lamp(s, i) == object) return true;
    return false;
}

void storm_ensure_lamps(struct Scene* s) {
    const StormSettings* st = &s->world.storm;
    bool want = st->lightning && st->light_scene;
    int active = s->active;
    for (int i = 0; i < STORM_LAMPS; i++) {
        int o = find_lamp(s, i);
        if (o < 0 && want) {
            bool* sel = malloc(sizeof(bool) * (size_t)(s->object_count + 1));
            for (int j = 0; sel && j < s->object_count; j++) sel[j] = s->objects[j].selected;
            o = scene_add_light_type(s, v3(0, 0, 0), LIGHT_POINT);
            if (o >= 0) {
                Object* ob = &s->objects[o];
                snprintf(ob->name, sizeof ob->name, "%s.%d", STORM_LAMP_NAME, i + 1);
                ob->light_power_w = 0.0f;
                ob->light_radius = 30.0f;
                ob->selected = false;
                for (int j = 0; sel && j < o; j++) s->objects[j].selected = sel[j];
                s->active = active;
            }
            free(sel);
        }
    }
    storm_update_lamps(s, (float)s->frame_current);
}

void storm_update_lamps(struct Scene* s, float frame) {
    if (!s) return;
    int lamp[STORM_LAMPS], any = 0;
    for (int i = 0; i < STORM_LAMPS; i++) any |= (lamp[i] = find_lamp(s, i)) >= 0;
    if (!any) return;
    const StormSettings* st = &s->world.storm;
    bool on = st->lightning && st->light_scene;
    for (int i = 0; i < STORM_LAMPS; i++) {
        if (lamp[i] < 0) continue;
        Object* o = &s->objects[lamp[i]];
        o->visible = on;
        o->light_power_w = 0.0f;
    }
    if (!on) return;
    float dir, speed;
    scene_wind(s, &dir, &speed);
    float t = (frame - 1.0f) / (s->fps > 0.0f ? s->fps : 24.0f);
    static SkyStorm rs; // main thread
    storm_resolve(s, st, dir, speed, t, t - 0.01, t + 0.01, &rs);
    // the two brightest flashes now, two lamps along each (the channel's lower and upper part: its shadows are sharp
    // across and soft along it); inside the cloud, two wide lamps in the lit cloud
    float best[2] = { 0, 0 };
    int which[2] = { -1, -1 };
    for (int i = 0; i < rs.strike_count; i++) {
        float m;
        storm_strike_flash_cpu(&rs, i, t, rs.l_frame_dt, &m, NULL, NULL);
        if (m > best[0]) best[1] = best[0], which[1] = which[0], best[0] = m, which[0] = i;
        else if (m > best[1]) best[1] = m, which[1] = i;
    }
    for (int j = 0; j < 2; j++) {
        if (which[j] < 0 || best[j] <= 0.0f) continue;
        const SkyStrike* k = &rs.strike[which[j]];
        vec3 p[2];
        float radius;
        if (k->kind == STORM_CLOUD_GROUND) {
            StormSegment seg[STORM_SEGS];
            int ns = storm_channel(&rs, which[j], seg, STORM_SEGS);
            int nmain = 0;
            while (nmain < ns && seg[nmain].level == 0) nmain++;
            p[0] = nmain ? seg[(nmain * 2) / 3].a : v3(k->x, k->y, 0.3f * k->z1);
            p[1] = nmain ? seg[nmain / 4].a : v3(k->x, k->y, 0.75f * k->z1);
            radius = 40.0f;
        } else {
            float r = 0.3f * rs.l_radius;
            vec3 c = v3(k->x, k->y, k->z0);
            vec3 side = plane_u(unit(c));
            p[0] = v3_add(c, v3_scale(side, r)), p[1] = v3_sub(c, v3_scale(side, r));
            radius = 0.25f * rs.l_radius;
        }
        for (int q = 0; q < 2; q++) {
            int li = lamp[j * 2 + q];
            if (li < 0) continue;
            Object* o = &s->objects[li];
            float r2 = v3_dot(p[q], p[q]);
            // scene_light W/m^2 at the origin at a peak (the flash's mean over the frame here), split between the two
            float e = fmaxf(st->scene_light, 0.0f) * best[j] * (k->kind == STORM_INTRA_CLOUD ? 0.5f : 1.0f);
            o->loc = p[q];
            o->parent = -1;
            o->light_type = LIGHT_POINT;
            o->light_radius = radius;
            o->light_power_w = e * 4.0f * ST_PI * r2 * 0.5f;
            for (int c = 0; c < 3; c++) o->light_color[c] = st->color[c];
        }
    }
}

bool storm_weather(const struct Scene* s, WeatherState* w) {
    memset(w, 0, sizeof *w);
    w->gust = 1.0f;
    float dir, speed;
    if (!scene_wind(s, &dir, &speed)) return false;
    const StormSettings* st = &s->world.storm;
    float t = scene_time(s);
    w->wind = storm_wind(st, dir, speed, 10.0f, t);
    w->wind_speed = sqrtf(w->wind.x * w->wind.x + w->wind.y * w->wind.y);
    w->wind_dir = w->wind_speed > 0.0f ? atan2f(w->wind.y, w->wind.x) : dir;
    w->gust = gust_factor(st, t);
    if (st->cells) {
        w->storm = sat(st->intensity);
        w->rain = st->shafts ? 5.0f + 95.0f * w->storm * fminf(st->shaft_density, 2.0f) * 0.5f : 0.0f;
    }
    if (st->lightning) {
        static SkyStorm rs;
        storm_resolve(s, st, dir, speed, t, t - 0.01, t + 0.01, &rs);
        vec3 acc = v3(0, 0, 0);
        for (int i = 0; i < rs.strike_count; i++) {
            float m;
            storm_strike_flash_cpu(&rs, i, t, rs.l_frame_dt, &m, NULL, NULL);
            const SkyStrike* k = &rs.strike[i];
            w->flash += m;
            acc = v3_add(acc, v3_scale(unit(v3(k->x, k->y, 0.5f * (k->z0 + k->z1))), m));
        }
        w->flash_dir = w->flash > 0.0f ? unit(acc) : v3(0, 0, 1);
    }
    return true;
}

// --- Presets ------------------------------------------------------------------------------------------------------
void storm_preset_clear(StormSettings* st) {
    StormKey keys[STORM_MAX_KEYS];
    int nk = st->key_count;
    memcpy(keys, st->keys, sizeof keys);
    storm_settings_default(st);
    st->key_count = nk; // the strikes placed by hand stay (off with the lightning)
    memcpy(st->keys, keys, sizeof keys);
}

void storm_preset_day(StormSettings* st) {
    storm_preset_clear(st);
    st->gusts = 0.45f;
    st->shear = 1.5f, st->veer = 0.35f;
    st->cells = true;
    st->cell_count = 3;
    st->distance = 22000.0f;
    st->radius = 6000.0f;
    st->anvil_size = 30000.0f;
    st->base = 700.0f;
    st->shelf = true;
    st->mammatus = false;
    st->lightning = true;
    st->frequency = 8.0f;
}

void storm_preset_night(StormSettings* st) {
    storm_preset_day(st);
    st->frequency = 14.0f;
    st->lintensity = 1.0f;
    st->scene_light = 3.0f; // the night's exposure is far higher
}

void storm_preset_supercell(StormSettings* st) {
    storm_preset_clear(st);
    st->cells = true;
    st->cell_count = 1;
    st->distance = 45000.0f;
    st->radius = 6000.0f;
    st->base = 1100.0f;
    st->top = 13000.0f;
    st->intensity = 1.0f;
    st->anvil_size = 30000.0f;
    st->shear = 2.0f, st->veer = 0.5f;
    st->anvil_thickness = 2000.0f;
    st->mammatus = false; // optional (the panel): clean, the anvil smooth
    st->shafts = true;
    st->lightning = true;
    st->frequency = 5.0f;
    st->ic_share = 0.65f;
    st->scene_light = 10.0f;
}

void storm_preset_squall(StormSettings* st) {
    storm_preset_clear(st);
    st->gusts = 0.6f;
    st->shear = 1.2f, st->veer = 0.25f;
    st->cells = true;
    st->cell_count = 5;
    st->spread = 11000.0f;
    st->distance = 14000.0f;
    st->radius = 5500.0f;
    st->base = 800.0f;
    st->shelf = true;
    st->shelf_size = 2.2f;
    st->shelf_height = 300.0f;
    st->lightning = true;
    st->frequency = 10.0f;
}

// --- .tlend -------------------------------------------------------------------------------------------------------
typedef struct StormField { const char* name; char type; size_t off; } StormField; // type: f float, i int, b bool
#define SF_F(x) { #x, 'f', offsetof(StormSettings, x) }
#define SF_I(x) { #x, 'i', offsetof(StormSettings, x) }
#define SF_B(x) { #x, 'b', offsetof(StormSettings, x) }
static const StormField FIELDS[] = {
    SF_F(gusts), SF_F(gust_period), SF_F(shear), SF_F(veer), SF_B(cells), SF_I(cell_count), SF_I(seed), SF_F(distance),
    SF_F(azimuth), SF_F(radius), SF_F(base), SF_F(top), SF_F(spread), SF_F(intensity), SF_F(darkness), SF_F(definition),
    SF_F(motion), SF_B(anvil), SF_F(anvil_size), SF_F(anvil_thickness), SF_B(overshoot), SF_B(shelf), SF_F(shelf_size),
    SF_F(shelf_height), SF_B(mammatus), SF_F(mammatus_size), SF_F(mammatus_depth), SF_B(shafts), SF_F(shaft_density),
    SF_F(shaft_width), SF_F(virga), SF_B(lightning), SF_B(random), SF_F(frequency), SF_I(lseed), SF_F(ic_share),
    SF_F(lintensity), { "color0", 'f', offsetof(StormSettings, color) }, { "color1", 'f', offsetof(StormSettings, color) + sizeof(float) },
    { "color2", 'f', offsetof(StormSettings, color) + 2 * sizeof(float) }, SF_F(branching), SF_F(duration), SF_I(strokes),
    SF_F(area), SF_F(ldistance), SF_F(lazimuth), SF_F(width), SF_F(glow), SF_F(flash_radius), SF_B(light_scene), SF_F(scene_light),
};

void storm_write(FILE* f, const StormSettings* st) {
    fprintf(f, "storm");
    for (size_t i = 0; i < sizeof FIELDS / sizeof *FIELDS; i++) {
        const char* p = (const char*)st + FIELDS[i].off;
        if (FIELDS[i].type == 'f') fprintf(f, " %s %.9g", FIELDS[i].name, *(const float*)p);
        else if (FIELDS[i].type == 'i') fprintf(f, " %s %d", FIELDS[i].name, *(const int*)p);
        else fprintf(f, " %s %d", FIELDS[i].name, *(const bool*)p ? 1 : 0);
    }
    fprintf(f, "\n");
    for (int i = 0; i < st->key_count && i < STORM_MAX_KEYS; i++) {
        const StormKey* k = &st->keys[i];
        fprintf(f, "skey %.9g %.9g %.9g %.9g %d %d\n", k->frame, k->azimuth, k->distance, k->intensity, k->kind, k->seed);
    }
}

bool storm_read_line(const char* line, StormSettings* st) {
    if (strncmp(line, "skey ", 5) == 0) {
        if (st->key_count >= STORM_MAX_KEYS) return true;
        StormKey k;
        memset(&k, 0, sizeof k);
        if (sscanf(line + 5, "%f %f %f %f %d %d", &k.frame, &k.azimuth, &k.distance, &k.intensity, &k.kind, &k.seed) < 4) return false;
        k.kind = k.kind == STORM_INTRA_CLOUD ? STORM_INTRA_CLOUD : STORM_CLOUD_GROUND;
        st->keys[st->key_count++] = k;
        return true;
    }
    if (strncmp(line, "storm", 5) != 0) return false;
    storm_settings_default(st); // fields a file does not name keep their defaults (written by another version)
    const char* p = line + 5;
    char name[48];
    double v;
    int used;
    while (sscanf(p, " %47s %lf%n", name, &v, &used) == 2) {
        p += used;
        for (size_t i = 0; i < sizeof FIELDS / sizeof *FIELDS; i++) {
            if (strcmp(FIELDS[i].name, name) != 0) continue;
            char* q = (char*)st + FIELDS[i].off;
            if (FIELDS[i].type == 'f') *(float*)q = isfinite(v) ? (float)v : 0.0f;
            else if (FIELDS[i].type == 'i') *(int*)q = (int)v;
            else *(bool*)q = v != 0.0;
            break;
        }
    }
    if (st->cell_count < 1) st->cell_count = 1;
    if (st->cell_count > STORM_MAX_CELLS) st->cell_count = STORM_MAX_CELLS;
    if (st->strokes < 1) st->strokes = 1;
    if (st->strokes > STORM_STROKES) st->strokes = STORM_STROKES;
    return true;
}
