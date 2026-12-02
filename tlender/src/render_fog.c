// Volumetric fog and the lamps' volumetric records in the render scene (render_fog.h).
#include "render_fog.h"
#include "shgroup.h"

#include <math.h>
#include <string.h>

#include "kernel/kernel_types.h"
#include "render.h"
#include "scene.h"
#include "world.h"

static void put_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int get_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

bool render_fog_active(const Scene* s) {
    const FogSettings* g = &s->render.fog;
    return g->enabled && g->density > 0.0f && g->distance > g->start;
}

bool render_lvol_record(const Object* o, float* rec) {
    const LightVolumetric* v = &o->lx.vol;
    rec[KLV_SCATTER] = v->scatter > 0.0f ? v->scatter : 0.0f;
    rec[KLV_DENSITY] = v->enabled && v->density > 0.0f ? v->density : 0.0f;
    rec[KLV_RANGE] = v->range > 1e-3f ? v->range : 1e-3f;
    rec[KLV_ANISO] = v->anisotropy < -0.99f ? -0.99f : v->anisotropy > 0.99f ? 0.99f : v->anisotropy;
    rec[KLV_NOISE] = v->noise < 0.0f ? 0.0f : v->noise > 1.0f ? 1.0f : v->noise;
    rec[KLV_NOISE_SCALE] = v->noise_scale > 1e-3f ? v->noise_scale : 1e-3f;
    put_int(rec, KLV_SHADOWS, v->shadows ? 1 : 0);
    rec[KLV_SOFT] = v->soft < 0.0f ? 0.0f : v->soft > 1.0f ? 1.0f : v->soft;
    return rec[KLV_SCATTER] != 1.0f || rec[KLV_DENSITY] > 0.0f;
}

void render_fog_record(const Scene* s, vec3 center, float seconds, float* rec) {
    render_fog_record_settings(&s->render.fog, center, seconds, rec);
}

void render_fog_record_settings(const FogSettings* g, vec3 center, float seconds, float* rec) {
    memset(rec, 0, sizeof(float) * KFOG_SIZE);
    rec[KFOG_DENSITY] = g->density > 0.0f ? g->density : 0.0f;
    rec[KFOG_HEIGHT] = g->height;
    rec[KFOG_FALLOFF] = g->falloff > 0.0f ? g->falloff : 0.0f;
    for (int k = 0; k < 3; k++) {
        rec[KFOG_ALBEDO + k] = g->color[k] < 0.0f ? 0.0f : g->color[k] > 1.0f ? 1.0f : g->color[k];
        rec[KFOG_EMISSION + k] = g->emission[k] > 0.0f ? g->emission[k] : 0.0f;
        rec[KFOG_WIND + k] = g->wind[k];
    }
    rec[KFOG_ANISO] = g->anisotropy < -0.99f ? -0.99f : g->anisotropy > 0.99f ? 0.99f : g->anisotropy;
    rec[KFOG_START] = g->start > 0.0f ? g->start : 0.0f;
    rec[KFOG_DISTANCE] = g->distance > 0.0f ? g->distance : 0.0f;
    rec[KFOG_NOISE] = g->noise < 0.0f ? 0.0f : g->noise > 1.0f ? 1.0f : g->noise;
    rec[KFOG_NOISE_SCALE] = g->noise_scale > 1e-3f ? g->noise_scale : 1e-3f;
    rec[KFOG_TIME] = seconds;
    rec[KFOG_CENTER] = center.x;
    rec[KFOG_CENTER + 1] = center.y;
    rec[KFOG_CENTER + 2] = center.z;
}

static bool any_lvol(const Scene* s, const RenderLights* rl) {
    float rec[KLV_SIZE];
    for (int i = 0; i < s->object_count; i++)
        if (render_light_included(s, rl, i) && render_lvol_record(&s->objects[i], rec)) return true;
    return false;
}

int render_fog_floats(const Scene* s, const RenderLights* rl) {
    return (render_fog_active(s) ? KFOG_SIZE : 0) + (any_lvol(s, rl) ? KLV_SIZE * (rl->nlamps > 0 ? rl->nlamps : 0) : 0);
}

void render_fog_write(const Scene* s, const RenderLights* rl, vec3 center, float* f, uint32_t off, float* kd) {
    int flags = get_int(kd, KD_FLAGS);
    put_int(kd, KD_FOG_OFFSET, -1);
    put_int(kd, KD_LVOL_OFFSET, -1);
    uint32_t at = off;
    if (render_fog_active(s)) {
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        render_fog_record(s, center, (float)s->frame_current / fps, f + at);
        put_int(kd, KD_FOG_OFFSET, (int)at);
        at += KFOG_SIZE;
        flags |= KD_FLAG_FOG;
        // Render X's irradiance cache doesn't handle media (as with volumes)
        put_int(kd, KD_X_FLAGS, get_int(kd, KD_X_FLAGS) & ~KD_X_CACHE);
    }
    if (any_lvol(s, rl) && rl->nlamps > 0) {
        int li = 0;
        for (int i = 0; i < s->object_count && li < rl->nlamps; i++) {
            if (!render_light_included(s, rl, i)) continue;
            render_lvol_record(&s->objects[i], f + at + li * KLV_SIZE);
            li++;
        }
        put_int(kd, KD_LVOL_OFFSET, (int)at);
        flags |= KD_FLAG_LVOL;
    }
    put_int(kd, KD_FLAGS, flags);
}

// --- The World's volume as the fog (the Real-Time engine) ------------------------------------------------------------

static uint64_t tree_key(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
#define FNV(p, n)                                                                                                       \
    for (size_t i_ = 0; i_ < (size_t)(n); i_++) h = (h ^ ((const uint8_t*)(p))[i_]) * 1099511628211ull
    FNV(&t->node_count, sizeof t->node_count);
    FNV(&t->link_count, sizeof t->link_count);
    for (int n = 0; n < t->node_count; n++) { // values and properties, not positions
        const Node* nd = &t->nodes[n];
        FNV(&nd->type, sizeof nd->type);
        FNV(nd->prop, sizeof nd->prop);
        FNV(nd->in, sizeof nd->in);
        FNV(nd->value, sizeof nd->value);
    }
    FNV(t->links, sizeof(NodeLink) * (size_t)t->link_count);
    uint64_t groups = shgroup_tree_key(t); // the node groups it uses
    if (groups) FNV(&groups, sizeof groups);
#undef FNV
    return h;
}

// The medium of the World's Volume where it is the same everywhere: a few far apart points evaluated by the kernel
// (a texture or a gradient makes them differ: no fog then, the path tracers still render it).
static bool world_fog_eval(const NodeTree* t, FogSettings* out) {
    int wo = nodetree_world_output(t);
    if (wo < 0 || nodetree_input_link(t, wo, 1) < 0) return false;
    RenderShaderEval* e = render_shader_eval_new(t, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    if (!e) return false;
    bool ok = render_shader_eval_has_volume(e);
    static const float pts[4][3] = { { 0, 0, 0 }, { 137.0f, -51.0f, 9.0f }, { -73.0f, 211.0f, 83.0f }, { 5.3f, 2.9f, -40.0f } };
    float c[4][10];
    for (int i = 0; ok && i < 4; i++) {
        render_shader_eval_volume_coeffs(e, v3(pts[i][0], pts[i][1], pts[i][2]), c[i]);
        for (int k = 0; k < 10 && i > 0; k++)
            if (fabsf(c[i][k] - c[0][k]) > 1e-4f * fmaxf(fabsf(c[0][k]), 1.0f)) ok = false;
    }
    render_shader_eval_free(e);
    if (!ok) return false;
    const float* v = c[0];
    // the fog's model: one extinction (the channels' mean) and an albedo; the emission per unit of extinction
    float sigma = (v[0] + v[1] + v[2]) / 3.0f;
    float emax = fmaxf(v[6], fmaxf(v[7], v[8]));
    if (!(sigma > 1e-7f) && !(emax > 0.0f)) return false;
    fog_settings_defaults(out);
    out->enabled = true;
    out->density = fmaxf(sigma, 1e-7f);
    out->height = 0.0f;
    out->falloff = 0.0f;   // the same at every height
    out->start = 0.0f;
    out->distance = 1e6f;  // all the way: the sky is seen through it, as in the path tracers
    out->noise = 0.0f;
    for (int k = 0; k < 3; k++) {
        out->color[k] = fminf(v[3 + k] / out->density, 1.0f);
        out->emission[k] = v[6 + k] / out->density;
    }
    out->anisotropy = v[9];
    return true;
}

bool render_world_fog(const Scene* s, FogSettings* out) {
    static uint64_t key;
    static bool valid, ok;
    static FogSettings fog;
    const NodeTree* t = s ? s->world.tree : NULL;
    if (!t) return false;
    uint64_t k = tree_key(t);
    if (!valid || k != key) {
        ok = world_fog_eval(t, &fog);
        key = k;
        valid = true;
    }
    if (ok && out) *out = fog;
    return ok;
}

bool rt_fog_settings(const Scene* s, FogSettings* out) {
    if (render_fog_active(s)) {
        *out = s->render.fog;
        return true;
    }
    return render_world_fog(s, out);
}
