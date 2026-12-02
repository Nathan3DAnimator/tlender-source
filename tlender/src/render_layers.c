// Render layers: view layers and the ray-traced passes of a tracked shot (render_layers.h).
#include "render_layers.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collection.h"
#include "i18n.h"
#include "movieclip.h"
#include "platform.h"
#include "retopo.h"
#include "scene.h"
#include "world.h"

// --- Layers ----------------------------------------------------------------------------------------------------------

static void layer_init(ViewLayer* l, const char* name, int mode) {
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    l->use = true;
    l->mode = (uint8_t)mode;
    l->transparent = mode == VL_MODE_OBJECTS || mode == VL_MODE_SHADOW;
}

void view_layers_default(ViewLayers* v) {
    memset(v, 0, sizeof *v);
    layer_init(&v->layers[0], "ViewLayer", VL_MODE_ALL);
    v->count = 1;
    v->ao_samples = 16;
    v->ao_distance = 1.0f;
    v->shadow_samples = 8;
    v->matte_aa = 4;
    v->crypto_levels = 6;
}

ViewLayers* view_layers_ensure(Scene* s) {
    if (!s->view_layers) {
        s->view_layers = malloc(sizeof(ViewLayers));
        if (s->view_layers) view_layers_default(s->view_layers);
    }
    return s->view_layers;
}

int view_layer_add(ViewLayers* v, const char* name, int mode) {
    if (v->count >= TL_VIEW_LAYERS) return -1;
    char unique[64];
    snprintf(unique, sizeof unique, "%s", name);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < v->count; i++) taken |= strcmp(v->layers[i].name, unique) == 0;
        if (!taken) break;
        snprintf(unique, sizeof unique, "%.56s.%03d", name, n);
    }
    layer_init(&v->layers[v->count], unique, mode);
    return v->count++;
}

void view_layer_remove(ViewLayers* v, int index) {
    if (index < 0 || index >= v->count || v->count <= 1) return;
    memmove(&v->layers[index], &v->layers[index + 1], sizeof(ViewLayer) * (size_t)(v->count - index - 1));
    v->count--;
    if (v->active >= v->count) v->active = v->count - 1;
}

uint8_t view_layer_coll_flags(const ViewLayer* l, const char* coll) {
    for (int i = 0; l && coll && i < l->coll_count; i++)
        if (strcmp(l->colls[i].name, coll) == 0) return l->colls[i].flags;
    return 0;
}

void view_layer_set_coll_flags(ViewLayer* l, const char* coll, uint8_t flags) {
    for (int i = 0; i < l->coll_count; i++)
        if (strcmp(l->colls[i].name, coll) == 0) {
            l->colls[i].flags = flags;
            if (!flags) { // drop the entry
                l->colls[i] = l->colls[--l->coll_count];
            }
            return;
        }
    if (!flags || l->coll_count >= TL_VIEW_LAYER_COLLS) return;
    snprintf(l->colls[l->coll_count].name, sizeof l->colls[0].name, "%s", coll);
    l->colls[l->coll_count].flags = flags;
    l->coll_count++;
}

void view_layer_apply(Scene* s, const ViewLayer* l) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        o->rl_excluded = false;
        o->rl_holdout = o->is_holdout;
        if (!l) continue;
        int cs[64];
        int n = scene_object_colls(s, i, cs, 64);
        bool excluded = n > 0, holdout = false;
        for (int k = 0; k < n; k++) {
            // a collection's flag, or one of its parents'
            uint8_t f = 0;
            for (int c = cs[k]; c >= 0; c = s->colls.items[c].parent) f |= view_layer_coll_flags(l, s->colls.items[c].name);
            if (!(f & VLC_EXCLUDE)) excluded = false;
            if (f & VLC_HOLDOUT) holdout = true;
        }
        o->rl_excluded = excluded;
        o->rl_holdout |= holdout;
        if (l->mode == VL_MODE_OBJECTS && o->is_shadow_catcher) o->rl_holdout = true;
    }
}

void view_layers_store_colls(Scene* s) {
    ViewLayers* v = s->view_layers;
    if (!v || v->active < 0 || v->active >= v->count) return;
    ViewLayer* l = &v->layers[v->active];
    for (int c = 1; c < s->colls.count; c++) {
        const Collection* k = &s->colls.items[c];
        uint8_t f = view_layer_coll_flags(l, k->name) & (uint8_t)~(VLC_EXCLUDE | VLC_HIDE);
        if (k->exclude) f |= VLC_EXCLUDE;
        if (k->hide) f |= VLC_HIDE;
        view_layer_set_coll_flags(l, k->name, f);
    }
}

static void load_colls(Scene* s, const ViewLayer* l) {
    for (int c = 1; c < s->colls.count; c++) {
        Collection* k = &s->colls.items[c];
        uint8_t f = view_layer_coll_flags(l, k->name);
        k->exclude = (f & VLC_EXCLUDE) != 0;
        k->hide = (f & VLC_HIDE) != 0;
    }
    s->colls.revision++;
    scene_colls_update(s);
}

void view_layer_set_active(Scene* s, int index) {
    ViewLayers* v = view_layers_ensure(s);
    if (!v || index < 0 || index >= v->count) return;
    view_layers_store_colls(s);
    v->active = index;
    load_colls(s, &v->layers[index]);
}

void view_layer_remove_at(Scene* s, int index) {
    ViewLayers* v = s->view_layers;
    if (!v || index < 0 || index >= v->count || v->count <= 1) return;
    if (index == v->active) view_layer_set_active(s, index + 1 < v->count ? index + 1 : index - 1);
    int active = v->active;
    view_layer_remove(v, index);
    v->active = active > index ? active - 1 : active;
}

void view_layers_tracking_presets(ViewLayers* v) {
    if (v->count == 0) view_layers_default(v);
    bool have_obj = false, have_sh = false;
    for (int i = 0; i < v->count; i++) {
        have_obj |= v->layers[i].mode == VL_MODE_OBJECTS;
        have_sh |= v->layers[i].mode == VL_MODE_SHADOW;
    }
    if (!have_obj) view_layer_add(v, TR("Personagens"), VL_MODE_OBJECTS);
    if (!have_sh) view_layer_add(v, TR("Sombra"), VL_MODE_SHADOW);
}

// --- The scene's triangles --------------------------------------------------------------------------------------------

typedef struct Soup {
    vec3* v;
    int nv, vcap;
    uint32_t (*t)[3];
    int nt, tcap;
    uint8_t* kind; // per triangle: 0 object, 1 catcher, 2 holdout
} Soup;

static bool soup_add(Soup* sp, const Scene* s, const Object* o, uint8_t kind) {
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->tri_count) return true;
    mat4 W = object_matrix(o);
    if (sp->nv + (int)m->rvert_count > sp->vcap) {
        int nc = (sp->nv + (int)m->rvert_count) * 3 / 2 + 1024;
        vec3* nv = realloc(sp->v, sizeof(vec3) * (size_t)nc);
        if (!nv) return false;
        sp->v = nv, sp->vcap = nc;
    }
    if (sp->nt + (int)m->tri_count > sp->tcap) {
        int nc = (sp->nt + (int)m->tri_count) * 3 / 2 + 1024;
        uint32_t(*nt)[3] = realloc(sp->t, sizeof(*sp->t) * (size_t)nc);
        uint8_t* nk = realloc(sp->kind, (size_t)nc);
        if (nt) sp->t = nt;
        if (nk) sp->kind = nk;
        if (!nt || !nk) return false;
        sp->tcap = nc;
    }
    int base = sp->nv;
    for (uint32_t i = 0; i < m->rvert_count; i++)
        sp->v[sp->nv++] = mat4_mul_point(W, v3(m->rverts[i].pos[0], m->rverts[i].pos[1], m->rverts[i].pos[2]));
    for (uint32_t t = 0; t < m->tri_count; t++) {
        for (int k = 0; k < 3; k++) sp->t[sp->nt][k] = (uint32_t)base + m->rindices[t * 3 + k];
        sp->kind[sp->nt] = kind;
        sp->nt++;
    }
    return true;
}

static void soup_free(Soup* sp) {
    free(sp->v), free(sp->t), free(sp->kind);
    memset(sp, 0, sizeof *sp);
}

// --- Lights -----------------------------------------------------------------------------------------------------------

typedef struct PLight {
    int type;
    vec3 pos, dir; // dir: where the light goes (spot, sun: along -Z of the object)
    float power, radius, angle, spot, blend, size;
} PLight;

typedef struct PassJob {
    const Scene* s;
    RenderCamera cam;
    RetopoSurface all, occ; // every rendered triangle; the occluders (not catchers, not holdouts)
    bool has_occ;
    const uint8_t* kind;
    uint32_t which;
    RlPasses* out;
    PLight lights[64];
    int nl;
    float ambient; // the sky's radiance (luminance)
    float ao_dist;
    int ao_n, sh_n, aa;
    float eps;
    volatile int* cancel;
} PassJob;

static vec3 cam_ray(const RenderCamera* c, float x, float y) {
    float sx = (2.0f * x / (float)c->width - 1.0f) * c->half_w + c->off_x;
    float sy = (1.0f - 2.0f * y / (float)c->height) * c->half_h + c->off_y;
    return v3_norm(v3_add(c->fwd, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy))));
}

static vec3 cam_origin(const RenderCamera* c, float x, float y) {
    if (!c->ortho) return c->pos;
    float sx = (2.0f * x / (float)c->width - 1.0f) * c->half_w + c->off_x;
    float sy = (1.0f - 2.0f * y / (float)c->height) * c->half_h + c->off_y;
    return v3_add(c->pos, v3_add(v3_scale(c->right, sx), v3_scale(c->up, sy)));
}

static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static inline float rnd01(uint32_t* s) {
    *s = hash32(*s + 0x9E3779B9u);
    return (float)(*s >> 8) * (1.0f / 16777216.0f);
}

// What a camera ray at (x, y) hits: kind (0 object, 1 catcher, 2 holdout, 255 nothing), point, normal, distance.
static int primary(const PassJob* j, float x, float y, vec3* p, vec3* n, float* t) {
    vec3 d = j->cam.ortho ? j->cam.fwd : cam_ray(&j->cam, x, y);
    vec3 o = cam_origin(&j->cam, x, y);
    vec3 hit, hn;
    uint32_t tri;
    float tt = retopo_surface_ray(&j->all, o, d, &hit, &hn, &tri);
    if (tt < 0) return 255;
    if (v3_dot(hn, d) > 0) hn = v3_scale(hn, -1);
    *p = hit, *n = hn, *t = tt * v3_dot(d, j->cam.fwd);
    return j->kind[tri];
}

static bool occluded(const PassJob* j, vec3 o, vec3 d, float maxt) {
    if (!j->has_occ) return false;
    vec3 hit, hn;
    uint32_t tri;
    float t = retopo_surface_ray(&j->occ, o, d, &hit, &hn, &tri);
    return t >= 0 && t < maxt;
}

static void basis(vec3 n, vec3* u, vec3* v) {
    vec3 a = fabsf(n.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    *u = v3_norm(v3_cross(n, a));
    *v = v3_cross(n, *u);
}

// The light reaching p (normal n) without and with the occluders: returns with / without (1 when nothing lights it).
static float shadow_at(const PassJob* j, vec3 p, vec3 n, uint32_t seed) {
    vec3 o = v3_add(p, v3_scale(n, j->eps));
    double with = 0, without = 0;
    for (int l = 0; l < j->nl; l++) {
        const PLight* L = &j->lights[l];
        for (int k = 0; k < j->sh_n; k++) {
            vec3 dir;
            float e, dist;
            if (L->type == LIGHT_SUN) {
                vec3 u, v;
                vec3 c = v3_scale(L->dir, -1); // towards the sun
                basis(c, &u, &v);
                float r = tanf(0.5f * L->angle) * sqrtf(rnd01(&seed)), a = 2 * (float)M_PI * rnd01(&seed);
                dir = v3_norm(v3_add(c, v3_add(v3_scale(u, r * cosf(a)), v3_scale(v, r * sinf(a)))));
                e = L->power * fmaxf(0.0f, v3_dot(n, dir));
                dist = 1e30f;
            } else {
                vec3 lp = L->pos;
                float rad = L->type == LIGHT_AREA ? 0.5f * L->size : L->radius;
                if (rad > 0) { // a point of the light's disk / sphere
                    float a = 2 * (float)M_PI * rnd01(&seed), b = acosf(1 - 2 * rnd01(&seed));
                    lp = v3_add(lp, v3_scale(v3(sinf(b) * cosf(a), sinf(b) * sinf(a), cosf(b)), rad * cbrtf(rnd01(&seed))));
                }
                vec3 to = v3_sub(lp, p);
                dist = v3_len(to);
                if (dist < 1e-6f) continue;
                dir = v3_scale(to, 1.0f / dist);
                float I = L->power / (4.0f * (float)M_PI);
                if (L->type == LIGHT_SPOT) {
                    float cosang = v3_dot(v3_scale(dir, -1), L->dir), lim = cosf(0.5f * L->spot);
                    if (cosang < lim) continue;
                    float t = (cosang - lim) / fmaxf(1e-6f, L->blend * (1 - lim));
                    I *= t > 1 ? 1 : t * t * (3 - 2 * t);
                }
                if (L->type == LIGHT_AREA) I = L->power / (float)M_PI * fmaxf(0.0f, v3_dot(v3_scale(dir, -1), L->dir));
                e = I * fmaxf(0.0f, v3_dot(n, dir)) / (dist * dist);
            }
            if (e <= 0) continue;
            without += e;
            if (!occluded(j, o, dir, dist)) with += e;
        }
    }
    // the sky: cosine weighted, the occluders block it
    if (j->ambient > 0 && j->ao_n > 0) {
        vec3 u, v;
        basis(n, &u, &v);
        int open = 0;
        for (int k = 0; k < j->ao_n; k++) {
            float r = sqrtf(rnd01(&seed)), a = 2 * (float)M_PI * rnd01(&seed);
            vec3 d = v3_add(v3_scale(n, sqrtf(fmaxf(0.0f, 1 - r * r))), v3_add(v3_scale(u, r * cosf(a)), v3_scale(v, r * sinf(a))));
            open += !occluded(j, o, d, 1e30f);
        }
        float e = (float)M_PI * j->ambient * (float)j->sh_n; // scaled like the lamps' sample sums
        without += e;
        with += e * (float)open / (float)j->ao_n;
    }
    if (without <= 0) return 1.0f;
    return (float)(with / without);
}

static float ao_at(const PassJob* j, vec3 p, vec3 n, uint32_t seed) {
    vec3 o = v3_add(p, v3_scale(n, j->eps));
    vec3 u, v;
    basis(n, &u, &v);
    int open = 0;
    for (int k = 0; k < j->ao_n; k++) {
        float r = sqrtf(rnd01(&seed)), a = 2 * (float)M_PI * rnd01(&seed);
        vec3 d = v3_add(v3_scale(n, sqrtf(fmaxf(0.0f, 1 - r * r))), v3_add(v3_scale(u, r * cosf(a)), v3_scale(v, r * sinf(a))));
        vec3 hit, hn;
        uint32_t tri;
        float t = retopo_surface_ray(&j->all, o, d, &hit, &hn, &tri);
        open += !(t >= 0 && t < j->ao_dist);
    }
    return j->ao_n ? (float)open / (float)j->ao_n : 1.0f;
}

static void pass_row(void* arg, int y) {
    PassJob* j = arg;
    if (track_cancelled(j->cancel)) return;
    RlPasses* P = j->out;
    int w = P->w;
    // centers first (their kinds tell where the edges are)
    uint8_t* k0 = malloc((size_t)w * 3);
    if (!k0) return;
    for (int r = 0; r < 3; r++) {
        int yy = y + r - 1;
        for (int x = 0; x < w; x++) {
            vec3 p, n;
            float t;
            k0[r * w + x] = yy < 0 || yy >= P->h ? 254 : (uint8_t)primary(j, x + 0.5f, yy + 0.5f, &p, &n, &t);
        }
    }
    for (int x = 0; x < w; x++) {
        size_t px = (size_t)y * w + x;
        vec3 p, n;
        float t = 0;
        int kind = primary(j, x + 0.5f, y + 0.5f, &p, &n, &t);
        if (P->depth) P->depth[px] = kind == 255 ? 1e10f : t;
        bool edge = false;
        for (int dy = 0; dy < 3 && !edge; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx;
                if (xx < 0 || xx >= w) continue;
                uint8_t q = k0[dy * w + xx];
                if (q != 254 && q != (uint8_t)kind) {
                    edge = true;
                    break;
                }
            }
        float obj = 0, cat = 0;
        if (!edge) {
            obj = kind == 0 ? 1.0f : 0.0f;
            cat = kind == 1 ? 1.0f : 0.0f;
        } else {
            int a = j->aa > 1 ? j->aa : 2, no = 0, nc = 0;
            for (int sy = 0; sy < a; sy++)
                for (int sx = 0; sx < a; sx++) {
                    vec3 sp, sn;
                    float st;
                    int kk = primary(j, x + (sx + 0.5f) / a, y + (sy + 0.5f) / a, &sp, &sn, &st);
                    no += kk == 0, nc += kk == 1;
                }
            obj = (float)no / (float)(a * a);
            cat = (float)nc / (float)(a * a);
        }
        if (P->object_matte) P->object_matte[px] = obj;
        if (P->catcher_matte) P->catcher_matte[px] = cat;
        uint32_t seed = hash32((uint32_t)px * 2654435761u + 17u);
        if (P->shadow) P->shadow[px] = kind == 1 ? shadow_at(j, p, n, seed) : 1.0f;
        if (P->ao) P->ao[px] = kind == 255 ? 1.0f : ao_at(j, p, n, seed ^ 0xA5A5u);
    }
    free(k0);
}

void rl_passes_free(RlPasses* p) {
    free(p->object_matte), free(p->catcher_matte), free(p->shadow), free(p->ao), free(p->depth);
    memset(p, 0, sizeof *p);
}

bool render_layers_passes_cam(const Scene* s, const RenderCamera* cam, uint32_t which, const ViewLayers* set,
                              volatile int* cancel, RlPasses* out) {
    memset(out, 0, sizeof *out);
    int w = cam->width, h = cam->height;
    if (w <= 0 || h <= 0) return false;
    out->w = w, out->h = h;
    size_t np = (size_t)w * h;
    bool ok = true;
    if (which & RLP_OBJECT_MATTE) ok &= (out->object_matte = calloc(np, sizeof(float))) != NULL;
    if (which & RLP_CATCHER_MATTE) ok &= (out->catcher_matte = calloc(np, sizeof(float))) != NULL;
    if (which & RLP_SHADOW) ok &= (out->shadow = malloc(sizeof(float) * np)) != NULL;
    if (which & RLP_AO) ok &= (out->ao = malloc(sizeof(float) * np)) != NULL;
    if (which & RLP_DEPTH) ok &= (out->depth = malloc(sizeof(float) * np)) != NULL;
    if (!ok) {
        rl_passes_free(out);
        return false;
    }
    for (size_t p = 0; out->shadow && p < np; p++) out->shadow[p] = 1;
    for (size_t p = 0; out->ao && p < np; p++) out->ao[p] = 1;
    for (size_t p = 0; out->depth && p < np; p++) out->depth[p] = 1e10f;
    Soup all, occ;
    memset(&all, 0, sizeof all);
    memset(&occ, 0, sizeof occ);
    PassJob* j = calloc(1, sizeof *j);
    if (!j) {
        rl_passes_free(out);
        return false;
    }
    j->s = s;
    j->cam = *cam;
    j->which = which;
    j->out = out;
    j->cancel = cancel;
    ViewLayers defaults;
    if (!set) {
        view_layers_default(&defaults);
        set = &defaults;
    }
    j->ao_n = set->ao_samples > 0 ? set->ao_samples : 16;
    j->sh_n = set->shadow_samples > 0 ? set->shadow_samples : 8;
    j->ao_dist = set->ao_distance > 0 ? set->ao_distance : 1.0f;
    j->aa = set->matte_aa > 0 ? set->matte_aa : 4;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!object_renders(o)) continue;
        if (o->type == OBJ_LIGHT && j->nl < 64) {
            PLight* L = &j->lights[j->nl++];
            mat4 W = object_matrix(o);
            L->type = o->light_type;
            L->pos = v3(W.m[12], W.m[13], W.m[14]);
            L->dir = v3_norm(v3(-W.m[8], -W.m[9], -W.m[10]));
            L->power = o->light_power_w;
            L->radius = o->light_radius;
            L->angle = o->light_angle;
            L->spot = o->light_spot_size;
            L->blend = o->light_spot_blend;
            L->size = o->light_size;
            continue;
        }
        if (!object_has_mesh(o)) continue;
        uint8_t kind = o->rl_holdout ? 2 : o->is_shadow_catcher ? 1 : 0;
        soup_add(&all, s, o, kind);
        if (kind == 0) soup_add(&occ, s, o, 0);
    }
    for (int i = 0; i < all.nv; i++) lo = v3_min(lo, all.v[i]), hi = v3_max(hi, all.v[i]);
    j->eps = all.nv ? 2e-5f * v3_len(v3_sub(hi, lo)) + 1e-5f : 1e-4f;
    // the sky's brightness: a constant world, or the shot's estimated ambient
    float rgb[3];
    if (world_constant_radiance(&s->world, &s->render, rgb)) j->ambient = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
    else {
        j->ambient = 0.3f;
        const TrackingData* td = s->tracking;
        for (int c = 0; td && c < td->clip_count; c++)
            if (td->clips[c].look.valid) {
                const float* a = td->clips[c].look.ambient;
                j->ambient = 0.2126f * a[0] + 0.7152f * a[1] + 0.0722f * a[2];
            }
    }
    bool built = all.nt > 0 && retopo_surface_build_raw(&j->all, all.v, (uint32_t)all.nv, (const uint32_t(*)[3])all.t, (uint32_t)all.nt);
    if (built) {
        j->kind = all.kind;
        j->has_occ = occ.nt > 0 && retopo_surface_build_raw(&j->occ, occ.v, (uint32_t)occ.nv, (const uint32_t(*)[3])occ.t, (uint32_t)occ.nt);
        tl_parallel_for(h, pass_row, j);
    }
    retopo_surface_free(&j->all);
    retopo_surface_free(&j->occ);
    soup_free(&all);
    soup_free(&occ);
    free(j);
    if (track_cancelled(cancel)) {
        rl_passes_free(out);
        return false;
    }
    return true;
}

bool render_layers_passes(const Scene* s, int w, int h, uint32_t which, const ViewLayers* set, volatile int* cancel,
                          RlPasses* out) {
    int cam = render_find_camera(s);
    if (cam < 0) return false;
    RenderCamera rc;
    memset(&rc, 0, sizeof rc);
    render_camera_from_scene(s, cam, w, h, &rc);
    return render_layers_passes_cam(s, &rc, which, set, cancel, out);
}
