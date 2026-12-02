// Deformable terrain: the settings and models, and the GranularDomain (granular.h): columns, tiles, waking and settling,
// the trails mode, the frame and the packed states of the cache. The substeps are in granular_mpm.c (CPU) and
// granular_gpu.c (GPU).
#include "granular_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#define SETTLE_FRAMES 8

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

static const char* const g_mat_names[GRAN_MATERIAL_COUNT] = { N_("Areia seca"), N_("Areia molhada"), N_("Terra"),
                                                              N_("Lama"), N_("Neve"), N_("Cascalho") };
static const char* const g_mat_ids[GRAN_MATERIAL_COUNT] = { "SAND", "SAND_WET", "EARTH", "MUD", "SNOW", "GRAVEL" };

const char* granular_material_name(int m) { return m >= 0 && m < GRAN_MATERIAL_COUNT ? g_mat_names[m] : ""; }
const char* granular_material_id(int m) { return m >= 0 && m < GRAN_MATERIAL_COUNT ? g_mat_ids[m] : "SAND"; }
int granular_material_from_id(const char* id) {
    for (int i = 0; i < GRAN_MATERIAL_COUNT; i++)
        if (id && strcmp(id, g_mat_ids[i]) == 0) return i;
    return -1;
}

void granular_settings_defaults(GranularSettings* gs, int material) {
    uint32_t uid = gs->uid;
    memset(gs, 0, sizeof *gs);
    gs->uid = uid;
    if (material < 0 || material >= GRAN_MATERIAL_COUNT) material = GRAN_SAND;
    gs->material = (uint8_t)material;
    gs->mode = GRAN_MODE_PARTICLES;
    gs->show = GRAN_SHOW_LOOSE;
    gs->device = GRAN_DEVICE_AUTO;
    gs->cell = 0.04f;
    gs->depth = 0.3f;
    gs->max_depth = 1.5f;
    gs->settle_speed = 0.03f;
    gs->margin = 0.12f;
    gs->grain_scale = 1.0f;
    gs->damping = 1.0f;
    gs->frame_start = 1;
    gs->frame_end = 250;
    gs->cache_mb = 1024.0f;
    gs->quality = 1.0f;
    gs->trail_range = 0.25f;
    gs->splash = 0.5f;
    gs->splash_speed = 1.0f;
    gs->spike_limit = 0.2f;
    float col[3] = { 0.83f, 0.72f, 0.52f };
    switch (material) {
    case GRAN_SAND:
        gs->friction = TL_DEG2RAD(33.0f);
        gs->stiffness = 4e4f;
        gs->density = 1600.0f;
        gs->elasticity = 0.05f;
        gs->compaction = 0.1f;
        break;
    case GRAN_SAND_WET:
        gs->friction = TL_DEG2RAD(35.0f);
        gs->cohesion = 0.3f;
        gs->wetness = 0.5f;
        gs->stiffness = 5e4f;
        gs->density = 1900.0f;
        gs->adhesion = 0.35f;
        gs->elasticity = 0.02f;
        gs->compaction = 0.15f;
        col[0] = 0.60f, col[1] = 0.50f, col[2] = 0.36f;
        break;
    case GRAN_EARTH:
        gs->friction = TL_DEG2RAD(37.0f);
        gs->cohesion = 0.5f;
        gs->wetness = 0.2f;
        gs->stiffness = 6e4f;
        gs->density = 1500.0f;
        gs->adhesion = 0.2f;
        gs->compaction = 0.3f;
        col[0] = 0.36f, col[1] = 0.27f, col[2] = 0.18f;
        break;
    case GRAN_MUD:
        gs->friction = TL_DEG2RAD(20.0f);
        gs->cohesion = 0.2f;
        gs->wetness = 0.8f;
        gs->stiffness = 3e4f;
        gs->density = 1700.0f;
        gs->adhesion = 0.7f;
        gs->settle_speed = 0.02f;
        col[0] = 0.30f, col[1] = 0.22f, col[2] = 0.15f;
        break;
    case GRAN_SNOW:
        gs->friction = TL_DEG2RAD(30.0f);
        gs->cohesion = 0.4f;
        gs->wetness = 0.1f;
        gs->stiffness = 3e4f;
        gs->density = 400.0f;
        gs->adhesion = 0.25f;
        gs->compaction = 0.85f;
        col[0] = 0.92f, col[1] = 0.94f, col[2] = 0.97f;
        break;
    case GRAN_GRAVEL:
        gs->cell = 0.06f;
        gs->friction = TL_DEG2RAD(40.0f);
        gs->stiffness = 8e4f;
        gs->density = 1800.0f;
        gs->compaction = 0.05f;
        col[0] = 0.50f, col[1] = 0.48f, col[2] = 0.45f;
        break;
    }
    memcpy(gs->color, col, sizeof col);
}

uint64_t granular_settings_hash(const GranularSettings* gs) {
    // everything but the uid, the display and the cache's budget
    GranularSettings c = *gs;
    c.uid = 0;
    c.show = 0;
    c.grain_scale = 0.0f;
    c.cache_mb = 0.0f;
    memset(c.color, 0, sizeof c.color);
    c.trail_range = 0.0f;
    uint64_t h = 1469598103934665603ull;
    const unsigned char* b = (const unsigned char*)&c;
    for (size_t i = 0; i < sizeof c; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

void granular_model(const GranularSettings* gs, GranularModel* m) {
    memset(m, 0, sizeof *m);
    float w = clampf(gs->wetness, 0.0f, 1.0f), coh = clampf(gs->cohesion, 0.0f, 1.0f);
    float nu = 0.3f;
    if (gs->material == GRAN_SNOW) nu = 0.2f;
    if (gs->material == GRAN_MUD) nu = 0.4f;
    float e = fmaxf(gs->stiffness, 100.0f);
    m->mu = e / (2.0f * (1.0f + nu));
    m->lambda = e * nu / ((1.0f + nu) * (1.0f - 2.0f * nu));
    m->density = fmaxf(gs->density, 10.0f);
    m->friction = gs->friction;
    if (gs->material == GRAN_SNOW) {
        m->model = GK_MODEL_SNOW;
        m->theta_c = 0.025f * (1.0f + w);
        m->theta_s = 0.0075f;
        m->xi = 10.0f;
    } else if (gs->material == GRAN_MUD) {
        m->model = GK_MODEL_MUD;
        m->yield_stress = 200.0f * (0.3f + coh) * (1.2f - w);
        m->viscosity = 50.0f * (1.2f - w);
        m->cohesion = 0.002f * coh;
    } else {
        m->model = GK_MODEL_SAND;
        // saturated sand slides more; capillary cohesion peaks half wet (and is gone dry or saturated)
        float phi = gs->friction - TL_DEG2RAD(8.0f) * w * w;
        if (phi < TL_DEG2RAD(10.0f)) phi = TL_DEG2RAD(10.0f);
        m->friction = phi;
        float sp = sinf(phi);
        m->alpha = sqrtf(2.0f / 3.0f) * 2.0f * sp / (3.0f - sp);
        m->cohesion = 0.01f * coh + 0.008f * 4.0f * w * (1.0f - w);
    }
    m->wave_speed = sqrtf((m->lambda + 2.0f * m->mu) / m->density);
}

int granular_substeps(const GranularSettings* gs, float frame_dt) {
    GranularModel m;
    granular_model(gs, &m);
    float cell = fmaxf(gs->cell, 1e-3f);
    float dt_max = 0.45f * cell / fmaxf(m.wave_speed, 1e-3f);
    float q = fmaxf(gs->quality, 0.25f); // past the slider's 8 too (the substeps stop at 400 below)
    int n = (int)ceilf(frame_dt / dt_max * q - 1e-4f);
    return n < 1 ? 1 : (n > 400 ? 400 : n);
}

// ---------------------------------------------------------------------------
// The domain
// ---------------------------------------------------------------------------

static inline int dcol(const GranularDomain* d, int i, int j) { return j * d->nx + i; }
static inline int dtile_of(const GranularDomain* d, int i, int j) { return (j / GRAN_TILE) * d->tx + i / GRAN_TILE; }

static uint32_t hash_u(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static float hash_f(uint32_t x) { return (float)(hash_u(x) >> 8) * (1.0f / 16777216.0f); }
static bool splash_reserve(GranularDomain* d, int n); // the splashes (S4, below)

GranularDomain* gd_create(int nx, int ny, float cell, vec3 origin, const float* heights) {
    if (nx < 1 || ny < 1 || cell <= 0.0f || nx > 8000 || ny > 8000) return NULL;
    GranularDomain* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->nx = nx;
    d->ny = ny;
    d->cell = cell;
    d->spacing = cell * 0.5f;
    d->hp = cell / 8.0f;
    d->tx = (nx + GRAN_TILE - 1) / GRAN_TILE;
    d->ty = (ny + GRAN_TILE - 1) / GRAN_TILE;
    size_t n = (size_t)nx * ny, t = (size_t)d->tx * d->ty;
    d->rest = malloc(sizeof(float) * n);
    d->bed = malloc(sizeof(float) * n);
    d->height = malloc(sizeof(float) * n);
    d->dens = malloc(sizeof(float) * n);
    d->elastic = calloc(n, sizeof(float));
    d->contact = malloc(sizeof(float) * n * 2);
    d->attrs = calloc(n * 4, 1);
    d->col_n = calloc(n, sizeof(int32_t));
    d->col_vol = calloc(n, sizeof(int32_t));
    d->col_top = calloc(n, sizeof(uint32_t));
    d->tile_active = calloc(t, 1);
    d->tile_calm = calloc(t, sizeof(uint16_t));
    d->tile_dirty = calloc(t, 1);
    d->tile_touch = calloc(t, 1);
    d->tile_settle = calloc(t, 1);
    d->tile_speed = calloc(t, sizeof(float));
    if (!d->rest || !d->bed || !d->height || !d->dens || !d->elastic || !d->contact || !d->attrs || !d->col_n ||
        !d->col_vol || !d->col_top || !d->tile_active || !d->tile_calm || !d->tile_dirty || !d->tile_touch || !d->tile_settle ||
        !d->tile_speed) {
        gd_free(d);
        return NULL;
    }
    float hmin = FLT_MAX;
    for (size_t i = 0; i < n; i++) {
        float h = heights ? heights[i] : origin.z;
        d->rest[i] = d->bed[i] = d->height[i] = h;
        d->dens[i] = 1.0f;
        d->attrs[i * 4 + 1] = 128;
        if (h < hmin) hmin = h;
    }
    d->origin = origin;
    granular_settings_defaults(&d->gs, GRAN_SAND);
    granular_model(&d->gs, &d->model);
    d->zmin = hmin - d->gs.max_depth - 4.0f * cell;
    d->origin.z = d->zmin;
    d->gravity = v3(0, 0, -9.81f);
    d->use_gpu = true;
    d->sp_count = 0;
    d->next_seed = 0x2545F491u;
    memset(d->tile_dirty, 1, t);
    return d;
}

void gd_free(GranularDomain* d) {
    if (!d) return;
    free(d->rest);
    free(d->bed);
    free(d->height);
    free(d->dens);
    free(d->elastic);
    free(d->contact);
    free(d->attrs);
    free(d->col_n);
    free(d->col_vol);
    free(d->col_top);
    free(d->tile_active);
    free(d->tile_calm);
    free(d->tile_dirty);
    free(d->tile_touch);
    free(d->tile_settle);
    free(d->tile_speed);
    free(d->p);
    free(d->field);
    free(d->world);
    free(d->grains);
    free(d->mirror);
    free(d->sp);
    free(d->raw_height);
    gmpm_cpu_free(&d->grid);
    ggpu_domain_free(d->gpu);
    free(d);
}

static void* dup_mem(const void* src, size_t n) {
    if (!src || !n) return NULL;
    void* p = malloc(n);
    if (p) memcpy(p, src, n);
    return p;
}

GranularDomain* gd_copy(const GranularDomain* s) {
    GranularDomain* d = gd_create(s->nx, s->ny, s->cell, s->origin, s->rest);
    if (!d) return NULL;
    size_t n = (size_t)s->nx * s->ny, t = (size_t)s->tx * s->ty;
    memcpy(d->bed, s->bed, sizeof(float) * n);
    memcpy(d->height, s->height, sizeof(float) * n);
    memcpy(d->dens, s->dens, sizeof(float) * n);
    memcpy(d->elastic, s->elastic, sizeof(float) * n);
    memcpy(d->attrs, s->attrs, n * 4);
    memcpy(d->tile_active, s->tile_active, t);
    memcpy(d->tile_calm, s->tile_calm, t * sizeof(uint16_t));
    memcpy(d->tile_speed, s->tile_speed, t * sizeof(float));
    d->gs = s->gs;
    d->model = s->model;
    d->mode = s->mode;
    d->gravity = s->gravity;
    d->use_gpu = s->use_gpu;
    d->zmin = s->zmin;
    d->origin = s->origin;
    d->frames = s->frames;
    d->next_seed = s->next_seed;
    memcpy(d->fb, s->fb, sizeof d->fb);
    memcpy(d->fb_object, s->fb_object, sizeof d->fb_object);
    d->fb_count = s->fb_count;
    d->fb_frame_dt = s->fb_frame_dt;
    if (s->sp_count && splash_reserve(d, s->sp_count)) {
        memcpy(d->sp, s->sp, sizeof(float) * 8 * (size_t)s->sp_count);
        d->sp_count = s->sp_count;
    }
    const float* sp = gd_particles((GranularDomain*)s);
    int sc = gd_particle_count(s);
    if (sc && gd_reserve(d, sc)) {
        memcpy(d->p, sp, sizeof(float) * GKP_FLOATS * (size_t)sc);
        d->count = sc;
    }
    d->cpu_dirty = true;
    return d;
}

size_t gd_memory(const GranularDomain* d) {
    if (!d) return 0;
    size_t n = (size_t)d->nx * d->ny;
    return sizeof *d + n * (sizeof(float) * 7 + 4 + 8) + (size_t)d->cap * GKP_FLOATS * sizeof(float) +
           (size_t)d->grid.slot_cap * GK_BLOCK_NODES * 16 + (size_t)d->grain_cap * 16;
}

bool gd_reserve(GranularDomain* d, int count) {
    if (count <= d->cap) return true;
    int cap = d->cap ? d->cap : 4096;
    while (cap < count) cap *= 2;
    float* p = realloc(d->p, sizeof(float) * GKP_FLOATS * (size_t)cap);
    if (!p) return false;
    d->p = p;
    d->cap = cap;
    return true;
}

void gd_set_settings(GranularDomain* d, const GranularSettings* gs) {
    d->gs = *gs;
    granular_model(gs, &d->model);
    d->mode = gs->mode;
}
void gd_set_gravity(GranularDomain* d, vec3 g) { d->gravity = g; }
void gd_set_use_gpu(GranularDomain* d, bool gpu) {
    if (!gpu && d->on_gpu) ggpu_download(d);
    d->use_gpu = gpu;
}
void gd_set_mode(GranularDomain* d, int mode) { d->mode = mode; }
void gd_set_colliders(GranularDomain* d, const GranularCollider* const* c, int n) {
    if (n > GRAN_MAX_COLLIDERS) n = GRAN_MAX_COLLIDERS;
    d->ncol = 0;
    for (int i = 0; i < n; i++) {
        if (!c[i] || !c[i]->sdf) continue;
        int k = d->ncol++;
        d->col[k] = c[i];
        if (!mat4_inverse(c[i]->world1, &d->col_inv[k])) d->col_inv[k] = mat4_identity();
        // moving: the box's corners went somewhere between the frame's start and end, or a deforming one
        bool mv = c[i]->vel != NULL;
        for (int q = 0; q < 8 && !mv; q++) {
            vec3 l = v3(c[i]->origin.x + (float)((q & 1) ? c[i]->nx - 1 : 0) * c[i]->cell,
                        c[i]->origin.y + (float)((q & 2) ? c[i]->ny - 1 : 0) * c[i]->cell,
                        c[i]->origin.z + (float)((q & 4) ? c[i]->nz - 1 : 0) * c[i]->cell);
            mv = v3_len(v3_sub(mat4_mul_point(c[i]->world1, l), mat4_mul_point(c[i]->world0, l))) > 1e-4f;
        }
        d->col_moving[k] = mv;
    }
}
void gd_set_fields(GranularDomain* d, const float* acc, int nx, int ny, int nz, vec3 origin, float cell) {
    free(d->field);
    d->field = NULL;
    d->fnx = d->fny = d->fnz = 0;
    if (!acc || nx < 1 || ny < 1 || nz < 1) return;
    d->field = dup_mem(acc, sizeof(float) * 3 * (size_t)nx * ny * nz);
    if (!d->field) return;
    d->fnx = nx, d->fny = ny, d->fnz = nz;
    d->forigin = origin;
    d->fcell = cell;
}

int gd_nx(const GranularDomain* d) { return d->nx; }
int gd_ny(const GranularDomain* d) { return d->ny; }
float gd_cell(const GranularDomain* d) { return d->cell; }
vec3 gd_origin(const GranularDomain* d) { return d->origin; }
const float* gd_heights(const GranularDomain* d) { return d->height; }
const float* gd_rest(const GranularDomain* d) { return d->rest; }
const float* gd_bed(const GranularDomain* d) { return d->bed; }
const uint8_t* gd_attrs(const GranularDomain* d) { return d->attrs; }
const uint8_t* gd_tiles_dirty(const GranularDomain* d) { return d->tile_dirty; }
int gd_tiles_x(const GranularDomain* d) { return d->tx; }
int gd_tiles_y(const GranularDomain* d) { return d->ty; }
float gd_spacing(const GranularDomain* d) { return d->spacing; }
int gd_tiles_active(const GranularDomain* d) {
    int n = 0;
    for (int i = 0; i < d->tx * d->ty; i++) n += d->tile_active[i] != 0;
    return n;
}
int gd_particle_count(const GranularDomain* d) { return d->on_gpu ? d->gpu_count + d->count : d->count; }
const float* gd_particles(GranularDomain* d) {
    if (!d->on_gpu) return d->p;
    // the GPU keeps them: a copy (and the new ones waiting in the CPU copy after it), read once per state
    int n = d->gpu_count + d->count;
    if (d->mirror_valid) return d->mirror;
    if (n > d->mirror_cap) {
        float* m = realloc(d->mirror, sizeof(float) * GKP_FLOATS * (size_t)n);
        if (!m) {
            ggpu_download(d);
            return d->p;
        }
        d->mirror = m;
        d->mirror_cap = n;
    }
    if (!ggpu_read(d, d->mirror)) {
        ggpu_download(d);
        return d->p;
    }
    if (d->count) memcpy(d->mirror + (size_t)d->gpu_count * GKP_FLOATS, d->p, sizeof(float) * GKP_FLOATS * (size_t)d->count);
    d->mirror_valid = true;
    return d->mirror;
}
vec3 gd_particle_pos(GranularDomain* d, int i) {
    const float* p = gd_particles(d) + (size_t)i * GKP_FLOATS;
    return v3(p[0], p[1], p[2]);
}

static float sample_cols(const GranularDomain* d, const float* h, float x, float y) {
    float u = (x - d->origin.x) / d->cell - 0.5f, v = (y - d->origin.y) / d->cell - 0.5f;
    float fu = floorf(u), fv = floorf(v);
    int i = (int)fu, j = (int)fv;
    float tu = u - fu, tv = v - fv;
#define HC(a, b) h[dcol(d, (a) < 0 ? 0 : ((a) >= d->nx ? d->nx - 1 : (a)), (b) < 0 ? 0 : ((b) >= d->ny ? d->ny - 1 : (b)))]
    float r = (HC(i, j) * (1 - tu) + HC(i + 1, j) * tu) * (1 - tv) + (HC(i, j + 1) * (1 - tu) + HC(i + 1, j + 1) * tu) * tv;
#undef HC
    return r;
}
float gd_height_at(const GranularDomain* d, float x, float y) { return sample_cols(d, d->height, x, y); }

// ---------------------------------------------------------------------------
// Particles
// ---------------------------------------------------------------------------

// The initial state of a particle at rest under `depth` meters of material: the geostatic compression (uniaxial
// strain) projected on the yield surface, so a woken layer doesn't sag.
static void init_particle(GranularDomain* d, float* p, vec3 x, float mf, float depth, uint32_t seed) {
    memset(p, 0, sizeof(float) * GKP_FLOATS);
    p[GKP_X] = x.x;
    p[GKP_X + 1] = x.y;
    p[GKP_X + 2] = x.z;
    p[GKP_X + 3] = mf;
    const GranularModel* m = &d->model;
    float sv = m->density * mf * fabsf(d->gravity.z) * fmaxf(depth, 0.0f);
    float ezz = -sv / (m->lambda + 2.0f * m->mu);
    if (ezz < -0.3f) ezz = -0.3f;
    float fz = m->model == GK_MODEL_SNOW ? 1.0f + ezz : expf(ezz);
    GMat3 f = gm3_diag(v3(1.0f, 1.0f, fz));
    GKMat km = { m->model, m->mu, m->lambda, m->alpha, m->cohesion, m->theta_c, m->theta_s, m->xi, m->yield_stress, m->viscosity };
    float plastic = 1.0f / mf;
    GKPlastic r = gk_plasticity(km, f, plastic, 1e-3f);
    // the particle fills its share of the column exactly: mf * det(F) * Jp = 1 (the heights count current volume)
    p[GKP_V + 3] = 1.0f / fmaxf(mf * gm3_det(r.f), 1e-4f);
    float fm[9] = { r.f.r0.x, r.f.r0.y, r.f.r0.z, r.f.r1.x, r.f.r1.y, r.f.r1.z, r.f.r2.x, r.f.r2.y, r.f.r2.z };
    memcpy(p + GKP_F, fm, sizeof fm);
    GMat3 tau = gm3_sym_from(r.u, r.tau_d);
    p[GKP_TAU] = tau.r0.x;
    p[GKP_TAU + 1] = tau.r1.y;
    p[GKP_TAU + 2] = tau.r2.z;
    p[GKP_TAU + 3] = tau.r0.y;
    p[GKP_TAU + 4] = tau.r0.z;
    p[GKP_TAU + 5] = tau.r1.z;
    uint32_t sbits = hash_u(seed);
    memcpy(&p[GKP_SEED], &sbits, 4);
}

static bool inside_collider(const GranularDomain* d, vec3 x, float margin) {
    for (int k = 0; k < d->ncol; k++)
        if (granular_collider_sample(d->col[k], mat4_mul_point(d->col_inv[k], x)) < margin) return true;
    return false;
}

// Spawns the column's top layer as particles down to z_lo (the bed goes down by whole layers)
static int spawn_column(GranularDomain* d, int i, int j, float z_lo) {
    int c = dcol(d, i, j);
    float h = d->height[c], s = d->spacing;
    float lo = fmaxf(z_lo, d->rest[c] - d->gs.max_depth);
    lo = fmaxf(lo, d->zmin + 2.0f * d->cell);
    if (lo >= d->bed[c] - 1e-6f) lo = d->bed[c];
    float top = d->bed[c];
    int layers = (int)floorf((top - lo) / s + 1e-4f);
    if (layers <= 0) return 0;
    if (!gd_reserve(d, d->count + layers * 4)) return 0;
    float newbed = top - (float)layers * s;
    float mf = d->dens[c];
    int made = 0;
    float x0 = d->origin.x + (float)i * d->cell, y0 = d->origin.y + (float)j * d->cell;
    for (int k = 0; k < layers; k++)
        for (int b = 0; b < 2; b++)
            for (int a = 0; a < 2; a++) {
                uint32_t id = hash_u((uint32_t)c * 2654435761u ^ (uint32_t)(k * 4 + b * 2 + a) * 40503u ^ d->frames * 977u);
                vec3 x = v3(x0 + ((float)a + 0.5f + (hash_f(id) - 0.5f) * 0.3f) * s,
                            y0 + ((float)b + 0.5f + (hash_f(id ^ 0x55u) - 0.5f) * 0.3f) * s,
                            newbed + ((float)k + 0.5f) * s);
                if (d->ncol && inside_collider(d, x, 0.25f * s)) continue; // the collider's place: no material there
                init_particle(d, d->p + (size_t)d->count * GKP_FLOATS, x, mf, h - x.z, id);
                d->count++;
                made++;
            }
    d->bed[c] = newbed;
    d->cpu_dirty = true;
    d->mirror_valid = false;
    return made;
}

static void touch_tile_cols(GranularDomain* d, int t) {
    d->tile_active[t] = 1;
    d->tile_calm[t] = 0;
    d->tile_dirty[t] = 1;
}

// Spawns the layer of every column of tile t down to the per-column depth (ztop: the colliders' bottom per column or
// FLT_MAX); returns particles made
static int wake_tile(GranularDomain* d, int t, const float* ztop) {
    int ti = t % d->tx, tj = t / d->tx, made = 0;
    bool fresh = !d->tile_active[t]; // an awake tile only deepens under a collider
    for (int j = tj * GRAN_TILE; j < (tj + 1) * GRAN_TILE && j < d->ny; j++)
        for (int i = ti * GRAN_TILE; i < (ti + 1) * GRAN_TILE && i < d->nx; i++) {
            int c = dcol(d, i, j);
            float lo = fresh ? d->height[c] - d->gs.depth : d->bed[c];
            if (ztop && ztop[c] < lo + d->gs.margin) lo = ztop[c] - d->gs.margin;
            made += spawn_column(d, i, j, lo);
        }
    touch_tile_cols(d, t);
    return made;
}

static int add_particle_at(GranularDomain* d, vec3 x, float depth) {
    if (!gd_reserve(d, d->count + 1)) return 0;
    float sx = (x.x - d->origin.x) / d->cell, sy = (x.y - d->origin.y) / d->cell;
    int i = (int)floorf(sx), j = (int)floorf(sy);
    if (i < 0 || j < 0 || i >= d->nx || j >= d->ny) return 0;
    uint32_t id = d->next_seed = hash_u(d->next_seed + 0x9E3779B9u);
    init_particle(d, d->p + (size_t)d->count * GKP_FLOATS, x, 1.0f, depth, id);
    d->count++;
    d->mirror_valid = false;
    touch_tile_cols(d, dtile_of(d, i, j));
    return 1;
}

int gd_spawn_box(GranularDomain* d, vec3 lo, vec3 hi) {
    float s = d->spacing;
    int made = 0;
    for (float z = lo.z + 0.5f * s; z < hi.z; z += s)
        for (float y = lo.y + 0.5f * s; y < hi.y; y += s)
            for (float x = lo.x + 0.5f * s; x < hi.x; x += s) made += add_particle_at(d, v3(x, y, z), hi.z - z);
    d->cpu_dirty = true;
    return made;
}

int gd_spawn_cylinder(GranularDomain* d, float cx, float cy, float r, float z0, float z1) {
    float s = d->spacing;
    int made = 0;
    for (float z = z0 + 0.5f * s; z < z1; z += s)
        for (float y = cy - r + 0.5f * s; y < cy + r; y += s)
            for (float x = cx - r + 0.5f * s; x < cx + r; x += s)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) made += add_particle_at(d, v3(x, y, z), z1 - z);
    d->cpu_dirty = true;
    return made;
}

void gd_wake_box(GranularDomain* d, vec3 lo, vec3 hi) {
    int i0 = (int)floorf((lo.x - d->origin.x) / d->cell), i1 = (int)floorf((hi.x - d->origin.x) / d->cell);
    int j0 = (int)floorf((lo.y - d->origin.y) / d->cell), j1 = (int)floorf((hi.y - d->origin.y) / d->cell);
    if (i0 < 0) i0 = 0;
    if (j0 < 0) j0 = 0;
    if (i1 >= d->nx) i1 = d->nx - 1;
    if (j1 >= d->ny) j1 = d->ny - 1;
    for (int tj = j0 / GRAN_TILE; tj <= j1 / GRAN_TILE; tj++)
        for (int ti = i0 / GRAN_TILE; ti <= i1 / GRAN_TILE; ti++) {
            int t = tj * d->tx + ti;
            if (t < 0 || t >= d->tx * d->ty) continue;
            if (!d->tile_active[t]) wake_tile(d, t, NULL);
        }
    d->cpu_dirty = true;
}

// ---------------------------------------------------------------------------
// The colliders over the columns
// ---------------------------------------------------------------------------

typedef struct ColBox {
    vec3 lo, hi;
} ColBox;

static ColBox collider_world_box(const GranularCollider* c) {
    ColBox b = { v3(FLT_MAX, FLT_MAX, FLT_MAX), v3(-FLT_MAX, -FLT_MAX, -FLT_MAX) };
    for (int k = 0; k < 16; k++) {
        vec3 l = v3(c->origin.x + (float)((k & 1) ? c->nx - 1 : 0) * c->cell, c->origin.y + (float)((k & 2) ? c->ny - 1 : 0) * c->cell,
                    c->origin.z + (float)((k & 4) ? c->nz - 1 : 0) * c->cell);
        vec3 w = mat4_mul_point((k & 8) ? c->world1 : c->world0, l);
        b.lo = v3_min(b.lo, w);
        b.hi = v3_max(b.hi, w);
    }
    return b;
}

typedef struct ContactJob {
    GranularDomain* d;
    const GranularCollider* c;
    mat4 inv;
    int i0, i1, j0, j1;
    float zlo, zhi;
} ContactJob;

// One row of columns: the collider's top and bottom over each column center (marching its distance grid along z)
static void contact_row(void* arg, int r) {
    ContactJob* jb = arg;
    GranularDomain* d = jb->d;
    int j = jb->j0 + r;
    float step = fminf(jb->c->cell, d->cell) * 0.5f;
    int n = (int)ceilf((jb->zhi - jb->zlo) / step) + 1;
    for (int i = jb->i0; i <= jb->i1; i++) {
        int c = dcol(d, i, j);
        float x = d->origin.x + ((float)i + 0.5f) * d->cell, y = d->origin.y + ((float)j + 0.5f) * d->cell;
        float prev = 1e30f, top = FLT_MAX, bot = FLT_MAX;
        for (int k = 0; k < n; k++) { // top-down: the first point inside is the top
            float z = jb->zhi - (float)k * step;
            float phi = granular_collider_sample(jb->c, mat4_mul_point(jb->inv, v3(x, y, z)));
            if (phi < 0.0f) {
                top = prev < 1e29f ? z + step * phi / (phi - prev) : z;
                break;
            }
            prev = phi;
        }
        if (top == FLT_MAX) continue;
        prev = 1e30f;
        for (int k = 0; k < n; k++) { // bottom-up: the bottom
            float z = jb->zlo + (float)k * step;
            float phi = granular_collider_sample(jb->c, mat4_mul_point(jb->inv, v3(x, y, z)));
            if (phi < 0.0f) {
                bot = prev < 1e29f ? z - step * phi / (phi - prev) : z;
                break;
            }
            prev = phi;
        }
        float* ct = d->contact + (size_t)c * 2;
        if (top > ct[0] || ct[0] == FLT_MAX) ct[0] = ct[0] == FLT_MAX ? top : fmaxf(ct[0], top);
        if (bot < ct[1]) ct[1] = bot;
    }
}

// d->contact: per column the colliders' highest top [0] and lowest bottom [1] (FLT_MAX: none), and tile_touch for the
// tiles they reach (within the margin of the surface)
static void collider_contacts(GranularDomain* d) {
    size_t n = (size_t)d->nx * d->ny;
    for (size_t i = 0; i < n * 2; i++) d->contact[i] = FLT_MAX;
    memset(d->tile_touch, 0, (size_t)d->tx * d->ty);
    for (int k = 0; k < d->ncol; k++) {
        const GranularCollider* c = d->col[k];
        ColBox b = collider_world_box(c);
        float m = d->gs.margin + d->cell;
        int i0 = (int)floorf((b.lo.x - m - d->origin.x) / d->cell), i1 = (int)floorf((b.hi.x + m - d->origin.x) / d->cell);
        int j0 = (int)floorf((b.lo.y - m - d->origin.y) / d->cell), j1 = (int)floorf((b.hi.y + m - d->origin.y) / d->cell);
        if (i1 < 0 || j1 < 0 || i0 >= d->nx || j0 >= d->ny) continue;
        if (i0 < 0) i0 = 0;
        if (j0 < 0) j0 = 0;
        if (i1 >= d->nx) i1 = d->nx - 1;
        if (j1 >= d->ny) j1 = d->ny - 1;
        // quick reject: the collider is far above the surface of its footprint
        float hmax = -FLT_MAX;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) hmax = fmaxf(hmax, d->height[dcol(d, i, j)]);
        if (b.lo.z > hmax + m) continue;
        ContactJob jb = { d, c, d->col_inv[k], i0, i1, j0, j1, b.lo.z - d->cell, b.hi.z + d->cell };
        tl_parallel_for(j1 - j0 + 1, contact_row, &jb);
        // tiles within the margin: any column whose surface is near the collider (the collider's xy box grown by the
        // margin, where its bottom is below the surface + margin). A collider at rest wakes nothing (what it pressed
        // has settled under it).
        if (!d->col_moving[k]) continue;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float bz = b.lo.z;
                if (bz < d->height[dcol(d, i, j)] + m) d->tile_touch[dtile_of(d, i, j)] = 1;
            }
    }
}

// ---------------------------------------------------------------------------
// Heightfield operations: the angle of repose, the trails
// ---------------------------------------------------------------------------

typedef struct RelaxJob {
    GranularDomain* d;
    const float* in;
    float* out;
    float slope; // max height difference between neighbors (m)
    float rate;
    int i0, i1, j0, j1;
    const uint8_t* fixed; // columns that don't move (pressed), NULL
} RelaxJob;

// Mass-conserving slope limiting (thermal erosion): each edge between neighbors moves the excess over the slope
// halfway, the flux the same seen from both sides (Jacobi: out = in + inflow - outflow).
static void relax_row(void* arg, int r) {
    RelaxJob* jb = arg;
    GranularDomain* d = jb->d;
    int j = jb->j0 + r;
    for (int i = jb->i0; i <= jb->i1; i++) {
        int c = dcol(d, i, j);
        float h = jb->in[c], acc = 0.0f;
        if ((jb->fixed && jb->fixed[c]) || d->tile_active[dtile_of(d, i, j)]) {
            jb->out[c] = h;
            continue;
        }
        static const int di[4] = { 1, -1, 0, 0 }, dj[4] = { 0, 0, 1, -1 };
        for (int k = 0; k < 4; k++) {
            int ni = i + di[k], nj = j + dj[k];
            if (ni < 0 || nj < 0 || ni >= d->nx || nj >= d->ny) continue;
            int nc = dcol(d, ni, nj);
            if ((jb->fixed && jb->fixed[nc]) || d->tile_active[dtile_of(d, ni, nj)]) continue;
            float diff = h - jb->in[nc];
            if (diff > jb->slope) acc -= (diff - jb->slope) * jb->rate;
            else if (-diff > jb->slope) acc += (-diff - jb->slope) * jb->rate;
        }
        jb->out[c] = h + acc;
    }
}

// Relaxes the columns of the dirty tiles (and a tile around them), iterations times; the bed follows the height where
// no tile is awake
static void relax_region(GranularDomain* d, const uint8_t* tiles, float slope, int iterations, const uint8_t* fixed) {
    int ti0 = d->tx, ti1 = -1, tj0 = d->ty, tj1 = -1;
    for (int tj = 0; tj < d->ty; tj++)
        for (int ti = 0; ti < d->tx; ti++)
            if (tiles[tj * d->tx + ti]) {
                if (ti < ti0) ti0 = ti;
                if (ti > ti1) ti1 = ti;
                if (tj < tj0) tj0 = tj;
                if (tj > tj1) tj1 = tj;
            }
    if (ti1 < 0) return;
    ti0 = ti0 > 0 ? ti0 - 1 : 0;
    tj0 = tj0 > 0 ? tj0 - 1 : 0;
    ti1 = ti1 + 1 < d->tx ? ti1 + 1 : d->tx - 1;
    tj1 = tj1 + 1 < d->ty ? tj1 + 1 : d->ty - 1;
    int i0 = ti0 * GRAN_TILE, j0 = tj0 * GRAN_TILE;
    int i1 = (ti1 + 1) * GRAN_TILE - 1, j1 = (tj1 + 1) * GRAN_TILE - 1;
    if (i1 >= d->nx) i1 = d->nx - 1;
    if (j1 >= d->ny) j1 = d->ny - 1;
    size_t n = (size_t)d->nx * d->ny;
    float* tmp = malloc(sizeof(float) * n);
    if (!tmp) return;
    memcpy(tmp, d->height, sizeof(float) * n);
    RelaxJob jb = { d, NULL, NULL, slope, 0.2f, i0, i1, j0, j1, fixed };
    for (int it = 0; it < iterations; it++) {
        jb.in = (it & 1) ? tmp : d->height;
        jb.out = (it & 1) ? d->height : tmp;
        tl_parallel_for(j1 - j0 + 1, relax_row, &jb);
    }
    if (iterations & 1) memcpy(d->height, tmp, sizeof(float) * n);
    free(tmp);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            int c = dcol(d, i, j);
            if (!d->tile_active[dtile_of(d, i, j)]) d->bed[c] = d->height[c];
        }
    for (int tj = tj0; tj <= tj1; tj++)
        for (int ti = ti0; ti <= ti1; ti++) d->tile_dirty[tj * d->tx + ti] = 1;
}

static float repose_slope(const GranularDomain* d) {
    float phi = d->model.friction;
    if (d->gs.material == GRAN_MUD) phi = TL_DEG2RAD(12.0f) + d->gs.cohesion * TL_DEG2RAD(15.0f);
    phi = fminf(phi + d->gs.cohesion * TL_DEG2RAD(10.0f), TL_DEG2RAD(70.0f));
    return tanf(phi) * d->cell;
}


// ---------------------------------------------------------------------------
// The spike limit and the splashes (S4)
// ---------------------------------------------------------------------------
static bool grains_reserve(GranularDomain* d, int n); // below
// ---------------------------------------------------------------------------

typedef struct SpikeJob {
    GranularDomain* d;
    float lim;
    int stride;
} SpikeJob;

// One row: an awake column more than the limit above the median of its neighborhood stops there (the material above
// it is grains: what clings to a body rising out of the ground, or flies, never stretches the surface up). The
// neighborhood: 5 x 5 samples `stride` columns apart (about 36 cm whatever the cell: thin columns are outvoted)
static void spike_row(void* arg, int j) {
    SpikeJob* jb = arg;
    GranularDomain* d = jb->d;
    const float* raw = d->raw_height;
    int st = jb->stride;
    for (int i = 0; i < d->nx; i++) {
        int c = dcol(d, i, j);
        if (!d->tile_active[dtile_of(d, i, j)]) continue;
        float v[25];
        int n = 0;
        for (int dj = -2; dj <= 2; dj++)
            for (int di = -2; di <= 2; di++) {
                int ni = i + di * st, nj = j + dj * st;
                ni = ni < 0 ? 0 : (ni >= d->nx ? d->nx - 1 : ni);
                nj = nj < 0 ? 0 : (nj >= d->ny ? d->ny - 1 : nj);
                float h = raw[dcol(d, ni, nj)];
                int k = n++;
                while (k > 0 && v[k - 1] > h) { // insertion: kept sorted
                    v[k] = v[k - 1];
                    k--;
                }
                v[k] = h;
            }
        float cap = fmaxf(v[12] + jb->lim, d->bed[c]);
        if (raw[c] > cap) {
            d->height[c] = cap;
            d->tile_dirty[dtile_of(d, i, j)] = 1;
        }
    }
}

static void limit_spikes(GranularDomain* d) {
    float lim = d->gs.spike_limit;
    if (lim <= 0.0f) return;
    size_t n = (size_t)d->nx * d->ny;
    if (!d->raw_height) d->raw_height = malloc(sizeof(float) * n);
    if (!d->raw_height) return;
    memcpy(d->raw_height, d->height, sizeof(float) * n);
    int stride = (int)lroundf(0.09f / fmaxf(d->cell, 1e-4f));
    SpikeJob jb = { d, fmaxf(lim, d->cell), stride < 1 ? 1 : (stride > 6 ? 6 : stride) };
    tl_parallel_for(d->ny, spike_row, &jb);
}

static bool splash_reserve(GranularDomain* d, int n) {
    if (n <= d->sp_cap) return true;
    int cap = d->sp_cap ? d->sp_cap * 2 : 1024;
    while (cap < n) cap *= 2;
    float* p = realloc(d->sp, sizeof(float) * 8 * (size_t)cap);
    if (!p) return false;
    d->sp = p;
    d->sp_cap = cap;
    return true;
}

#define SPLASH_MAX 100000

// Throws `vol` m^3 from column (i, j) at height z, pressed down at `speed` m/s: grains of the spacing's volume (larger
// clods once there are many) flying outward from `center` and up. Returns the volume thrown.
static float splash_emit(GranularDomain* d, int i, int j, float z, float vol, float speed, float cx, float cy) {
    if (vol <= 0.0f || d->sp_count >= SPLASH_MAX) return 0.0f;
    float unit = d->spacing * d->spacing * d->spacing * 2.0f;
    int n = (int)ceilf(vol / unit);
    int room = SPLASH_MAX - d->sp_count;
    if (n > 24) n = 24; // at most this many per column and frame: bigger clods instead
    if (n > room) n = room;
    if (n <= 0 || !splash_reserve(d, d->sp_count + n)) return 0.0f;
    float x = d->origin.x + ((float)i + 0.5f) * d->cell, y = d->origin.y + ((float)j + 0.5f) * d->cell;
    float ox = x - cx, oy = y - cy, ol = sqrtf(ox * ox + oy * oy);
    if (ol < 1e-4f) ox = 1.0f, oy = 0.0f, ol = 1.0f;
    ox /= ol, oy /= ol;
    float each = vol / (float)n;
    float vs = fminf(d->gs.splash * speed * 0.7f, 12.0f);
    for (int k = 0; k < n; k++) {
        uint32_t seed = hash_u((uint32_t)(dcol(d, i, j) * 977 + k * 131) ^ (d->frames * 2654435761u));
        float r1 = hash_f(seed), r2 = hash_f(seed ^ 0x9E3779B9u), r3 = hash_f(seed ^ 0x7F4A7C15u), r4 = hash_f(seed ^ 0x85EBCA6Bu);
        float a = (r1 - 0.5f) * 1.6f; // spread around the outward direction
        float cs = cosf(a), sn = sinf(a);
        float dx = ox * cs - oy * sn, dy = ox * sn + oy * cs;
        float up = vs * (0.8f + 0.6f * r2), out = vs * (0.35f + 0.6f * r3);
        float* p = d->sp + (size_t)d->sp_count * 8;
        p[0] = x + (r4 - 0.5f) * d->cell * 0.8f;
        p[1] = y + (r3 - 0.5f) * d->cell * 0.8f;
        p[2] = z + d->spacing;
        p[3] = each;
        p[4] = dx * out, p[5] = dy * out, p[6] = up;
        p[7] = cbrtf(each * 0.75f / TL_PI); // the radius of a ball of that volume
        d->sp_count++;
    }
    return vol;
}

// The splashes fly (gravity, air drag) and land: their volume goes back into the column under them (the trails' height,
// or the bed and the surface where no tile is awake); out of the terrain they are gone
static void splash_step(GranularDomain* d, float frame_dt) {
    if (!d->sp_count) return;
    int sub = 3;
    float dt = frame_dt / (float)sub;
    vec3 g = d->gravity;
    int w = 0;
    for (int k = 0; k < d->sp_count; k++) {
        float* p = d->sp + (size_t)k * 8;
        bool landed = false, gone = false;
        for (int s = 0; s < sub && !landed && !gone; s++) {
            float drag = expf(-0.4f * dt);
            p[4] = p[4] * drag + g.x * dt;
            p[5] = p[5] * drag + g.y * dt;
            p[6] = p[6] * drag + g.z * dt;
            p[0] += p[4] * dt, p[1] += p[5] * dt, p[2] += p[6] * dt;
            int ci = (int)floorf((p[0] - d->origin.x) / d->cell), cj = (int)floorf((p[1] - d->origin.y) / d->cell);
            if (ci < 0 || cj < 0 || ci >= d->nx || cj >= d->ny || p[2] < d->zmin) {
                gone = true;
                break;
            }
            int c = dcol(d, ci, cj);
            if (p[6] <= 0.0f && p[2] <= d->height[c] + 0.5f * p[7]) {
                float dh = p[3] / (d->cell * d->cell);
                d->height[c] += dh;
                if (!d->tile_active[dtile_of(d, ci, cj)]) d->bed[c] = d->height[c];
                d->attrs[c * 4] = 255;
                d->attrs[c * 4 + 2] = 255;
                d->tile_dirty[dtile_of(d, ci, cj)] = 1;
                landed = true;
            }
        }
        if (landed || gone) continue;
        if (w != k) memcpy(d->sp + (size_t)w * 8, p, sizeof(float) * 8);
        w++;
    }
    d->sp_count = w;
}

// The splashes drawn with the grains (their own radius)
static void splash_grains(GranularDomain* d) {
    if (!d->sp_count || d->gs.show == GRAN_SHOW_NONE || !grains_reserve(d, d->grain_count + d->sp_count)) return;
    for (int k = 0; k < d->sp_count; k++) {
        const float* p = d->sp + (size_t)k * 8;
        float* g = d->grains + (size_t)d->grain_count * 4;
        g[0] = p[0], g[1] = p[1], g[2] = p[2], g[3] = fmaxf(p[7], d->spacing * 0.5f) * d->gs.grain_scale;
        d->grain_count++;
    }
}
// The trails mode: what presses the surface pushes it down to its bottom; a share of that volume goes to a rim around
// the contact, the rest compacts; the pressed part springs back by the elasticity when released; slopes relax.
static void trails_frame(GranularDomain* d, float frame_dt) {
    size_t n = (size_t)d->nx * d->ny;
    uint8_t* pressed = calloc(n, 1);
    float* push = calloc(n, sizeof(float));

    if (!pressed || !push) {
        free(pressed);
        free(push);
        return;
    }
    memset(d->tile_dirty, 0, (size_t)d->tx * d->ty);
    int i0 = d->nx, i1 = -1, j0 = d->ny, j1 = -1;
    float comp = clampf(d->gs.compaction, 0.0f, 1.0f), el = clampf(d->gs.elasticity, 0.0f, 1.0f);
    for (int j = 0; j < d->ny; j++)
        for (int i = 0; i < d->nx; i++) {
            int c = dcol(d, i, j);
            float top = d->contact[c * 2], bot = d->contact[c * 2 + 1];
            if (top == FLT_MAX) continue;
            float h = d->height[c];
            // pressing from above (the collider sticks out of the surface); one entirely buried is left alone
            if (bot < h && top > h - d->cell) {
                float floorz = d->rest[c] - d->gs.max_depth;
                float nh = fmaxf(bot, floorz);
                float dz = h - nh;
                d->height[c] = d->bed[c] = nh;
                d->elastic[c] = fmaxf(d->elastic[c], (d->elastic[c] + dz) * el);
                push[c] = dz * (1.0f - comp);
                if (dz > 0.0f) d->dens[c] = fminf(d->dens[c] + dz * comp / fmaxf(h - floorz, d->cell), 3.0f);
            }
            if (bot < h + d->cell) pressed[c] = 1;
            if (pressed[c]) {
                d->attrs[c * 4] = 255;
                d->attrs[c * 4 + 2] = 255;
                if (i < i0) i0 = i;
                if (i > i1) i1 = i;
                if (j < j0) j0 = j;
                if (j > j1) j1 = j;
            }
        }
    // the splashes: what was pressed fast throws a share of its volume up and out from the impact's center (S4)
    if (d->gs.splash > 0.0f && frame_dt > 0.0f && i1 >= 0) {
        double sx = 0.0, sy = 0.0, sw = 0.0;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                float w = push[dcol(d, i, j)];
                if (w > 0.0f) sx += (i + 0.5) * w, sy += (j + 0.5) * w, sw += w;
            }
        if (sw > 0.0) {
            float cx = d->origin.x + (float)(sx / sw) * d->cell, cy = d->origin.y + (float)(sy / sw) * d->cell;
            float keep = fmaxf(1.0f - comp, 0.05f), thr = fmaxf(d->gs.splash_speed, 0.01f);
            for (int j = j0; j <= j1; j++)
                for (int i = i0; i <= i1; i++) {
                    int c = dcol(d, i, j);
                    if (push[c] <= 0.0f) continue;
                    float dz = push[c] / keep, speed = dz / frame_dt;
                    float x = (speed - thr) / (2.0f * thr);
                    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
                    float f = fminf(d->gs.splash * x * x * (3.0f - 2.0f * x), 0.8f);
                    if (f <= 0.0f) continue;
                    float area = d->cell * d->cell;
                    float thrown = splash_emit(d, i, j, d->height[c] + dz, push[c] * f * area, speed, cx, cy);
                    push[c] -= thrown / area;
                }
        }
    }
    if (i1 >= 0) {
        int pad = 6;
        i0 = i0 - pad < 0 ? 0 : i0 - pad;
        j0 = j0 - pad < 0 ? 0 : j0 - pad;
        i1 = i1 + pad >= d->nx ? d->nx - 1 : i1 + pad;
        j1 = j1 + pad >= d->ny ? d->ny - 1 : j1 + pad;
        // the pushed volume goes outward, from each pressed column to its neighbors closer to the free ground (a
        // breadth-first distance from the free columns): the first free columns take all of it (the rim; the
        // relaxation below gives it its slope)
        int rw = i1 - i0 + 1, rh = j1 - j0 + 1;
        int* dist = malloc(sizeof(int) * (size_t)rw * rh);
        int* queue = malloc(sizeof(int) * (size_t)rw * rh);
        if (dist && queue) {
            int qh = 0, qt = 0, maxd = 0;
            for (int j = 0; j < rh; j++)
                for (int i = 0; i < rw; i++) {
                    int q = j * rw + i;
                    if (pressed[dcol(d, i0 + i, j0 + j)]) dist[q] = INT32_MAX;
                    else {
                        dist[q] = 0;
                        queue[qt++] = q;
                    }
                }
            static const int di[4] = { 1, -1, 0, 0 }, dj[4] = { 0, 0, 1, -1 };
            while (qh < qt) {
                int q = queue[qh++], qi = q % rw, qj = q / rw;
                for (int k = 0; k < 4; k++) {
                    int ni = qi + di[k], nj = qj + dj[k];
                    if (ni < 0 || nj < 0 || ni >= rw || nj >= rh) continue;
                    int nq = nj * rw + ni;
                    if (dist[nq] != INT32_MAX) continue;
                    dist[nq] = dist[q] + 1;
                    if (dist[nq] > maxd) maxd = dist[nq];
                    queue[qt++] = nq;
                }
            }
            // farthest first: queue holds the cells in increasing distance
            for (int k = qt - 1; k >= 0; k--) {
                int q = queue[k], qi = q % rw, qj = q / rw;
                if (dist[q] == 0) break;
                int c = dcol(d, i0 + qi, j0 + qj);
                if (push[c] == 0.0f) continue;
                int nb[4], nn = 0;
                for (int e = 0; e < 4; e++) {
                    int ni = qi + di[e], nj = qj + dj[e];
                    if (ni < 0 || nj < 0 || ni >= rw || nj >= rh) continue;
                    if (dist[nj * rw + ni] == dist[q] - 1) nb[nn++] = dcol(d, i0 + ni, j0 + nj);
                }
                if (!nn) continue;
                float share = push[c] / (float)nn;
                for (int e = 0; e < nn; e++) push[nb[e]] += share;
                push[c] = 0.0f;
            }
            (void)maxd;
        }
        free(dist);
        free(queue);
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++) {
                int c = dcol(d, i, j);
                if (push[c] != 0.0f) {
                    d->height[c] += push[c]; // free columns take it (pressed ones only keep a remainder)
                    d->bed[c] = d->height[c];
                    d->attrs[c * 4] = 255;
                    d->attrs[c * 4 + 2] = 255;
                }
                d->tile_dirty[dtile_of(d, i, j)] = 1;
            }
    }
    // spring back where nothing presses any more
    for (size_t c = 0; c < n; c++)
        if (!pressed[c] && d->elastic[c] > 1e-6f) {
            float up = d->elastic[c] * 0.3f;
            d->height[c] += up;
            d->bed[c] = d->height[c];
            d->elastic[c] -= up;
            if (d->elastic[c] < 1e-5f) d->elastic[c] = 0.0f;
            d->tile_dirty[dtile_of(d, (int)(c % (size_t)d->nx), (int)(c / (size_t)d->nx))] = 1;
        }
    splash_step(d, frame_dt); // the splashes in flight land (S4)
    relax_region(d, d->tile_dirty, repose_slope(d), 4, pressed);
    free(pressed);
    free(push);
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

static bool world_reserve(GranularDomain* d, int n) {
    if (n <= d->world_cap) return true;
    int cap = d->world_cap ? d->world_cap : 4096;
    while (cap < n) cap *= 2;
    float* w = realloc(d->world, sizeof(float) * (size_t)cap);
    if (!w) return false;
    d->world = w;
    d->world_cap = cap;
    return true;
}

static void put_rows(float* dst, mat4 m) { // a 3x4 of rows
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) dst[r * 4 + c] = m.m[c * 4 + r];
}

bool gd_build_world(GranularDomain* d, float frame_dt) {
    size_t ncols = (size_t)d->nx * d->ny;
    int need = GKW_HEADER + (int)ncols;
    for (int k = 0; k < d->ncol; k++) {
        const GranularCollider* c = d->col[k];
        int ns = c->nx * c->ny * c->nz;
        need += GKC_HEADER + ns * (c->vel ? 4 : 1);
    }
    need += d->fnx * d->fny * d->fnz * 3;
    if (!world_reserve(d, need)) return false;
    float* w = d->world;
    memset(w, 0, sizeof(float) * GKW_HEADER);
    const GranularModel* m = &d->model;
    w[GKW_DX] = d->cell;
    w[GKW_INV_DX] = 1.0f / d->cell;
    w[GKW_ORIGIN] = d->origin.x;
    w[GKW_ORIGIN + 1] = d->origin.y;
    w[GKW_ORIGIN + 2] = d->zmin;
    w[GKW_GRAVITY] = d->gravity.x;
    w[GKW_GRAVITY + 1] = d->gravity.y;
    w[GKW_GRAVITY + 2] = d->gravity.z;
    w[GKW_MODEL] = (float)m->model;
    w[GKW_MU] = m->mu;
    w[GKW_LAMBDA] = m->lambda;
    w[GKW_ALPHA] = m->alpha;
    w[GKW_COHESION] = m->cohesion;
    w[GKW_THETA_C] = m->theta_c;
    w[GKW_THETA_S] = m->theta_s;
    w[GKW_XI] = m->xi;
    w[GKW_YIELD] = m->yield_stress;
    w[GKW_VISCOSITY] = m->viscosity;
    w[GKW_INV_RHO] = 1.0f / m->density;
    int sub = granular_substeps(&d->gs, frame_dt);
    w[GKW_VCAP] = d->cell / (frame_dt / (float)sub);
    w[GKW_BED_NX] = (float)d->nx;
    w[GKW_BED_NY] = (float)d->ny;
    w[GKW_BED_X0] = d->origin.x;
    w[GKW_BED_Y0] = d->origin.y;
    w[GKW_BED_OFF] = (float)GKW_HEADER;
    w[GKW_BED_FRICTION] = tanf(m->friction);
    w[GKW_KILL_Z] = d->zmin + d->cell;
    w[GKW_FRAME_DT] = frame_dt;
    w[GKW_DAMPING] = clampf(d->gs.damping, 0.0f, 1.0f);
    w[GKW_ADHESION] = clampf(d->gs.adhesion, 0.0f, 1.0f) * 25.0f; // mud (0.7) holds more than gravity: hangs under a body
    w[GKW_SPLASH] = clampf(d->gs.splash, 0.0f, 2.0f) * 0.6f; // a share of the impact speed (the ejecta are slower than it)
    w[GKW_SPLASH_MIN] = fmaxf(d->gs.splash_speed, 0.0f);
    memcpy(w + GKW_HEADER, d->bed, sizeof(float) * ncols);
    int off = GKW_HEADER + (int)ncols;
    w[GKW_COLLIDERS] = (float)d->ncol;
    w[GKW_COLLIDER_OFF] = (float)off;
    d->fb_count = 0;
    memset(d->fb, 0, sizeof d->fb);
    d->fb_frame_dt = frame_dt;
    for (int k = 0; k < d->ncol; k++) {
        const GranularCollider* c = d->col[k];
        int ns = c->nx * c->ny * c->nz;
        float* r = w + off;
        memset(r, 0, sizeof(float) * GKC_HEADER);
        int next = off + GKC_HEADER + ns * (c->vel ? 4 : 1);
        r[GKC_NEXT] = (float)next;
        r[GKC_N] = (float)c->nx;
        r[GKC_N + 1] = (float)c->ny;
        r[GKC_N + 2] = (float)c->nz;
        r[GKC_ORIGIN] = c->origin.x;
        r[GKC_ORIGIN + 1] = c->origin.y;
        r[GKC_ORIGIN + 2] = c->origin.z;
        r[GKC_CELL] = c->cell;
        put_rows(r + GKC_W0, c->world0);
        put_rows(r + GKC_W1, c->world1);
        mat4 l0 = mat4_identity(), l1 = mat4_identity();
        mat4_inverse(c->world0, &l0);
        mat4_inverse(c->world1, &l1);
        put_rows(r + GKC_L0, l0);
        put_rows(r + GKC_L1, l1);
        r[GKC_FRICTION] = c->friction;
        r[GKC_VEL_MODE] = c->vel ? 1.0f : 0.0f;
        r[GKC_THICKNESS] = c->thickness;
        r[GKC_DATA] = (float)(off + GKC_HEADER);
        r[GKC_FEEDBACK] = -1.0f;
        if (c->feedback && d->fb_count < GK_FB_MAX) {
            d->fb_object[d->fb_count] = c->object;
            r[GKC_FEEDBACK] = (float)d->fb_count++;
        }
        ColBox cb = collider_world_box(c); // the frame's start and end
        float grow = c->cell + c->thickness + d->cell;
        r[GKC_BOX] = cb.lo.x - grow, r[GKC_BOX + 1] = cb.lo.y - grow, r[GKC_BOX + 2] = cb.lo.z - grow;
        r[GKC_BOX + 3] = cb.hi.x + grow, r[GKC_BOX + 4] = cb.hi.y + grow, r[GKC_BOX + 5] = cb.hi.z + grow;
        memcpy(r + GKC_HEADER, c->sdf, sizeof(float) * (size_t)ns);
        if (c->vel) memcpy(r + GKC_HEADER + ns, c->vel, sizeof(float) * 3 * (size_t)ns);
        off = next;
    }
    w[GKW_FIELD_N] = (float)d->fnx;
    w[GKW_FIELD_N + 1] = (float)d->fny;
    w[GKW_FIELD_N + 2] = (float)d->fnz;
    w[GKW_FIELD_ORIGIN] = d->forigin.x;
    w[GKW_FIELD_ORIGIN + 1] = d->forigin.y;
    w[GKW_FIELD_ORIGIN + 2] = d->forigin.z;
    w[GKW_FIELD_CELL] = d->fcell > 0.0f ? d->fcell : 1.0f;
    w[GKW_FIELD_OFF] = (float)off;
    if (d->fnx) memcpy(w + off, d->field, sizeof(float) * 3 * (size_t)d->fnx * d->fny * d->fnz);
    off += d->fnx * d->fny * d->fnz * 3;
    d->world_count = off;
    return true;
}

typedef struct ReduceJob {
    GranularDomain* d;
    int chunk;
    float* tile_speed_part; // per chunk then reduced
} ReduceJob;

static void atomic_max_f(volatile int32_t* p, float v) { // v >= 0: the bits order like the floats
    int32_t b;
    memcpy(&b, &v, 4);
    for (;;) {
        int32_t old = tl_atomic_load(p);
        if (old >= b || tl_atomic_cas(p, old, b)) return;
    }
}

static void reduce_chunk(void* arg, int k) {
    ReduceJob* jb = arg;
    GranularDomain* d = jb->d;
    int a = k * jb->chunk, b = a + jb->chunk;
    if (b > d->count) b = d->count;
    for (int i = a; i < b; i++) {
        const float* p = d->p + (size_t)i * GKP_FLOATS;
        int ci = (int)floorf((p[0] - d->origin.x) / d->cell), cj = (int)floorf((p[1] - d->origin.y) / d->cell);
        if (ci < 0 || cj < 0 || ci >= d->nx || cj >= d->ny) continue;
        int c = dcol(d, ci, cj);
        float mf = p[GKP_X + 3];
        tl_atomic_add(&d->col_n[c], (int32_t)floorf(mf * 4096.0f + 0.5f));
        const float* f = p + GKP_F;
        float j = f[0] * (f[4] * f[8] - f[5] * f[7]) - f[1] * (f[3] * f[8] - f[5] * f[6]) + f[2] * (f[3] * f[7] - f[4] * f[6]);
        tl_atomic_add(&d->col_vol[c], (int32_t)floorf(mf * j * p[GKP_V + 3] * 4096.0f + 0.5f));
        uint32_t oz = gk_ordered(p[2]);
        for (;;) { // atomic max of the ordered height
            uint32_t old = (uint32_t)tl_atomic_load((volatile int32_t*)&d->col_top[c]);
            if (old >= oz || tl_atomic_cas((volatile int32_t*)&d->col_top[c], (int32_t)old, (int32_t)oz)) break;
        }
        float sp = sqrtf(p[4] * p[4] + p[5] * p[5] + p[6] * p[6]);
        atomic_max_f((volatile int32_t*)&d->tile_speed[dtile_of(d, ci, cj)], sp);
    }
}

void gd_reduce_cpu(GranularDomain* d) {
    size_t n = (size_t)d->nx * d->ny;
    memset(d->col_n, 0, sizeof(int32_t) * n);
    memset(d->col_vol, 0, sizeof(int32_t) * n);
    memset(d->col_top, 0, sizeof(uint32_t) * n);
    memset(d->tile_speed, 0, sizeof(float) * (size_t)d->tx * d->ty);
    ReduceJob jb = { d, 8192, NULL };
    tl_parallel_for((d->count + jb.chunk - 1) / jb.chunk, reduce_chunk, &jb);
}

// The surface of the awake columns from their particles; tiles with particles wake (no spawn)
static void heights_from_particles(GranularDomain* d) {
    for (int j = 0; j < d->ny; j++)
        for (int i = 0; i < d->nx; i++) {
            int c = dcol(d, i, j), t = dtile_of(d, i, j);
            if (d->col_n[c] && !d->tile_active[t]) {
                d->tile_active[t] = 1;
                d->tile_calm[t] = 0;
            }
            if (!d->tile_active[t]) continue;
            // the top of its stack of grains (a dent where something pressed them together), never more than a
            // grain above what their volume fills (a grain flying over the column is not ground)
            float vol = d->bed[c] + (float)d->col_vol[c] / 4096.0f * d->hp;
            float top = d->col_top[c] ? gk_unordered(d->col_top[c]) + 0.5f * d->spacing : d->bed[c];
            float nh = d->col_n[c] ? clampf(top, d->bed[c], vol + d->spacing) : d->bed[c];
            if (fabsf(nh - d->height[c]) > 1e-6f) {
                if (fabsf(nh - d->height[c]) > 0.1f * d->hp) {
                    d->attrs[c * 4] = 255;
                    d->attrs[c * 4 + 2] = 255;
                }
                d->height[c] = nh;
                d->tile_dirty[t] = 1;
            }
        }
}

// Quiet tiles (nothing touching them, particles slower than the settle speed for SETTLE_FRAMES frames, the
// neighbors quiet too: nothing in flight across the seam) are marked in tile_settle
// The static bed must hold itself up: where an awake column has gone lower than its neighbor's bed by more than the
// material stands (the angle of repose), the neighbor's static part wakes down to the stable height and slides in.
// Repeated every frame, a hole's walls fall back until the slopes are at rest (a crater, not a shaft). Returns the
// particles made.
static int support_bed(GranularDomain* d) {
    size_t n = (size_t)d->nx * d->ny;
    float slope = tanf(fminf(d->model.friction + d->gs.cohesion * TL_DEG2RAD(15.0f), TL_DEG2RAD(80.0f))) * d->cell;
    float* target = NULL;
    for (int j = 0; j < d->ny; j++)
        for (int i = 0; i < d->nx; i++) {
            int c = dcol(d, i, j);
            if (!d->tile_active[dtile_of(d, i, j)]) continue;
            float hc = d->height[c];
            static const int di[4] = { 1, -1, 0, 0 }, dj[4] = { 0, 0, 1, -1 };
            for (int k = 0; k < 4; k++) {
                int ni = i + di[k], nj = j + dj[k];
                if (ni < 0 || nj < 0 || ni >= d->nx || nj >= d->ny) continue;
                int nc = dcol(d, ni, nj);
                if (d->bed[nc] <= hc + slope + d->spacing) continue;
                if (!target) {
                    target = malloc(sizeof(float) * n);
                    if (!target) return 0;
                    for (size_t q = 0; q < n; q++) target[q] = FLT_MAX;
                }
                target[nc] = fminf(target[nc], hc + slope);
            }
        }
    if (!target) return 0;
    int made = 0;
    for (int j = 0; j < d->ny; j++)
        for (int i = 0; i < d->nx; i++) {
            int c = dcol(d, i, j);
            if (target[c] == FLT_MAX) continue;
            int m = spawn_column(d, i, j, target[c]);
            if (m) {
                made += m;
                touch_tile_cols(d, dtile_of(d, i, j));
            }
        }
    free(target);
    return made;
}

static void decide_settle(GranularDomain* d) {
    int nt = d->tx * d->ty;
    memset(d->tile_settle, 0, (size_t)nt);
    for (int t = 0; t < nt; t++) {
        if (!d->tile_active[t]) continue;
        d->tile_dirty[t] = 1;
        bool airborne = false; // sticky material held up by a collider (mud on a lifted body) is not ground yet
        { // material held up by a collider (mud on a lifted body) or flying is not ground yet
            int ti = t % d->tx, tj = t / d->tx;
            for (int j = tj * GRAN_TILE; j < (tj + 1) * GRAN_TILE && j < d->ny && !airborne; j++)
                for (int i = ti * GRAN_TILE; i < (ti + 1) * GRAN_TILE && i < d->nx && !airborne; i++) {
                    int c = dcol(d, i, j);
                    airborne = d->col_top[c] && gk_unordered(d->col_top[c]) > d->height[c] + 4.0f * d->cell;
                }
        }
        if (!d->tile_touch[t] && !airborne && d->tile_speed[t] < d->gs.settle_speed) d->tile_calm[t]++;
        else d->tile_calm[t] = 0;
        if (d->tile_calm[t] >= SETTLE_FRAMES) d->tile_settle[t] = 1;
    }
    for (int t = 0; t < nt; t++) {
        if (!d->tile_settle[t]) continue;
        int ti = t % d->tx, tj = t / d->tx;
        bool ok = true;
        for (int dj = -1; dj <= 1 && ok; dj++)
            for (int di = -1; di <= 1 && ok; di++) {
                int ni = ti + di, nj = tj + dj;
                if (ni < 0 || nj < 0 || ni >= d->tx || nj >= d->ty) continue;
                int u = nj * d->tx + ni;
                if (d->tile_active[u] && d->tile_speed[u] >= d->gs.settle_speed * 4.0f) ok = false;
            }
        if (!ok) d->tile_settle[t] = 0;
    }
}

// The tiles in tile_settle go back to the heightfield: their surface becomes the bed (their particles are removed by
// the compaction that follows)
static void apply_settle(GranularDomain* d, GranularStepStats* st) {
    for (int t = 0; t < d->tx * d->ty; t++) {
        if (!d->tile_settle[t]) continue;
        int ti = t % d->tx, tj = t / d->tx;
        for (int j = tj * GRAN_TILE; j < (tj + 1) * GRAN_TILE && j < d->ny; j++)
            for (int i = ti * GRAN_TILE; i < (ti + 1) * GRAN_TILE && i < d->nx; i++) {
                int c = dcol(d, i, j);
                if (d->col_n[c] > 0) { // one density for the whole column: its mass is kept exactly
                    float mass = (float)d->col_n[c] / 4096.0f * d->hp;
                    float base = d->dens[c] * (d->bed[c] - d->zmin);
                    d->dens[c] = clampf((base + mass) / fmaxf(d->height[c] - d->zmin, 1e-4f), 0.2f, 4.0f);
                }
                d->bed[c] = d->height[c];
            }
        if (d->tile_active[t] && st) st->settled++;
        d->tile_active[t] = 0;
        d->tile_calm[t] = 0;
        d->tile_dirty[t] = 1;
    }
}

static bool particle_keep(const GranularDomain* d, const float* p) {
    if (!(p[0] == p[0]) || !(p[1] == p[1]) || !(p[2] == p[2])) return false;
    int ci = (int)floorf((p[0] - d->origin.x) / d->cell), cj = (int)floorf((p[1] - d->origin.y) / d->cell);
    if (ci < 0 || cj < 0 || ci >= d->nx || cj >= d->ny) return false;
    if (p[2] < d->zmin + d->cell) return false;
    return !d->tile_settle[dtile_of(d, ci, cj)];
}

// Removes the particles of the settled tiles and the ones that left the terrain (the CPU copy, in order)
static int compact_cpu(GranularDomain* d) {
    int w = 0;
    for (int i = 0; i < d->count; i++) {
        float* p = d->p + (size_t)i * GKP_FLOATS;
        if (!particle_keep(d, p)) {
            static int dbg = -1;
            if (dbg < 0) dbg = getenv("GRAN_DEBUG") != NULL;
            if (dbg && i % 50 == 0) printf("removida: %g %g %g v %g %g %g\n", p[0], p[1], p[2], p[4], p[5], p[6]);
            continue;
        }
        if (w != i) memcpy(d->p + (size_t)w * GKP_FLOATS, p, sizeof(float) * GKP_FLOATS);
        w++;
    }
    int removed = d->count - w;
    d->count = w;
    return removed;
}

static bool grains_reserve(GranularDomain* d, int n) {
    if (n <= d->grain_cap) return true;
    int cap = d->grain_cap ? d->grain_cap : 4096;
    while (cap < n) cap *= 2;
    float* g = realloc(d->grains, sizeof(float) * 4 * (size_t)cap);
    if (!g) return false;
    d->grains = g;
    d->grain_cap = cap;
    return true;
}

// The visible grains: all, or the ones near the surface or moving (Loose)
static void grains_cpu(GranularDomain* d) {
    d->grain_count = 0;
    if (d->gs.show == GRAN_SHOW_NONE || !grains_reserve(d, d->count)) return;
    float r = d->spacing * 0.5f * d->gs.grain_scale;
    for (int i = 0; i < d->count; i++) {
        const float* p = d->p + (size_t)i * GKP_FLOATS;
        if (d->gs.show == GRAN_SHOW_LOOSE) {
            float sp2 = p[4] * p[4] + p[5] * p[5] + p[6] * p[6];
            float h = gd_height_at(d, p[0], p[1]);
            if (p[2] < h - 1.5f * d->spacing && sp2 < 0.01f) continue;
        }
        float* g = d->grains + (size_t)d->grain_count * 4;
        g[0] = p[0], g[1] = p[1], g[2] = p[2], g[3] = r;
        d->grain_count++;
    }
}

static void update_attrs(GranularDomain* d, float frame_dt) {
    size_t n = (size_t)d->nx * d->ny;
    int fade = (int)ceilf(255.0f * frame_dt / 10.0f);
    uint8_t wet = (uint8_t)(clampf(d->gs.wetness, 0.0f, 1.0f) * 255.0f + 0.5f);
    float range = fmaxf(d->gs.trail_range, 1e-3f);
    for (size_t c = 0; c < n; c++) {
        uint8_t* a = d->attrs + c * 4;
        float dh = (d->height[c] - d->rest[c]) / range;
        int g = (int)lroundf(127.5f + clampf(dh, -1.0f, 1.0f) * 127.5f);
        a[1] = (uint8_t)(g < 0 ? 0 : (g > 255 ? 255 : g));
        if (a[2] != 255) a[2] = (uint8_t)(a[2] > fade ? a[2] - fade : 0);
        a[3] = wet;
    }
}

void gd_step_frame(GranularDomain* d, float frame_dt, GranularStepStats* st) {
    d->fb_count = 0; // the coupling of this frame (gd_build_world assigns the slots)
    GranularStepStats local;
    if (!st) st = &local;
    d->mirror_valid = false;
    memset(st, 0, sizeof *st);
    double t0 = tl_time_seconds();
    memset(d->tile_dirty, 0, (size_t)d->tx * d->ty);
    // the age marks of this frame: 255 = changed now, then fading (update_attrs)
    size_t ncols = (size_t)d->nx * d->ny;
    for (size_t c = 0; c < ncols; c++)
        if (d->attrs[c * 4 + 2] == 255) d->attrs[c * 4 + 2] = 254;
    collider_contacts(d);
    double t_contacts = tl_time_seconds();
    if (d->mode == GRAN_MODE_TRAILS) {
        if (gd_particle_count(d)) gd_settle_all(d);
        trails_frame(d, frame_dt);
        update_attrs(d, frame_dt);
        d->grain_count = 0;
        splash_grains(d);
        d->frames++;
        st->ms_total = (tl_time_seconds() - t0) * 1000.0;
        return;
    }
    bool gpu = d->use_gpu && d->gs.device == GRAN_DEVICE_AUTO && granular_gpu_available();
    if (!gpu && d->on_gpu) ggpu_download(d);
    // wake the tiles the colliders reach: their layer down to the colliders' bottom (the material under and around
    // them moves, and what they leave behind collapses); an awake tile deepens when a collider goes below its bed. With
    // the state on the GPU the new particles wait in the CPU copy for the step to append them
    int nt = d->tx * d->ty;
    int before = d->count;
    float* ztop = malloc(sizeof(float) * ncols);
    if (ztop)
        for (size_t c = 0; c < ncols; c++) ztop[c] = d->contact[c * 2 + 1]; // the colliders' bottom
    for (int t = 0; t < nt; t++)
        if (d->tile_touch[t]) {
            st->woke += !d->tile_active[t];
            wake_tile(d, t, ztop);
        }
    free(ztop);
    st->spawned = d->count - before;
    int sub = granular_substeps(&d->gs, frame_dt);
    float dt = frame_dt / (float)sub;
    st->substeps = sub;
    if (gd_build_world(d, frame_dt)) {
        double tm = tl_time_seconds();
        bool ran = false;
        if (gpu) ran = ggpu_step(d, sub, dt, st);
        if (!ran) {
            if (d->on_gpu) ggpu_download(d);
            gmpm_cpu_substeps(d, sub, dt, st);
            gd_reduce_cpu(d);
            st->gpu = false;
        } else {
            st->gpu = true;
        }
        st->ms_mpm = (tl_time_seconds() - tm) * 1000.0;
    }
    double t_mpm = tl_time_seconds();
    heights_from_particles(d);
    limit_spikes(d); // material hanging or flying over the ground shows as grains (S4)
    d->sp_count = 0; // the splashes of the trails mode (the particles splash by themselves here)
    st->spawned += support_bed(d); // the walls of holes fall in (woken for the next frame)
    decide_settle(d);
    apply_settle(d, st);
    double t_settle = tl_time_seconds();
    int prev = gd_particle_count(d);
    if (d->on_gpu) {
        ggpu_finish_frame(d, d->tile_settle);
    } else {
        compact_cpu(d);
        grains_cpu(d);
    }
    st->removed = prev - gd_particle_count(d);
    double t_finish = tl_time_seconds();
    if (st->settled) relax_region(d, d->tile_settle, repose_slope(d), 2, NULL);
    update_attrs(d, frame_dt);
    static int profile = -1;
    if (profile < 0) profile = getenv("TLENDER_GRAN_PROFILE") != NULL;
    if (profile)
        printf("    quadro: contatos %.2f, despertar+mundo %.2f, MPM %.2f, colunas %.2f, final %.2f, atributos %.2f ms\n",
               (t_contacts - t0) * 1e3, st->ms_mpm > 0 ? (t_mpm - t_contacts) * 1e3 - st->ms_mpm : 0.0, st->ms_mpm,
               (t_settle - t_mpm) * 1e3, (t_finish - t_settle) * 1e3, (tl_time_seconds() - t_finish) * 1e3);
    st->particles = gd_particle_count(d);
    st->tiles_active = gd_tiles_active(d);
    if (!d->on_gpu) st->blocks = d->grid.slots;
    d->frames++;
    st->ms_total = (tl_time_seconds() - t0) * 1000.0;
}

void gd_settle_all(GranularDomain* d) {
    d->mirror_valid = false;
    if (d->on_gpu) ggpu_download(d);
    gd_reduce_cpu(d);
    heights_from_particles(d);
    for (int t = 0; t < d->tx * d->ty; t++) d->tile_settle[t] = d->tile_active[t];
    apply_settle(d, NULL);
    memset(d->tile_settle, 1, (size_t)d->tx * d->ty); // every particle goes
    compact_cpu(d);
    memset(d->tile_settle, 0, (size_t)d->tx * d->ty);
    d->grain_count = 0;
    d->cpu_dirty = true;
}

double gd_total_volume(GranularDomain* d) {
    const float* p = gd_particles(d);
    double v = 0.0;
    size_t n = (size_t)d->nx * d->ny;
    double area = (double)d->cell * d->cell;
    for (size_t c = 0; c < n; c++) v += ((double)d->bed[c] - d->zmin) * d->dens[c] * area;
    double ps = (double)d->spacing * d->spacing * d->spacing;
    int cnt = gd_particle_count(d);
    for (int i = 0; i < cnt; i++) v += (double)p[(size_t)i * GKP_FLOATS + 3] * ps;
    for (int k = 0; k < d->sp_count; k++) v += d->sp[(size_t)k * 8 + 3]; // the splashes in flight
    return v;
}

// ---------------------------------------------------------------------------
// Packed states (the cache)
// ---------------------------------------------------------------------------

#define PACK_MAGIC 0x32524754u // "TGR2" (the splashes after the grains, S4)
#define PACKD_MAGIC 0x31445254u // "TRD1"

typedef struct PackHead {
    uint32_t magic;
    int32_t nx, ny, tx, ty, count, grains, splash;
    uint32_t frames, next_seed;
    float zmin;
} PackHead;

void* gd_pack(GranularDomain* d, size_t* bytes) {
    const float* p = gd_particles(d);
    int count = gd_particle_count(d);
    size_t n = (size_t)d->nx * d->ny, t = (size_t)d->tx * d->ty;
    size_t sz = sizeof(PackHead) + n * (sizeof(float) * 4 + 4) + t * (1 + sizeof(uint16_t) + sizeof(float)) +
                (size_t)count * GKP_FLOATS * sizeof(float) + (size_t)d->grain_count * 16 + (size_t)d->sp_count * 32;
    unsigned char* b = malloc(sz);
    if (!b) return NULL;
    PackHead h = { PACK_MAGIC, d->nx, d->ny, d->tx, d->ty, count, d->grain_count, d->sp_count, d->frames, d->next_seed, d->zmin };
    unsigned char* w = b;
#define PUT(src, len) (memcpy(w, (src), (len)), w += (len))
    PUT(&h, sizeof h);
    PUT(d->bed, n * sizeof(float));
    PUT(d->height, n * sizeof(float));
    PUT(d->dens, n * sizeof(float));
    PUT(d->elastic, n * sizeof(float));
    PUT(d->attrs, n * 4);
    PUT(d->tile_active, t);
    PUT(d->tile_calm, t * sizeof(uint16_t));
    PUT(d->tile_speed, t * sizeof(float));
    if (count) PUT(p, (size_t)count * GKP_FLOATS * sizeof(float));
    if (d->grain_count) PUT(d->grains, (size_t)d->grain_count * 16);
    if (d->sp_count) PUT(d->sp, (size_t)d->sp_count * 32);
#undef PUT
    *bytes = sz;
    return b;
}

bool gd_unpack(GranularDomain* d, const void* data, size_t bytes) {
    const unsigned char* r = data;
    PackHead h;
    if (bytes < sizeof h) return false;
    memcpy(&h, r, sizeof h);
    if (h.magic != PACK_MAGIC || h.nx != d->nx || h.ny != d->ny || h.tx != d->tx || h.ty != d->ty) return false;
    size_t n = (size_t)d->nx * d->ny, t = (size_t)d->tx * d->ty;
    size_t need = sizeof h + n * (sizeof(float) * 4 + 4) + t * (1 + sizeof(uint16_t) + sizeof(float)) +
                  (size_t)h.count * GKP_FLOATS * sizeof(float) + (size_t)h.grains * 16 + (size_t)h.splash * 32;
    if (bytes < need || !gd_reserve(d, h.count) || !grains_reserve(d, h.grains) || !splash_reserve(d, h.splash)) return false;
    r += sizeof h;
#define GET(dst, len) (memcpy((dst), r, (len)), r += (len))
    GET(d->bed, n * sizeof(float));
    GET(d->height, n * sizeof(float));
    GET(d->dens, n * sizeof(float));
    GET(d->elastic, n * sizeof(float));
    GET(d->attrs, n * 4);
    GET(d->tile_active, t);
    GET(d->tile_calm, t * sizeof(uint16_t));
    GET(d->tile_speed, t * sizeof(float));
    if (h.count) GET(d->p, (size_t)h.count * GKP_FLOATS * sizeof(float));
    if (h.grains) GET(d->grains, (size_t)h.grains * 16);
    if (h.splash) GET(d->sp, (size_t)h.splash * 32);
    d->sp_count = h.splash;
#undef GET
    d->count = h.count;
    d->grain_count = h.grains;
    d->frames = h.frames;
    d->next_seed = h.next_seed;
    d->zmin = h.zmin;
    d->mirror_valid = false;
    d->on_gpu = false;
    d->cpu_dirty = true;
    memset(d->tile_dirty, 1, t);
    return true;
}

void* gd_pack_display(GranularDomain* d, size_t* bytes) {
    size_t n = (size_t)d->nx * d->ny;
    size_t sz = sizeof(PackHead) + n * (sizeof(float) + 4) + (size_t)d->grain_count * 16;
    unsigned char* b = malloc(sz);
    if (!b) return NULL;
    PackHead h = { PACKD_MAGIC, d->nx, d->ny, d->tx, d->ty, 0, d->grain_count, 0, d->frames, 0, d->zmin };
    unsigned char* w = b;
    memcpy(w, &h, sizeof h);
    w += sizeof h;
    memcpy(w, d->height, n * sizeof(float));
    w += n * sizeof(float);
    memcpy(w, d->attrs, n * 4);
    w += n * 4;
    if (d->grain_count) memcpy(w, d->grains, (size_t)d->grain_count * 16);
    *bytes = sz;
    return b;
}

static uint64_t mix64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

uint64_t gd_hash(GranularDomain* d) {
    const float* p = gd_particles(d);
    int count = gd_particle_count(d);
    uint64_t h = 0x9E3779B97F4A7C15ull;
    size_t n = (size_t)d->nx * d->ny;
    for (size_t c = 0; c < n; c++) {
        uint32_t b;
        memcpy(&b, &d->height[c], 4);
        h = mix64(h ^ b ^ ((uint64_t)c << 32));
    }
    // the particles in any order (the GPU's compaction reorders them): a sum of their own hashes
    uint64_t sum = 0;
    for (int i = 0; i < count; i++) {
        uint64_t e = 0;
        for (int k = 0; k < 8; k++) {
            uint32_t b;
            memcpy(&b, &p[(size_t)i * GKP_FLOATS + k], 4);
            e = mix64(e ^ b ^ ((uint64_t)k << 40));
        }
        sum += e;
    }
    for (int k = 0; k < d->sp_count * 8; k++) { // the splashes in flight (in order: the CPU makes them)
        uint32_t b;
        memcpy(&b, &d->sp[k], 4);
        h = mix64(h ^ b ^ ((uint64_t)k << 20));
    }
    return mix64(h ^ sum ^ (uint64_t)count);
}

void gd_reset(GranularDomain* d) {
    d->mirror_valid = false;
    size_t n = (size_t)d->nx * d->ny, t = (size_t)d->tx * d->ty;
    memcpy(d->bed, d->rest, sizeof(float) * n);
    memcpy(d->height, d->rest, sizeof(float) * n);
    memset(d->elastic, 0, sizeof(float) * n);
    for (size_t c = 0; c < n; c++) {
        d->dens[c] = 1.0f;
        d->attrs[c * 4] = 0;
        d->attrs[c * 4 + 1] = 128;
        d->attrs[c * 4 + 2] = 0;
        d->attrs[c * 4 + 3] = (uint8_t)(clampf(d->gs.wetness, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    memset(d->tile_active, 0, t);
    memset(d->tile_calm, 0, t * sizeof(uint16_t));
    memset(d->tile_speed, 0, t * sizeof(float));
    memset(d->tile_dirty, 1, t);
    d->count = 0;
    d->gpu_count = 0;
    d->on_gpu = false;
    d->grain_count = 0;
    d->frames = 0;
    d->sp_count = 0;
    d->next_seed = 0x2545F491u;
}

bool gd_display_parse(const void* data, size_t bytes, int nx, int ny, const float** heights, const uint8_t** attrs,
                      const float** grains, int* grain_count) {
    PackHead h;
    if (!data || bytes < sizeof h) return false;
    memcpy(&h, data, sizeof h);
    size_t n = (size_t)nx * ny;
    if (h.magic != PACKD_MAGIC || h.nx != nx || h.ny != ny || bytes < sizeof h + n * 8 + (size_t)h.grains * 16) return false;
    const unsigned char* r = (const unsigned char*)data + sizeof h;
    *heights = (const float*)r;
    *attrs = r + n * sizeof(float);
    *grains = (const float*)(r + n * 8);
    *grain_count = h.grains;
    return true;
}

int gd_grains(const GranularDomain* d, const float** grains) {
    *grains = d->grains;
    return d->grain_count;
}

bool gd_collider_force(const GranularDomain* d, int object, vec3 center, vec3* force, vec3* torque) {
    for (int k = 0; k < d->fb_count; k++) {
        if (d->fb_object[k] != object) continue;
        // grid units are the reference grain's mass (density x spacing^3); the sums are impulses over the frame
        double unit = (double)d->model.density * d->spacing * d->spacing * d->spacing / GK_FIX_FB /
                      fmax(d->fb_frame_dt, 1e-6);
        const int64_t* s = d->fb[k];
        vec3 f = v3((float)(s[0] * unit), (float)(s[1] * unit), (float)(s[2] * unit));
        vec3 m = v3((float)(s[3] * unit), (float)(s[4] * unit), (float)(s[5] * unit)); // about the grid origin
        vec3 o = v3(d->world ? d->world[GKW_ORIGIN] : d->origin.x, d->world ? d->world[GKW_ORIGIN + 1] : d->origin.y,
                    d->world ? d->world[GKW_ORIGIN + 2] : d->zmin);
        if (force) *force = f;
        if (torque) *torque = v3_sub(m, v3_cross(v3_sub(center, o), f)); // moved to `center`
        return true;
    }
    if (force) *force = v3_zero();
    if (torque) *torque = v3_zero();
    return false;
}
