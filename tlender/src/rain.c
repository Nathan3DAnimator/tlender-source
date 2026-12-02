// Rain (rain.h): the settings, the maps of what the rain reaches (height map along the rain, puddles, flow, drips),
// the wetness mask, the kernel's data block, the compiler's context, the presets.
#include "rain.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "kernel/kernel_rain_types.h"
#include "kernel/kernel_types.h"
#include "mesh.h"
#include "nodes.h"
#include "render.h"
#include "platform.h"
#include "scene.h"
#include "rain_obj.h"
#include "sky.h"
#include "kernel/particle_kernel.h"

#define RAIN_PI 3.14159265358979323846f

void rain_settings_default(RainSettings* r) {
    memset(r, 0, sizeof *r);
    r->intensity = 20.0f;
    r->drop_size = 2.0f;
    r->wind_dir = 0.0f;
    r->wind_speed = 1.5f;
    r->radius = 25.0f;
    r->brightness = 1.0f;
    r->streak_length = 1.0f;
    r->area = 0.0f;
    r->resolution = 1024;
    r->start_frame = 1.0f;
    r->wet_time = 4.0f;
    r->puddle_time = 12.0f;
    r->wetness = 1.0f;
    r->puddles = 0.7f;
    r->puddle_depth = 0.02f;
    r->puddle_scale = 2.5f;
    r->splashes = 1.0f;
    r->drips = 1.0f;
    r->streaks = 1.0f;
    r->ripples = 1.0f;
    r->mist = 0.3f;
    r->wet_all = true;
    r->dry_time = 20.0f;
    r->drops = 0.7f;
    r->drop_scale = 0.008f;
    r->kind = RAIN_KIND_RAIN;
    r->use_fields = false;
    r->field_weight = 1.0f;
    r->flake_size = 6.0f;
    r->sway = 0.6f;
    r->snow_cover = 1.0f;
    r->cover_time = 180.0f;
    r->cover_angle = 55.0f * RAIN_PI / 180.0f;
    r->cover_height = -10000.0f;
    r->snow_all = true;
    r->splash_scale = 1.0f;
    r->own_wet = true;
    r->drop_physics = 1.0f;
}

// The wave 0.11 settings by name (the .tlend's "rain3" line): unknown names are skipped, missing ones keep their value.
#define RAIN3_FIELDS(X)                                                                                                \
    X("kind", kind, 1) X("fields", use_fields, 2) X("field_weight", field_weight, 0) X("flake", flake_size, 0)         \
    X("sway", sway, 0) X("cover", snow_cover, 0) X("cover_time", cover_time, 0) X("cover_angle", cover_angle, 0)       \
    X("cover_height", cover_height, 0) X("snow_all", snow_all, 2) X("splash", splash_scale, 0) X("own_wet", own_wet, 2) \
    X("drop_physics", drop_physics, 0)

int rain_settings_params(const RainSettings* r, char* out, int cap) {
    int n = 0;
    out[0] = 0;
#define PUT(name, f, kind)                                                                                             \
    if (n < cap) n += snprintf(out + n, (size_t)(cap - n), "%s%s=%.9g", n ? " " : "", name,                            \
                               kind == 1 ? (double)(int)(intptr_t)r->f : kind == 2 ? (double)(r->f ? 1 : 0) : (double)r->f);
    RAIN3_FIELDS(PUT)
#undef PUT
    return n;
}

void rain_settings_set_params(RainSettings* r, const char* s) {
    while (s && *s) {
        while (*s == ' ') s++;
        const char* eq = strchr(s, '=');
        if (!eq) break;
        char name[32];
        int len = (int)(eq - s);
        snprintf(name, sizeof name, "%.*s", len < 31 ? len : 31, s);
        double v = atof(eq + 1);
#define GET(nm, f, kind)                                                                                               \
    if (strcmp(name, nm) == 0) {                                                                                       \
        if (kind == 1) *(int*)&r->f = (int)v;                                                                          \
        else if (kind == 2) *(bool*)&r->f = v != 0.0;                                                                  \
        else *(float*)&r->f = (float)v;                                                                                \
    }
        RAIN3_FIELDS(GET)
#undef GET
        s = strchr(eq, ' ');
    }
}

void object_rain_default(ObjectRain* o) {
    o->mode = OBJ_RAIN_AUTO;
    o->dry_time = 0.0f;
    o->porosity = 0.3f;
}

float rain_fall_speed(float drop_mm) {
    float d = fmaxf(drop_mm, 0.1f);
    return fmaxf(9.65f - 10.3f * expf(-0.6f * d), 0.5f);
}

// A snow flake's fall speed (m/s): ~0.5 to 1.5 m/s, a little faster for the bigger (wetter, denser) aggregates
// (Locatelli & Hobbs 1974: v = 0.8 D^0.16 for aggregates of unrimed dendrites, D in mm).
static float snow_fall_speed(float flake_mm) { return 0.8f * powf(fmaxf(flake_mm, 0.5f), 0.16f); }

float rain_particle_speed(const RainSettings* r) {
    return r->kind == RAIN_KIND_SNOW ? snow_fall_speed(r->flake_size) : rain_fall_speed(r->drop_size);
}

vec3 rain_direction(const RainSettings* r) {
    float v = rain_particle_speed(r);
    vec3 d = v3(cosf(r->wind_dir) * r->wind_speed, sinf(r->wind_dir) * r->wind_speed, -v);
    return v3_scale(d, 1.0f / v3_len(d));
}

vec3 rain_scene_wind(const Scene* s) {
    const RainSettings* r = &s->rain;
    // the storm's wind (the World session's storm_weather: gusts, shear) goes here when the scene has one
    return v3(cosf(r->wind_dir) * r->wind_speed, sinf(r->wind_dir) * r->wind_speed, 0.0f);
}

vec3 rain_drop_direction(const Scene* s) {
    vec3 w = rain_scene_wind(s);
    vec3 d = v3(w.x, w.y, -rain_particle_speed(&s->rain));
    return v3_scale(d, 1.0f / v3_len(d));
}

float rain_elapsed(const Scene* s) {
    if (!s || !s->rain.enabled) return 0.0f;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    return fmaxf(((float)s->frame_current - s->rain.start_frame) / fps, 0.0f);
}
static float ramp(float t, float T) { return T <= 0.0f ? 1.0f : fminf(fmaxf(t / T, 0.0f), 1.0f); }
float rain_wet_max(const Scene* s) {
    if (!s || !s->rain.enabled) return 0.0f;
    return fminf(fmaxf(s->rain.wetness, 0.0f), 1.0f) * fminf(1.0f, 0.4f + s->rain.intensity / 20.0f);
}
float rain_wet_level(const Scene* s) {
    if (!s || !s->rain.enabled || (float)s->frame_current < s->rain.start_frame) return 0.0f;
    return rain_wet_max(s) * ramp(rain_elapsed(s), s->rain.wet_time);
}
float rain_puddle_level(const Scene* s) {
    if (!s || !s->rain.enabled || (float)s->frame_current < s->rain.start_frame) return 0.0f;
    return fminf(fmaxf(s->rain.puddles, 0.0f), 1.0f) * ramp(rain_elapsed(s), s->rain.puddle_time);
}

// --- The maps ------------------------------------------------------------------------------------------------------
// The map is made in full once (or when the settings or the area change) and then kept up to date in place: each
// object's triangles are kept sheared along the rain (made again only when it moves or deforms), and a change redoes
// the heights of the cells it covered before and after, the puddles in a window around them (filled again with the
// window's border at the water levels of before), the flow through the window (the difference carried downstream),
// the drips, the exposure and the wetness mask there. A change over a big part of the map is a full build again: on a
// worker thread for the viewports (the map of before is used until it is swapped in), right away for the renders.
typedef struct Tri { float x[3], y[3], z[3]; } Tri;

// What an object gives the map: its triangles in the rain's sheared frame, with what they were made from.
typedef struct RainObj {
    bool used;
    const Mesh* mesh;
    uint32_t mesh_rev, deform, nidx;
    float mat[16];
    Tri* tris;
    int n;
    float b[4];      // bounds in the sheared frame: x0, y0, x1, y1
    float zlo, zhi;
    int* bin_start;  // its triangles by tile of the map (CSR; made when an update in place first needs them)
    int* bin_tris;
    int bin_frame;   // the map's frame they were made for (RainRt.frame_id)
    // Moving (wave 0.11): deformed by an armature (or "own wetness" on the object). Kept out of the static map (its
    // heights, puddles, flow, drips and wetness mask) and rasterized every call into the dynamic layer (RainMap.dyn): a
    // character under the rain is where it is in the same frame, with no update in place or rebuild. moved: it changed
    // while the timeline played (a car, a roof): it stays in the static map (updated in place, the wetness mask under
    // it) and gets its own wetness (rain_obj.c).
    bool dyn, moved;
} RainObj;

// What the updates in place need of the last build.
typedef struct RainAux {
    float* F;        // the filled surface (heights + relief): the puddles' water level
    float* acc;      // flow accumulation (cells upstream, the cell included)
    int* down;       // D8 receiver (-1: none)
    float* dacc;     // zeros: the differences of an update in place carried downstream (rain_map: update_rect)
    float acc_max;   // the full build's largest accumulation (the flow's scale)
    RainDrip* cand;  // drip candidates, before the trim of the weak ones
    int* cand_cell;
    int ncand;
} RainAux;

// A full build on the worker thread: its own copy of the triangles, the map it makes.
typedef struct RainJob {
    RainSettings r;
    Tri* tris;
    int nt;
    float bounds[6]; // x0, y0, x1, y1, zlo, zhi (sheared frame)
    RainMap map;
    RainAux aux;
    bool ok;
    bool in_time;    // the timeline was playing when it started (the wetness mask follows the time)
    float T;         // rain seconds then
    uint64_t skey;
    volatile int32_t done;
    TlThread* th;
} RainJob;

#define RAIN_SCENES 4
#define RAIN_HIST 64
#define FLOOD_MARGIN 24   // cells around a change whose puddles are filled again
#define BIG_CHANGE 0.3f   // a change over this part of the map: a full build

typedef struct RainRt {
    const Scene* scene;
    RainMap map;
    RainAux aux;
    bool made;
    bool dirty;           // rain_map_invalidate
    uint64_t skey;        // the settings the map was made with
    RainObj* obj;         // per object index
    int obj_cap;
    int frame_id;         // bumped when a full build changes the map's cells (the objects' bins)
    float shx, shy;       // the shear the objects' triangles were made with
    int last_frame;       // the frame of the last call: the mask follows the time while it advances
    bool history;         // some cell changed in time (wet_since > 0)
    struct { int rev, prev, y0, y1; } hist[RAIN_HIST]; // rows changed by each revision from prev (y0 < 0: everything)
    int nhist;
    bool dyn_force;       // a new map: the moving objects' layer made again
    RainJob* job;
    bool pending;         // objects changed while the job ran: their cells are updated once it is swapped in
    float pend[4];
    uint64_t used;        // when a call last asked for this scene's map (the least used slot is reused)
} RainRt;
static RainRt g_rt[RAIN_SCENES];
static uint64_t g_rt_clock;
static int g_revision; // the maps' revisions come from here: a scene freed and made again at the same address never
                       // shows a revision its viewports already have

static void rt_reset(RainRt* rt);

// The scene's slot. A new scene with the slots full takes the least used one, emptied (sharing another scene's map
// and objects gave it that scene's cells: dry glass, a real-time block of another size).
static RainRt* rt_of(const Scene* s, bool make) {
    for (int i = 0; i < RAIN_SCENES; i++)
        if (g_rt[i].scene == s) {
            g_rt[i].used = ++g_rt_clock;
            return &g_rt[i];
        }
    if (!make) return NULL;
    RainRt* rt = NULL;
    for (int i = 0; i < RAIN_SCENES && !rt; i++)
        if (!g_rt[i].scene) rt = &g_rt[i];
    if (!rt) {
        rt = &g_rt[0];
        for (int i = 1; i < RAIN_SCENES; i++)
            if (g_rt[i].used < rt->used) rt = &g_rt[i];
    }
    rt_reset(rt);
    rt->scene = s;
    rt->last_frame = s->frame_current;
    rt->used = ++g_rt_clock;
    return rt;
}

static void map_free(RainMap* m) {
    free(m->height), free(m->puddle), free(m->flow), free(m->exposure), free(m->drips);
    free(m->wet_since), free(m->wet0), free(m->covered), free(m->dyn);
    int rev = m->revision;
    memset(m, 0, sizeof *m);
    m->revision = rev;
}

static void aux_free(RainAux* a) {
    free(a->F), free(a->acc), free(a->down), free(a->dacc), free(a->cand), free(a->cand_cell);
    memset(a, 0, sizeof *a);
}

static void job_free(RainJob* j) {
    if (!j) return;
    if (j->th) tl_thread_join(j->th);
    free(j->tris);
    map_free(&j->map);
    aux_free(&j->aux);
    free(j);
}

static void obj_bins_free(RainObj* c) {
    free(c->bin_start), free(c->bin_tris);
    c->bin_start = c->bin_tris = NULL;
}

static void objs_free(RainRt* rt) {
    for (int i = 0; i < rt->obj_cap; i++) free(rt->obj[i].tris), obj_bins_free(&rt->obj[i]);
    free(rt->obj);
    rt->obj = NULL;
    rt->obj_cap = 0;
}

// A slot emptied (its worker build waited for).
static void rt_reset(RainRt* rt) {
    job_free(rt->job);
    map_free(&rt->map);
    aux_free(&rt->aux);
    objs_free(rt);
    memset(rt, 0, sizeof *rt);
}

void rain_map_free_all(void) {
    for (int i = 0; i < RAIN_SCENES; i++) rt_reset(&g_rt[i]);
}

void rain_scene_freed(const Scene* s) {
    RainRt* rt = rt_of(s, false);
    if (rt) rt_reset(rt);
}

void rain_map_invalidate(Scene* s) {
    RainRt* rt = rt_of(s, false);
    if (rt) rt->dirty = true;
}

static uint64_t fnv(uint64_t h, const void* d, size_t n) {
    const uint8_t* b = d;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static bool rain_object(const Object* o) { return object_has_mesh(o) && object_renders(o); }

static uint64_t settings_key(const RainSettings* r) {
    float k[8] = { r->area, (float)r->resolution, r->wind_dir, r->wind_speed, r->drop_size, r->puddle_depth, r->puddle_scale, (float)r->seed };
    return fnv(1469598103934665603ull, k, sizeof k);
}

static void box_add(float b[4], const float o[4]) {
    b[0] = fminf(b[0], o[0]), b[1] = fminf(b[1], o[1]), b[2] = fmaxf(b[2], o[2]), b[3] = fmaxf(b[3], o[3]);
}

// The objects' triangles brought up to date: the bounds (sheared frame) of what changed, before and after, go into
// box; true when something did.
static bool objs_sync(RainRt* rt, Scene* s, float shx, float shy, float box[4], float dbox[4], bool in_time, bool* dchanged) {
    box[0] = box[1] = FLT_MAX, box[2] = box[3] = -FLT_MAX;
    dbox[0] = dbox[1] = FLT_MAX, dbox[2] = dbox[3] = -FLT_MAX;
    *dchanged = false;
    bool changed = false;
    if (shx != rt->shx || shy != rt->shy) { // another slant: every object again (the settings changed: a full build)
        for (int i = 0; i < rt->obj_cap; i++) rt->obj[i].used = false, rt->obj[i].mesh = NULL;
        rt->shx = shx, rt->shy = shy;
        changed = true;
    }
    if (rt->obj_cap < s->object_count) {
        int cap = s->object_count + 16;
        RainObj* o = realloc(rt->obj, sizeof *o * (size_t)cap);
        if (!o) return true;
        memset(o + rt->obj_cap, 0, sizeof *o * (size_t)(cap - rt->obj_cap));
        rt->obj = o;
        rt->obj_cap = cap;
    }
    for (int i = 0; i < rt->obj_cap; i++) {
        RainObj* c = &rt->obj[i];
        const Object* o = i < s->object_count ? &s->objects[i] : NULL;
        const Mesh* me = o && rain_object(o) ? object_eval_mesh(s, o) : NULL;
        if (me && !me->rverts) me = NULL;
        if (!me) {
            if (c->used) { // gone, hidden or no longer a mesh: its cells again
                box_add(c->dyn ? dbox : box, c->b);
                if (c->dyn) *dchanged = true;
                else changed = true;
                c->used = false;
                c->n = 0;
                obj_bins_free(c);
                changed = true;
            }
            c->mesh = NULL;
            continue;
        }
        mat4 w = object_matrix(o);
        bool armature = o->deform_modifier && o->deform_armature >= 0 && o->rain.mode != OBJ_RAIN_MAP;
        bool want_dyn = (c->used && c->dyn) || armature || o->rain.mode == OBJ_RAIN_OWN;
        if (c->used && c->mesh == me && c->mesh_rev == me->revision && c->deform == me->deform_serial && c->nidx == me->rindex_count &&
            memcmp(c->mat, w.m, sizeof c->mat) == 0 && c->dyn == want_dyn)
            continue;
        // what changes while the timeline plays moves (an edit with the timeline still does not)
        bool moved = c->used && (c->moved || (in_time && o->rain.mode != OBJ_RAIN_MAP));
        if (c->used) {
            box_add(c->dyn ? dbox : box, c->b);
            if (c->dyn) *dchanged = true;
            else changed = true;
        }
        obj_bins_free(c);
        int nt = (int)(me->rindex_count / 3);
        Tri* t = c->tris;
        if (nt > c->n || !t) {
            t = realloc(c->tris, sizeof(Tri) * (size_t)(nt ? nt : 1));
            if (!t) {
                c->used = false;
                changed = true;
                continue;
            }
            c->tris = t;
        }
        float b[4] = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX }, zlo = FLT_MAX, zhi = -FLT_MAX;
        for (int k = 0; k < nt; k++) {
            Tri* T = &t[k];
            for (int v = 0; v < 3; v++) {
                const float* p = me->rverts[me->rindices[(size_t)k * 3 + v]].pos;
                vec3 q = mat4_mul_point(w, v3(p[0], p[1], p[2]));
                T->x[v] = q.x + shx * q.z, T->y[v] = q.y + shy * q.z, T->z[v] = q.z;
                b[0] = fminf(b[0], T->x[v]), b[2] = fmaxf(b[2], T->x[v]);
                b[1] = fminf(b[1], T->y[v]), b[3] = fmaxf(b[3], T->y[v]);
                zlo = fminf(zlo, q.z), zhi = fmaxf(zhi, q.z);
            }
        }
        c->n = nt;
        memcpy(c->b, b, sizeof b);
        c->zlo = zlo, c->zhi = zhi;
        c->mesh = me, c->mesh_rev = me->revision, c->deform = me->deform_serial, c->nidx = me->rindex_count;
        memcpy(c->mat, w.m, sizeof c->mat);
        c->used = true;
        c->dyn = want_dyn;
        c->moved = moved;
        if (want_dyn) {
            if (nt) box_add(dbox, b);
            *dchanged = true;
            continue;
        }
        if (nt) box_add(box, b);
        changed = true;
    }
    return changed;
}

// Bounds of every object's triangles (x0, y0, x1, y1, zlo, zhi) and their count.
// The moving objects count only for the bounds (they are not in the static map), with a margin around them: a character
// walking or waving its arms stays inside the automatic area for a while instead of making the map again every frame.
static int objs_bounds(const RainRt* rt, float out[6]) {
    out[0] = out[1] = out[4] = FLT_MAX, out[2] = out[3] = out[5] = -FLT_MAX;
    float d[4] = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
    int n = 0;
    for (int i = 0; i < rt->obj_cap; i++) {
        const RainObj* c = &rt->obj[i];
        if (!c->used || !c->n) continue;
        if (c->dyn) box_add(d, c->b);
        else box_add(out, c->b), n += c->n;
        out[4] = fminf(out[4], c->zlo), out[5] = fmaxf(out[5], c->zhi);
    }
    if (d[0] <= d[2]) {
        float mg = 1.0f + 0.35f * fmaxf(d[2] - d[0], d[3] - d[1]);
        float e[4] = { d[0] - mg, d[1] - mg, d[2] + mg, d[3] + mg };
        box_add(out, e);
    }
    return n;
}

// --- Rasterizing ---
typedef struct Raster {
    RainMap* m;
    const Tri* tris;
    int ntris;
    int tiles_x, tiles_y;
    int* tile_start; // CSR of the triangles touching each tile
    int* tile_tris;
} Raster;
#define TILE 64

static void cell_box(const RainMap* m, const Tri* t, int* x0, int* y0, int* x1, int* y1) {
    float lx = fminf(fminf(t->x[0], t->x[1]), t->x[2]), hx = fmaxf(fmaxf(t->x[0], t->x[1]), t->x[2]);
    float ly = fminf(fminf(t->y[0], t->y[1]), t->y[2]), hy = fmaxf(fmaxf(t->y[0], t->y[1]), t->y[2]);
    *x0 = (int)floorf((lx - m->x0) / m->cell), *x1 = (int)floorf((hx - m->x0) / m->cell);
    *y0 = (int)floorf((ly - m->y0) / m->cell), *y1 = (int)floorf((hy - m->y0) / m->cell);
}

// A triangle's heights into the cells cx0..cx1 x cy0..cy1 (the highest surface stays).
static void raster_tri_into(const RainMap* m, float* H, const Tri* t, int cx0, int cy0, int cx1, int cy1) {
    int x0, y0, x1, y1;
    cell_box(m, t, &x0, &y0, &x1, &y1);
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x0 > x1 || y0 > y1) return;
    // vertices: thin geometry (poles, edges seen from above) still marks its cells
    for (int v = 0; v < 3; v++) {
        int cx = (int)floorf((t->x[v] - m->x0) / m->cell), cy = (int)floorf((t->y[v] - m->y0) / m->cell);
        if (cx >= cx0 && cx <= cx1 && cy >= cy0 && cy <= cy1) {
            float* h = &H[(size_t)cy * m->w + cx];
            if (t->z[v] > *h) *h = t->z[v];
        }
    }
    float ax = t->x[0], ay = t->y[0];
    float e1x = t->x[1] - ax, e1y = t->y[1] - ay, e2x = t->x[2] - ax, e2y = t->y[2] - ay;
    float den = e1x * e2y - e2x * e1y;
    if (fabsf(den) < 1e-12f) return; // edge on (walls): only its vertices
    float inv = 1.0f / den;
    for (int cy = y0; cy <= y1; cy++)
        for (int cx = x0; cx <= x1; cx++) {
            float px = m->x0 + (cx + 0.5f) * m->cell - ax, py = m->y0 + (cy + 0.5f) * m->cell - ay;
            float b1 = (px * e2y - e2x * py) * inv, b2 = (e1x * py - px * e1y) * inv;
            if (b1 < -1e-4f || b2 < -1e-4f || b1 + b2 > 1.0001f) continue;
            float z = t->z[0] + b1 * (t->z[1] - t->z[0]) + b2 * (t->z[2] - t->z[0]);
            float* h = &H[(size_t)cy * m->w + cx];
            if (z > *h) *h = z;
        }
}
static void raster_tri(RainMap* m, const Tri* t, int cx0, int cy0, int cx1, int cy1) { raster_tri_into(m, m->height, t, cx0, cy0, cx1, cy1); }

// An object's triangles by tile of the map (CSR), for the updates in place: a change rasterizes only the triangles over
// its cells (a big ground's millions of triangles are not looked at again for a box that moved on it).
static bool obj_bins(RainObj* c, const RainMap* m, int frame_id) {
    if (c->bin_start && c->bin_frame == frame_id) return true;
    obj_bins_free(c);
    int tx = (m->w + TILE - 1) / TILE, ty = (m->h + TILE - 1) / TILE, ntiles = tx * ty;
    c->bin_start = calloc((size_t)ntiles + 1, sizeof(int));
    if (!c->bin_start) return false;
    int* fill = NULL;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            for (int t = 0; t < ntiles; t++) c->bin_start[t + 1] += c->bin_start[t];
            c->bin_tris = malloc(sizeof(int) * (size_t)(c->bin_start[ntiles] ? c->bin_start[ntiles] : 1));
            fill = calloc((size_t)ntiles, sizeof(int));
            if (!c->bin_tris || !fill) {
                free(fill);
                obj_bins_free(c);
                return false;
            }
        }
        for (int k = 0; k < c->n; k++) {
            int x0, y0, x1, y1;
            cell_box(m, &c->tris[k], &x0, &y0, &x1, &y1);
            if (x1 < 0 || y1 < 0 || x0 >= m->w || y0 >= m->h) continue;
            x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
            x1 = x1 >= m->w ? m->w - 1 : x1, y1 = y1 >= m->h ? m->h - 1 : y1;
            for (int yy = y0 / TILE; yy <= y1 / TILE; yy++)
                for (int xx = x0 / TILE; xx <= x1 / TILE; xx++) {
                    int tile = yy * tx + xx;
                    if (pass == 0) c->bin_start[tile + 1]++;
                    else c->bin_tris[c->bin_start[tile] + fill[tile]++] = k;
                }
        }
    }
    free(fill);
    c->bin_frame = frame_id;
    return true;
}

static void raster_tile(void* arg, int tile) {
    Raster* R = arg;
    RainMap* m = R->m;
    int tx = tile % R->tiles_x, ty = tile / R->tiles_x;
    int cx0 = tx * TILE, cy0 = ty * TILE, cx1 = cx0 + TILE - 1, cy1 = cy0 + TILE - 1;
    if (cx1 >= m->w) cx1 = m->w - 1;
    if (cy1 >= m->h) cy1 = m->h - 1;
    for (int k = R->tile_start[tile]; k < R->tile_start[tile + 1]; k++) raster_tri(m, &R->tris[R->tile_tris[k]], cx0, cy0, cx1, cy1);
}

// The micro relief of the ground: where water gathers on "flat" surfaces (value noise, two octaves, -1..1).
static float hashf2(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ seed * 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return (float)(h & 0xffffff) / 16777216.0f;
}
static float vnoise(float x, float y, uint32_t seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    float u = fx * fx * (3 - 2 * fx), v = fy * fy * (3 - 2 * fy);
    float a = hashf2(x0, y0, seed), b = hashf2(x0 + 1, y0, seed), c = hashf2(x0, y0 + 1, seed), d = hashf2(x0 + 1, y0 + 1, seed);
    return (a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v) * 2.0f - 1.0f;
}
static float relief(const RainSettings* r, float x, float y) {
    float s = fmaxf(r->puddle_scale, 0.05f);
    uint32_t seed = (uint32_t)r->seed + 17u;
    return 0.65f * vnoise(x / s, y / s, seed) + 0.35f * vnoise(x / s * 2.7f, y / s * 2.7f, seed + 1u);
}
// The surface the puddles fill: the heights plus the relief (cell x, y).
static float h2_at(const RainMap* m, const RainSettings* r, int x, int y) {
    float wx = m->x0 + (x + 0.5f) * m->cell, wy = m->y0 + (y + 0.5f) * m->cell;
    return m->height[(size_t)y * m->w + x] + relief(r, wx, wy) * fmaxf(r->puddle_depth, 0.001f);
}

// --- Priority flood (Barnes et al. 2014, with the plain queue for the cells of a depression): the water level of
// every cell of a w x hgt grid; its border cells drain at seed (NULL: their own height). ---
typedef struct Heap { int* idx; float* key; int n, cap; } Heap;
static void heap_push(Heap* h, int i, float k) {
    int c = h->n++;
    h->idx[c] = i, h->key[c] = k;
    while (c > 0) {
        int p = (c - 1) / 2;
        if (h->key[p] <= h->key[c]) break;
        int ti = h->idx[p];
        float tk = h->key[p];
        h->idx[p] = h->idx[c], h->key[p] = h->key[c];
        h->idx[c] = ti, h->key[c] = tk;
        c = p;
    }
}
static int heap_pop(Heap* h) {
    int top = h->idx[0];
    h->n--;
    h->idx[0] = h->idx[h->n], h->key[0] = h->key[h->n];
    int c = 0;
    for (;;) {
        int l = 2 * c + 1, r = l + 1, m = c;
        if (l < h->n && h->key[l] < h->key[m]) m = l;
        if (r < h->n && h->key[r] < h->key[m]) m = r;
        if (m == c) break;
        int ti = h->idx[m];
        float tk = h->key[m];
        h->idx[m] = h->idx[c], h->key[m] = h->key[c];
        h->idx[c] = ti, h->key[c] = tk;
        c = m;
    }
    return top;
}
// Room for one more (a heap that grows).
static bool heap_grow(Heap* h) {
    if (h->n < h->cap) return true;
    int cap = h->cap ? h->cap * 2 : 256;
    int* i = realloc(h->idx, sizeof(int) * (size_t)cap);
    if (!i) return false;
    h->idx = i;
    float* k = realloc(h->key, sizeof(float) * (size_t)cap);
    if (!k) return false;
    h->key = k;
    h->cap = cap;
    return true;
}

static bool flood(const float* H, int w, int hgt, const float* seed, float* F) {
    size_t n = (size_t)w * hgt;
    Heap hp = { malloc(sizeof(int) * n), malloc(sizeof(float) * n), 0, (int)n };
    int* pit = malloc(sizeof(int) * n);
    uint8_t* done = calloc(n, 1);
    if (!hp.idx || !hp.key || !done || !pit) {
        free(hp.idx), free(hp.key), free(done), free(pit);
        return false;
    }
    for (int y = 0; y < hgt; y++)
        for (int x = 0; x < w; x++)
            if (x == 0 || y == 0 || x == w - 1 || y == hgt - 1) {
                int i = y * w + x;
                F[i] = seed ? fmaxf(H[i], seed[i]) : H[i];
                done[i] = 1;
                heap_push(&hp, i, F[i]);
            }
    static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
    int pit_head = 0, pit_tail = 0;
    while (hp.n || pit_head < pit_tail) {
        int i = pit_head < pit_tail ? pit[pit_head++] : heap_pop(&hp);
        if (pit_head == pit_tail) pit_head = pit_tail = 0;
        int x = i % w, y = i / w;
        for (int k = 0; k < 4; k++) {
            int nx = x + DX[k], ny = y + DY[k];
            if (nx < 0 || ny < 0 || nx >= w || ny >= hgt) continue;
            int j = ny * w + nx;
            if (done[j]) continue;
            done[j] = 1;
            if (H[j] <= F[i]) { // in the depression: its level, no ordering needed
                F[j] = F[i];
                pit[pit_tail++] = j;
            } else {
                F[j] = H[j];
                heap_push(&hp, j, F[j]);
            }
        }
    }
    free(hp.idx), free(hp.key), free(done), free(pit);
    return true;
}

// The puddles' depth of the cells x0..x1, y0..y1 (inside the map's border) from the filled surface F and the
// surface H2 (both w x h of the window starting at wx, wy: stride ww).
static void puddle_cells(RainMap* m, const RainSettings* r, const float* H2, const float* F, int wx, int wy, int ww, int x0, int y0,
                         int x1, int y1) {
    float depth = fmaxf(r->puddle_depth, 0.001f);
    int res = m->w;
    if (x0 < 1) x0 = 1;
    if (y0 < 1) y0 = 1;
    if (x1 > m->w - 2) x1 = m->w - 2;
    if (y1 > m->h - 2) y1 = m->h - 2;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            size_t i = (size_t)y * res + x, k = (size_t)(y - wy) * ww + (x - wx);
            float d = F[k] - H2[k];
            // big basins (a courtyard between walls) drain: only the relief's troughs hold water there
            if (d > 3.0f * depth) d = fmaxf(-relief(r, m->x0 + (x + 0.5f) * m->cell, m->y0 + (y + 0.5f) * m->cell), 0.0f) * depth;
            // steep cells hold none
            float gx = (m->height[i + 1] - m->height[i - 1]) / (2 * m->cell), gy = (m->height[i + res] - m->height[i - res]) / (2 * m->cell);
            float slope = sqrtf(gx * gx + gy * gy);
            d *= fmaxf(0.0f, 1.0f - slope / 0.06f);
            m->puddle[i] = fminf(fmaxf(d, 0.0f), 2.0f * depth);
        }
}

// D8 receiver of cell (x, y): the lowest neighbor of the filled surface (ties on flat water: the unfilled surface).
static int d8(const RainMap* m, const RainSettings* r, const float* F, int x, int y) {
    int res = m->w, i = y * res + x, best = -1;
    float bh = F[i] + 1e-6f, hi = h2_at(m, r, x, y);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            if (!dx && !dy) continue;
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= res || ny >= m->h) continue;
            int j = ny * res + nx;
            float hj = F[j] + (h2_at(m, r, nx, ny) - hi) * 1e-3f;
            if (hj < bh) bh = hj, best = j;
        }
    return best;
}

static float flow_of(float acc, float acc_max) {
    float lm = logf(1.0f + acc_max);
    return fminf(logf(fmaxf(acc, 1.0f)) / fmaxf(lm * 0.6f, 1e-3f), 1.0f);
}

#define MAX_DRIPS 4096

// A drip at cell (x, y): water leaving an edge (the next cell downhill is much lower), at a local maximum of the flow
// along the edge within ~3 cm (the valleys of a corrugated roof: the water gathers in them).
static bool drip_at(const RainMap* m, const RainAux* a, const RainSettings* r, int x, int y, RainDrip* d) {
    int res = m->w, i = y * res + x, j = a->down[i];
    if (j < 0) return false;
    float drop = m->height[i] - m->height[j];
    if (drop < 0.25f || a->acc[i] < 6.0f) return false;
    int win = (int)fminf(fmaxf(0.03f / m->cell, 1.0f), 8.0f);
    for (int dy = -win; dy <= win; dy++)
        for (int dx = -win; dx <= win; dx++) {
            int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= res || yy >= m->h) continue;
            int k2 = yy * res + xx;
            if (k2 != i && a->acc[k2] > a->acc[i] && m->height[k2] - m->height[a->down[k2] >= 0 ? a->down[k2] : k2] >= 0.25f) return false;
        }
    float shx = m->shear_x, shy = m->shear_y;
    int jx = j % res, jy = j / res;
    float ex = m->x0 + (0.5f * (x + jx) + 0.5f) * m->cell, ey = m->y0 + (0.5f * (y + jy) + 0.5f) * m->cell;
    d->z = m->height[i];
    d->x = ex - shx * d->z, d->y = ey - shy * d->z; // back to world space
    d->ground = m->height[j];
    // drops of 0.1 ml: the water of the area upstream
    float mps = fmaxf(r->intensity, 0.0f) / 3.6e6f; // mm/h -> m/s
    d->rate = fminf(a->acc[i] * m->cell * m->cell * mps / 1e-7f, 14.0f);
    return true;
}

static int cmp_drip(const void* a, const void* b) {
    float x = ((const RainDrip*)a)->rate, y = ((const RainDrip*)b)->rate;
    return x < y ? 1 : x > y ? -1 : 0;
}

// The map's drips from the candidates: the strongest, without the trickles off the flanks between the valleys (a few
// hundredths of the main drips' water).
static void drips_publish(RainMap* m, const RainAux* a) {
    free(m->drips);
    m->drips = NULL;
    m->drip_count = 0;
    if (!a->ncand) return;
    RainDrip* d = malloc(sizeof *d * (size_t)a->ncand);
    if (!d) return;
    memcpy(d, a->cand, sizeof *d * (size_t)a->ncand);
    qsort(d, (size_t)a->ncand, sizeof *d, cmp_drip);
    int n = a->ncand;
    while (n > 1 && d[n - 1].rate < 0.05f * d[0].rate) n--;
    if (n > MAX_DRIPS) n = MAX_DRIPS;
    m->drips = realloc(d, sizeof *d * (size_t)n);
    if (!m->drips) m->drips = d;
    m->drip_count = n;
}

static bool cand_add(RainAux* a, const RainDrip* d, int cell, int* cap) {
    if (a->ncand >= MAX_DRIPS * 4) return false;
    if (a->ncand == *cap) {
        int nc = *cap ? *cap * 2 : 256;
        RainDrip* c = realloc(a->cand, sizeof *c * (size_t)nc);
        if (!c) return false;
        a->cand = c;
        int* cc = realloc(a->cand_cell, sizeof *cc * (size_t)nc);
        if (!cc) return false;
        a->cand_cell = cc;
        *cap = nc;
    }
    a->cand[a->ncand] = *d;
    a->cand_cell[a->ncand++] = cell;
    return true;
}

// Exposure of the cells x0..x1, y0..y1: 1, softened near higher cells (the foot of walls and eaves gets less rain).
static void exposure_cells(RainMap* m, int x0, int y0, int x1, int y1) {
    int res = m->w;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            size_t i = (size_t)y * res + x;
            int higher = 0, tot = 0;
            for (int dy = -2; dy <= 2; dy++)
                for (int dx = -2; dx <= 2; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= res || ny >= m->h) continue;
                    tot++;
                    if (m->height[(size_t)ny * res + nx] > m->height[i] + 0.5f) higher++;
                }
            m->exposure[i] = 1.0f - 0.6f * (float)higher / (float)(tot ? tot : 1);
        }
}

typedef struct RowJob {
    RainMap* m;
    const RainSettings* r;
    float* H2;
} RowJob;
#define ROWS 32
static void exposure_rows(void* arg, int k) {
    RowJob* j = arg;
    int y1 = (k + 1) * ROWS - 1;
    exposure_cells(j->m, 0, k * ROWS, j->m->w - 1, y1 < j->m->h ? y1 : j->m->h - 1);
}
static void relief_rows(void* arg, int k) {
    RowJob* j = arg;
    for (int y = k * ROWS; y < (k + 1) * ROWS && y < j->m->h; y++)
        for (int x = 0; x < j->m->w; x++) j->H2[(size_t)y * j->m->w + x] = h2_at(j->m, j->r, x, y);
}

// --- A full build ---
static bool build_full(const RainSettings* r, const Tri* tris, int nt, const float bounds[6], RainMap* m, RainAux* a) {
    double t0 = tl_time_seconds();
    memset(m, 0, sizeof *m);
    memset(a, 0, sizeof *a);
    vec3 dir = rain_direction(r);
    float shx = dir.x / -dir.z, shy = dir.y / -dir.z;
    float bx0 = bounds[0], by0 = bounds[1], bx1 = bounds[2], by1 = bounds[3], zlo = bounds[4], zhi = bounds[5];
    if (nt == 0) bx0 = by0 = -10, bx1 = by1 = 10, zlo = 0, zhi = 1;
    int res = r->resolution < 64 ? 64 : r->resolution > 4096 ? 4096 : r->resolution;
    float side = r->area > 0.0f ? r->area : fmaxf(bx1 - bx0, by1 - by0) + 2.0f;
    side = fminf(fmaxf(side, 2.0f), 4000.0f);
    float cx = r->area > 0.0f ? 0.0f : 0.5f * (bx0 + bx1), cy = r->area > 0.0f ? 0.0f : 0.5f * (by0 + by1);
    m->w = m->h = res;
    m->cell = side / res;
    m->x0 = cx - 0.5f * side, m->y0 = cy - 0.5f * side;
    m->shear_x = shx, m->shear_y = shy;
    m->zmin = zlo - 1.0f, m->zmax = zhi + 0.5f;
    size_t n = (size_t)res * res;
    m->height = malloc(sizeof(float) * n);
    m->puddle = calloc(n, sizeof(float));
    m->flow = calloc(n, sizeof(float));
    m->exposure = malloc(sizeof(float) * n);
    m->wet_since = calloc(n, sizeof(float));
    m->wet0 = calloc(n, 1);
    m->covered = malloc(sizeof(float) * n);
    m->dyn = malloc(sizeof(float) * n);
    if (m->dyn)
        for (size_t i = 0; i < n; i++) m->dyn[i] = -FLT_MAX;
    m->dyn_box[0] = m->dyn_box[1] = 0, m->dyn_box[2] = m->dyn_box[3] = -1;
    a->F = malloc(sizeof(float) * n);
    a->acc = malloc(sizeof(float) * n);
    a->down = malloc(sizeof(int) * n);
    a->dacc = calloc(n, sizeof(float));
    float* H2 = malloc(sizeof(float) * n);
    int* indeg = calloc(n, sizeof(int));
    int* queue = malloc(sizeof(int) * n);
    if (!m->height || !m->puddle || !m->flow || !m->exposure || !m->wet_since || !m->wet0 || !m->covered || !m->dyn || !a->F || !a->acc ||
        !a->down || !a->dacc || !H2 || !indeg || !queue) {
        free(H2), free(indeg), free(queue);
        map_free(m);
        aux_free(a);
        return false;
    }
    for (size_t i = 0; i < n; i++) m->height[i] = -FLT_MAX, m->covered[i] = -FLT_MAX;
    // bin the triangles into tiles, rasterize the tiles in parallel
    Raster R = { m, tris, nt, (res + TILE - 1) / TILE, (res + TILE - 1) / TILE, NULL, NULL };
    int ntiles = R.tiles_x * R.tiles_y;
    R.tile_start = calloc((size_t)ntiles + 1, sizeof(int));
    for (int pass = 0; pass < 2 && R.tile_start; pass++) {
        if (pass == 1) {
            for (int t = 0; t < ntiles; t++) R.tile_start[t + 1] += R.tile_start[t];
            size_t total = (size_t)R.tile_start[ntiles];
            R.tile_tris = malloc(sizeof(int) * (total ? total : 1));
            if (!R.tile_tris) break;
        }
        int* fill = pass == 1 ? calloc((size_t)ntiles, sizeof(int)) : NULL;
        if (pass == 1 && !fill) break;
        for (int t = 0; t < nt; t++) {
            int x0, y0, x1, y1;
            cell_box(m, &tris[t], &x0, &y0, &x1, &y1);
            if (x1 < 0 || y1 < 0 || x0 >= res || y0 >= res) continue;
            x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
            x1 = x1 >= res ? res - 1 : x1, y1 = y1 >= res ? res - 1 : y1;
            for (int ty = y0 / TILE; ty <= y1 / TILE; ty++)
                for (int tx = x0 / TILE; tx <= x1 / TILE; tx++) {
                    int tile = ty * R.tiles_x + tx;
                    if (pass == 0) R.tile_start[tile + 1]++;
                    else R.tile_tris[R.tile_start[tile] + fill[tile]++] = t;
                }
        }
        free(fill);
    }
    if (R.tile_start && R.tile_tris) tl_parallel_for(ntiles, raster_tile, &R);
    free(R.tile_start), free(R.tile_tris);
    m->triangles = nt;
    // empty cells: the ground below everything
    for (size_t i = 0; i < n; i++)
        if (m->height[i] == -FLT_MAX) m->height[i] = m->zmin;
    // puddles: the surfaces plus their micro relief, filled
    RowJob rj = { m, r, H2 };
    int nrows = (res + ROWS - 1) / ROWS;
    tl_parallel_for(nrows, relief_rows, &rj);
    if (flood(H2, res, res, NULL, a->F)) puddle_cells(m, r, H2, a->F, 0, 0, res, 1, 1, res - 2, res - 2);
    else memcpy(a->F, H2, sizeof(float) * n);
    // flow accumulation (D8 on the filled surface), in the order of the receivers (Kahn: every cell after the cells
    // that give it their water)
    for (int y = 0; y < res; y++)
        for (int x = 0; x < res; x++) {
            int i = y * res + x;
            a->down[i] = d8(m, r, a->F, x, y);
            a->acc[i] = 1.0f;
            if (a->down[i] >= 0) indeg[a->down[i]]++;
        }
    int qh = 0, qt = 0;
    for (size_t i = 0; i < n; i++)
        if (!indeg[i]) queue[qt++] = (int)i;
    while (qh < qt) {
        int i = queue[qh++], d = a->down[i];
        if (d < 0) continue;
        a->acc[d] += a->acc[i];
        if (--indeg[d] == 0) queue[qt++] = d;
    }
    float mx = 1.0f;
    for (size_t i = 0; i < n; i++) mx = fmaxf(mx, a->acc[i]);
    a->acc_max = mx;
    for (size_t i = 0; i < n; i++) m->flow[i] = flow_of(a->acc[i], mx);
    int cap = 0;
    for (int y = 1; y < res - 1; y++)
        for (int x = 1; x < res - 1; x++) {
            RainDrip d;
            if (drip_at(m, a, r, x, y, &d) && !cand_add(a, &d, y * res + x, &cap)) break;
        }
    drips_publish(m, a);
    tl_parallel_for(nrows, exposure_rows, &rj);
    free(H2), free(indeg), free(queue);
    m->seconds = tl_time_seconds() - t0;
    m->update_ms = m->seconds * 1000.0;
    return true;
}

// --- The wetness mask ---
static float ramp(float t, float T);
// The wetness (a fraction of the rain's) of a cell's top at rain second T.
static float wet_fraction(const RainMap* m, size_t i, float T, const RainSettings* r) {
    float since = m->wet_since[i];
    if (since <= 0.0f) return ramp(T, r->wet_time);
    float w0 = m->wet0[i] / 255.0f;
    return w0 + (1.0f - w0) * ramp(T - since, r->wet_time);
}

// The mask where the first surface changed (old heights oldh, stride ow from cell ox, oy), cells x0..x1, y0..y1: in
// time (the timeline advancing) the new top keeps the wetness of the old one and gets wetter, the surface it covered
// dries from there, a surface uncovered dries on (or is dry if it was not seen); out of time (an edit), the cell is
// as if the rain had always fallen on it as it is now.
static bool wet_cells(RainMap* m, const float* oldh, int ox, int oy, int ow, int x0, int y0, int x1, int y1, float T, bool in_time,
                      const RainSettings* r) {
    float tol = RAIN_TOLERANCE(m->cell);
    bool hist = false;
    float now = fmaxf(T, 1e-3f);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            size_t i = (size_t)y * m->w + x;
            float ho = oldh[(size_t)(y - oy) * ow + (x - ox)], hn = m->height[i];
            if (fabsf(hn - ho) <= tol) continue;
            if (!in_time) {
                m->wet_since[i] = 0.0f, m->wet0[i] = 0, m->covered[i] = -FLT_MAX;
                continue;
            }
            float wf = wet_fraction(m, i, T, r);
            if (hn > ho) { // covered: the new top as wet as the surface of before, which now dries
                m->covered[i] = ho;
                m->wet0[i] = (uint8_t)(fminf(fmaxf(wf, 0.0f), 1.0f) * 255.0f + 0.5f);
            } else { // uncovered: the surface it had covered, drying since then (or not seen: dry)
                float cov = m->covered[i], w = 0.0f;
                if (cov > -FLT_MAX && fabsf(hn - cov) <= 2.0f * tol && m->wet_since[i] > 0.0f)
                    w = m->wet0[i] / 255.0f * (1.0f - ramp(T - m->wet_since[i], r->dry_time));
                m->wet0[i] = (uint8_t)(fminf(fmaxf(w, 0.0f), 1.0f) * 255.0f + 0.5f);
                m->covered[i] = -FLT_MAX;
            }
            m->wet_since[i] = now;
            hist = true;
        }
    return hist;
}

static void hist_push(RainRt* rt, int prev, int y0, int y1) {
    if (rt->nhist == RAIN_HIST) {
        memmove(rt->hist, rt->hist + 1, sizeof rt->hist[0] * (RAIN_HIST - 1));
        rt->nhist--;
    }
    rt->hist[rt->nhist].rev = rt->map.revision;
    rt->hist[rt->nhist].prev = prev;
    rt->hist[rt->nhist].y0 = y0;
    rt->hist[rt->nhist].y1 = y1;
    rt->nhist++;
}

bool rain_map_rows_since(const Scene* s, int since, int* y0, int* y1) {
    RainRt* rt = rt_of(s, false);
    *y0 = INT32_MAX, *y1 = -1;
    if (!rt || !rt->made) return false;
    if (rt->map.revision == since) return true;
    int k0 = 0; // the revisions after since: a chain from it, or it is too old (or another map's)
    while (k0 < rt->nhist && rt->hist[k0].prev != since) k0++;
    if (k0 == rt->nhist) return false;
    for (int k = k0; k < rt->nhist; k++) {
        if (rt->hist[k].y0 < 0) return false;
        if (rt->hist[k].y0 < *y0) *y0 = rt->hist[k].y0;
        if (rt->hist[k].y1 > *y1) *y1 = rt->hist[k].y1;
    }
    return true;
}

static bool same_frame(const RainMap* a, const RainMap* b) {
    return a->w == b->w && a->h == b->h && a->x0 == b->x0 && a->y0 == b->y0 && a->cell == b->cell && a->shear_x == b->shear_x &&
           a->shear_y == b->shear_y;
}

// A new full map in place of the old one: the wetness mask carried over where the cells are the same.
static void adopt(RainRt* rt, RainMap* nm, RainAux* na, float T, bool in_time, const RainSettings* r) {
    RainMap* om = &rt->map;
    if (rt->made && same_frame(om, nm)) {
        memcpy(nm->wet_since, om->wet_since, sizeof(float) * (size_t)nm->w * nm->h);
        memcpy(nm->wet0, om->wet0, (size_t)nm->w * nm->h);
        memcpy(nm->covered, om->covered, sizeof(float) * (size_t)nm->w * nm->h);
        if (wet_cells(nm, om->height, 0, 0, om->w, 0, 0, nm->w - 1, nm->h - 1, T, in_time, r)) rt->history = true;
    }
    int prev = om->revision;
    map_free(om);
    aux_free(&rt->aux);
    *om = *nm;
    rt->aux = *na;
    om->revision = ++g_revision;
    om->updates = 0;
    rt->frame_id++; // the objects' bins are of the old cells
    rt->made = true;
    rt->dyn_force = true; // the moving objects into the new cells
    hist_push(rt, prev, -1, -1);
}

static void job_finish(RainRt* rt, const Scene* s) {
    RainJob* j = rt->job;
    tl_thread_join(j->th);
    j->th = NULL;
    if (j->ok) {
        adopt(rt, &j->map, &j->aux, j->T, j->in_time, &s->rain);
        rt->skey = j->skey;
        rt->map.key = j->skey;
        memset(&j->map, 0, sizeof j->map);
        memset(&j->aux, 0, sizeof j->aux);
    }
    job_free(j);
    rt->job = NULL;
}

static int job_run(void* arg) {
    RainJob* j = arg;
    j->ok = build_full(&j->r, j->tris, j->nt, j->bounds, &j->map, &j->aux);
    free(j->tris);
    j->tris = NULL;
    tl_atomic_store(&j->done, 1);
    return 0;
}

// Every object's triangles in one array (a full build's).
static Tri* objs_gather(const RainRt* rt, int nt) {
    Tri* t = malloc(sizeof(Tri) * (size_t)(nt ? nt : 1));
    if (!t) return NULL;
    int k = 0;
    for (int i = 0; i < rt->obj_cap; i++) {
        const RainObj* c = &rt->obj[i];
        if (!c->used || !c->n || c->dyn) continue;
        memcpy(t + k, c->tris, sizeof(Tri) * (size_t)c->n);
        k += c->n;
    }
    return t;
}

// --- An update in place: the cells rx0..rx1, ry0..ry1 made again ---
static void update_rect(RainRt* rt, const RainSettings* r, int rx0, int ry0, int rx1, int ry1, float T, bool in_time) {
    double t0 = tl_time_seconds();
    RainMap* m = &rt->map;
    RainAux* a = &rt->aux;
    int res = m->w;
    int rw = rx1 - rx0 + 1, rh = ry1 - ry0 + 1;
    float* oldh = malloc(sizeof(float) * (size_t)rw * rh);
    if (!oldh) return;
    // 1. the heights, again from the objects over the cells
    for (int y = ry0; y <= ry1; y++) {
        memcpy(oldh + (size_t)(y - ry0) * rw, m->height + (size_t)y * res + rx0, sizeof(float) * (size_t)rw);
        for (int x = rx0; x <= rx1; x++) m->height[(size_t)y * res + x] = -FLT_MAX;
    }
    float wx0 = m->x0 + rx0 * m->cell, wy0 = m->y0 + ry0 * m->cell, wx1 = m->x0 + (rx1 + 1) * m->cell, wy1 = m->y0 + (ry1 + 1) * m->cell;
    int tiles_x = (res + TILE - 1) / TILE;
    for (int i = 0; i < rt->obj_cap; i++) {
        RainObj* c = &rt->obj[i];
        if (!c->used || !c->n || c->dyn || c->b[0] > wx1 || c->b[2] < wx0 || c->b[1] > wy1 || c->b[3] < wy0) continue;
        if (!obj_bins(c, m, rt->frame_id)) {
            for (int k = 0; k < c->n; k++) raster_tri(m, &c->tris[k], rx0, ry0, rx1, ry1);
            continue;
        }
        for (int ty = ry0 / TILE; ty <= ry1 / TILE; ty++)
            for (int tx = rx0 / TILE; tx <= rx1 / TILE; tx++) {
                int tile = ty * tiles_x + tx;
                int cx0 = tx * TILE > rx0 ? tx * TILE : rx0, cy0 = ty * TILE > ry0 ? ty * TILE : ry0;
                int cx1 = tx * TILE + TILE - 1 < rx1 ? tx * TILE + TILE - 1 : rx1, cy1 = ty * TILE + TILE - 1 < ry1 ? ty * TILE + TILE - 1 : ry1;
                for (int k = c->bin_start[tile]; k < c->bin_start[tile + 1]; k++) raster_tri(m, &c->tris[c->bin_tris[k]], cx0, cy0, cx1, cy1);
            }
    }
    for (int y = ry0; y <= ry1; y++)
        for (int x = rx0; x <= rx1; x++)
            if (m->height[(size_t)y * res + x] == -FLT_MAX) m->height[(size_t)y * res + x] = m->zmin;
    // 2. the puddles of a window around them, filled again with its border at the water levels of before
    int x0 = rx0 - FLOOD_MARGIN, y0 = ry0 - FLOOD_MARGIN, x1 = rx1 + FLOOD_MARGIN, y1 = ry1 + FLOOD_MARGIN;
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 >= res ? res - 1 : x1, y1 = y1 >= m->h ? m->h - 1 : y1;
    int ww = x1 - x0 + 1, wh = y1 - y0 + 1;
    size_t wn = (size_t)ww * wh;
    float* H2 = malloc(sizeof(float) * wn);
    float* seed = malloc(sizeof(float) * wn);
    float* F = malloc(sizeof(float) * wn);
    int* oldd = malloc(sizeof(int) * wn);
    float* olda = malloc(sizeof(float) * wn);
    int* indeg = calloc(wn, sizeof(int));
    int* queue = malloc(sizeof(int) * wn);
    int dy0 = ry0, dy1 = ry1; // rows changed
    if (H2 && seed && F && oldd && olda && indeg && queue) {
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                size_t k = (size_t)(y - y0) * ww + (x - x0), i = (size_t)y * res + x;
                H2[k] = h2_at(m, r, x, y);
                // the map's own border drains at its height; the window's at the levels of before
                bool map_border = x == 0 || y == 0 || x == res - 1 || y == m->h - 1;
                seed[k] = map_border ? H2[k] : a->F[i];
                oldd[k] = a->down[i];
                olda[k] = a->acc[i];
            }
        if (flood(H2, ww, wh, seed, F)) {
            for (int y = y0; y <= y1; y++) memcpy(a->F + (size_t)y * res + x0, F + (size_t)(y - y0) * ww, sizeof(float) * (size_t)ww);
            puddle_cells(m, r, H2, F, x0, y0, ww, x0 + 1, y0 + 1, x1 - 1, y1 - 1);
        }
        dy0 = y0, dy1 = y1;
        // 3. the flow: the receivers in the window, the water through them, the difference carried downstream
#define IN_W(c) ((c) >= 0 && (c) % res >= x0 && (c) % res <= x1 && (c) / res >= y0 && (c) / res <= y1)
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) a->down[(size_t)y * res + x] = d8(m, r, a->F, x, y);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                int i = y * res + x;
                float acc = 1.0f;
                bool edge = x == x0 || y == y0 || x == x1 || y == y1;
                for (int dy = -1; edge && dy <= 1; dy++) // water from outside the window
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx, ny = y + dy;
                        if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= res || ny >= m->h) continue;
                        int j = ny * res + nx;
                        if (!IN_W(j) && a->down[j] == i) acc += a->acc[j];
                    }
                a->acc[i] = acc;
                int d = a->down[i];
                if (IN_W(d)) indeg[(size_t)(d / res - y0) * ww + (d % res - x0)]++;
            }
        int qh = 0, qt = 0;
        for (size_t k = 0; k < wn; k++)
            if (!indeg[k]) queue[qt++] = (int)k;
        while (qh < qt) {
            int k = queue[qh++];
            int i = (k / ww + y0) * res + (k % ww + x0), d = a->down[i];
            if (!IN_W(d)) continue;
            a->acc[d] += a->acc[i];
            int kd = (d / res - y0) * ww + (d % res - x0);
            if (--indeg[kd] == 0) queue[qt++] = kd;
        }
        // downstream of the window: what left it before taken away, what leaves it now added. The differences are summed
        // where they leave the window (most cancel: the same receiver, the same water) and carried down once, the
        // highest water level first (a cell after every cell that gives it water)
        Heap dh = { NULL, NULL, 0, 0 };
        for (int pass = 0; pass < 2; pass++)
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    size_t k = (size_t)(y - y0) * ww + (x - x0);
                    int d = pass == 0 ? oldd[k] : a->down[(size_t)y * res + x];
                    if (d < 0 || IN_W(d)) continue;
                    if (a->dacc[d] == 0.0f && !heap_grow(&dh)) continue;
                    if (a->dacc[d] == 0.0f) heap_push(&dh, d, -a->F[d]);
                    a->dacc[d] += pass == 0 ? -olda[k] : a->acc[(size_t)y * res + x];
                }
        // (flat water can make a loop of receivers: bounded, what is left of it dropped)
        for (long pops = 0, most = 8L * res + 64L * (ww + wh); dh.n && pops < most; pops++) {
            int c = heap_pop(&dh);
            float dv = a->dacc[c];
            a->dacc[c] = 0.0f;
            if (fabsf(dv) < 1e-3f) continue;
            a->acc[c] = fmaxf(a->acc[c] + dv, 1.0f);
            m->flow[c] = flow_of(a->acc[c], a->acc_max);
            int cy = c / res;
            if (cy < dy0) dy0 = cy;
            if (cy > dy1) dy1 = cy;
            int d = a->down[c];
            if (d < 0 || IN_W(d) || (a->dacc[d] == 0.0f && !heap_grow(&dh))) continue;
            if (a->dacc[d] == 0.0f) heap_push(&dh, d, -a->F[d]);
            a->dacc[d] += dv;
        }
        while (dh.n) a->dacc[heap_pop(&dh)] = 0.0f;
        free(dh.idx), free(dh.key);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) m->flow[(size_t)y * res + x] = flow_of(a->acc[(size_t)y * res + x], a->acc_max);
        // 4. the drips of the window
        int nk = 0;
        for (int c = 0; c < a->ncand; c++)
            if (!IN_W(a->cand_cell[c])) a->cand[nk] = a->cand[c], a->cand_cell[nk++] = a->cand_cell[c];
        a->ncand = nk;
        int cap = a->ncand; // the arrays hold at least this many
        for (int y = y0 > 1 ? y0 : 1; y <= (y1 < m->h - 2 ? y1 : m->h - 2); y++)
            for (int x = x0 > 1 ? x0 : 1; x <= (x1 < res - 2 ? x1 : res - 2); x++) {
                RainDrip d;
                if (drip_at(m, a, r, x, y, &d) && !cand_add(a, &d, y * res + x, &cap)) break;
            }
        drips_publish(m, a);
#undef IN_W
    }
    free(H2), free(seed), free(F), free(oldd), free(olda), free(indeg), free(queue);
    // 5. the exposure around the cells
    int ex0 = rx0 - 2 < 0 ? 0 : rx0 - 2, ey0 = ry0 - 2 < 0 ? 0 : ry0 - 2;
    int ex1 = rx1 + 2 >= res ? res - 1 : rx1 + 2, ey1 = ry1 + 2 >= m->h ? m->h - 1 : ry1 + 2;
    exposure_cells(m, ex0, ey0, ex1, ey1);
    // 6. the wetness mask
    if (wet_cells(m, oldh, rx0, ry0, rw, rx0, ry0, rx1, ry1, T, in_time, r)) rt->history = true;
    free(oldh);
    int prev = m->revision;
    m->revision = ++g_revision;
    m->updates++;
    m->update_ms = (tl_time_seconds() - t0) * 1000.0;
    hist_push(rt, prev, dy0 < ey0 ? dy0 : ey0, dy1 > ey1 ? dy1 : ey1);
}

// Back in time (the timeline went back): the mask as if the surfaces had always been where they are.
// The moving objects' layer (RainMap.dyn): cleared where they were, rasterized where they are now. Cheap (their
// triangles only, no puddles or flow), so it runs on every call: a character under the rain cuts the drops and keeps
// its own cover in the same frame, whatever the static map is doing (a build on the worker included).
static void dyn_update(RainRt* rt, bool force) {
    RainMap* m = &rt->map;
    if (!rt->made || !m->dyn) return;
    float nb[4] = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (int i = 0; i < rt->obj_cap; i++)
        if (rt->obj[i].used && rt->obj[i].dyn && rt->obj[i].n) box_add(nb, rt->obj[i].b);
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    if (nb[0] <= nb[2]) {
        x0 = (int)floorf((nb[0] - m->x0) / m->cell) - 1, x1 = (int)floorf((nb[2] - m->x0) / m->cell) + 1;
        y0 = (int)floorf((nb[1] - m->y0) / m->cell) - 1, y1 = (int)floorf((nb[3] - m->y0) / m->cell) + 1;
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
        x1 = x1 >= m->w ? m->w - 1 : x1, y1 = y1 >= m->h ? m->h - 1 : y1;
    }
    int* ob = m->dyn_box;
    if (!force && ob[0] > ob[2] && x0 > x1) return;
    for (int y = ob[1]; y <= ob[3]; y++)
        for (int x = ob[0]; x <= ob[2]; x++) m->dyn[(size_t)y * m->w + x] = -FLT_MAX;
    for (int i = 0; i < rt->obj_cap; i++) {
        const RainObj* c = &rt->obj[i];
        if (!c->used || !c->dyn) continue;
        for (int k = 0; k < c->n; k++) raster_tri_into(m, m->dyn, &c->tris[k], x0, y0, x1, y1);
    }
    int uy0 = ob[0] <= ob[2] ? ob[1] : y0, uy1 = ob[0] <= ob[2] ? ob[3] : y1;
    if (x0 <= x1) uy0 = y0 < uy0 ? y0 : uy0, uy1 = y1 > uy1 ? y1 : uy1;
    ob[0] = x0, ob[1] = y0, ob[2] = x1, ob[3] = y1;
    if (uy0 > uy1) return;
    int prev = m->revision;
    m->revision = ++g_revision;
    hist_push(rt, prev, uy0, uy1);
}

bool rain_map_object_moving(const Scene* s, int object) {
    RainRt* rt = rt_of(s, false);
    return rt && object >= 0 && object < rt->obj_cap && rt->obj[object].used && (rt->obj[object].dyn || rt->obj[object].moved);
}

void rain_map_touch(Scene* s) {
    RainRt* rt = rt_of(s, false);
    if (!rt || !rt->made) return;
    int prev = rt->map.revision;
    rt->map.revision = ++g_revision;
    hist_push(rt, prev, INT32_MAX, -1);
}

static void history_reset(RainRt* rt) {
    RainMap* m = &rt->map;
    size_t n = (size_t)m->w * m->h;
    for (size_t i = 0; i < n; i++) m->wet_since[i] = 0.0f, m->wet0[i] = 0, m->covered[i] = -FLT_MAX;
    rt->history = false;
    int prev = m->revision;
    m->revision = ++g_revision;
    hist_push(rt, prev, 0, m->h - 1);
}

const RainMap* rain_map_peek(const Scene* s) {
    RainRt* rt = rt_of(s, false);
    return rt && rt->made ? &rt->map : NULL;
}

bool rain_map_building(const Scene* s) {
    RainRt* rt = rt_of(s, false);
    return rt && rt->job;
}

static const RainMap* map_get_static(Scene* s, RainRt* rt, bool live, bool changed, float box[4], float T, bool in_time);
static const RainMap* map_get(Scene* s, bool live) {
    if (!s || !s->rain.enabled) return NULL;
    RainRt* rt = rt_of(s, true);
    const RainSettings* r = &s->rain;
    if (rt->job && (!live || tl_atomic_load(&rt->job->done))) job_finish(rt, s);
    float T = rain_elapsed(s);
    bool in_time = rt->made && s->frame_current > rt->last_frame;
    if (rt->made && s->frame_current < rt->last_frame && rt->history) history_reset(rt);
    rt->last_frame = s->frame_current;
    vec3 dir = rain_direction(r);
    float shx = dir.x / -dir.z, shy = dir.y / -dir.z;
    float box[4], dbox[4];
    bool dchanged = false;
    bool changed = objs_sync(rt, s, shx, shy, box, dbox, in_time, &dchanged);
    if (rt->made && r->static_map && !rt->dirty) { // only the moving objects follow
        if (dchanged) dyn_update(rt, false);
        return &rt->map;
    }
    const RainMap* res = map_get_static(s, rt, live, changed, box, T, in_time);
    if (dchanged || rt->dyn_force) {
        dyn_update(rt, rt->dyn_force);
        rt->dyn_force = false;
    }
    return res;
}

static const RainMap* map_get_static(Scene* s, RainRt* rt, bool live, bool changed, float box[4], float T, bool in_time) {
    const RainSettings* r = &s->rain;
    if (rt->job) { // still building: these cells are updated once it is swapped in
        if (changed) {
            if (!rt->pending) memcpy(rt->pend, box, sizeof rt->pend);
            else box_add(rt->pend, box);
            rt->pending = true;
        }
        return rt->made ? &rt->map : NULL;
    }
    if (rt->pending) {
        if (!changed) memcpy(box, rt->pend, sizeof rt->pend);
        else box_add(box, rt->pend);
        rt->pending = false;
        changed = true;
    }
    uint64_t sk = settings_key(r);
    bool full = !rt->made || rt->dirty || sk != rt->skey;
    if (!full && !changed) return &rt->map;
    float bounds[6];
    int nt = objs_bounds(rt, bounds);
    RainMap* m = &rt->map;
    int rx0 = 0, ry0 = 0, rx1 = -1, ry1 = -1;
    if (!full) {
        // the map's area still holds everything (an automatic area: the meshes didn't leave it or shrink much) and the
        // heights fit its range
        if (nt && r->area <= 0.0f) {
            float side = fmaxf(bounds[2] - bounds[0], bounds[3] - bounds[1]) + 2.0f, cur = m->cell * m->w;
            if (bounds[0] < m->x0 || bounds[1] < m->y0 || bounds[2] > m->x0 + cur || bounds[3] > m->y0 + cur || side < 0.7f * cur)
                full = true;
        }
        if (nt && (bounds[4] < m->zmin || bounds[5] > m->zmax)) full = true;
        if (box[0] <= box[2]) {
            rx0 = (int)floorf((box[0] - m->x0) / m->cell) - 1, rx1 = (int)floorf((box[2] - m->x0) / m->cell) + 1;
            ry0 = (int)floorf((box[1] - m->y0) / m->cell) - 1, ry1 = (int)floorf((box[3] - m->y0) / m->cell) + 1;
            rx0 = rx0 < 0 ? 0 : rx0, ry0 = ry0 < 0 ? 0 : ry0;
            rx1 = rx1 >= m->w ? m->w - 1 : rx1, ry1 = ry1 >= m->h ? m->h - 1 : ry1;
        }
        if (rx0 <= rx1 && ry0 <= ry1 && (float)(rx1 - rx0 + 1) * (ry1 - ry0 + 1) > BIG_CHANGE * m->w * m->h) full = true;
    }
    if (!full) {
        if (rx0 <= rx1 && ry0 <= ry1) {
            update_rect(rt, r, rx0, ry0, rx1, ry1, T, in_time);
            if (getenv("TLENDER_RAIN_PROFILE"))
                printf("  [chuva: atualizada no lugar em %.2f ms, %d x %d células]\n", m->update_ms, rx1 - rx0 + 1, ry1 - ry0 + 1);
        }
        return &rt->map;
    }
    Tri* tris = objs_gather(rt, nt);
    if (!tris) return rt->made ? &rt->map : NULL;
    if (live && rt->made) { // the viewports: on the worker, the map of before meanwhile
        RainJob* j = calloc(1, sizeof *j);
        if (j) {
            j->r = *r, j->tris = tris, j->nt = nt, j->T = T, j->in_time = in_time, j->skey = sk;
            memcpy(j->bounds, bounds, sizeof bounds);
            j->th = tl_thread_start(job_run, j);
            if (j->th) {
                rt->job = j;
                rt->dirty = false;
                return &rt->map;
            }
            j->tris = NULL;
            free(j);
        }
    }
    RainMap nm;
    RainAux na;
    bool ok = build_full(r, tris, nt, bounds, &nm, &na);
    free(tris);
    if (ok) {
        adopt(rt, &nm, &na, T, in_time, r);
        rt->skey = sk;
        m->key = sk;
    }
    rt->dirty = false;
    return rt->made ? &rt->map : NULL;
}

const RainMap* rain_map_get(Scene* s) { return map_get(s, false); }
const RainMap* rain_map_get_live(Scene* s) { return map_get(s, true); }

static bool map_cell(const RainMap* m, vec3 p, int* cx, int* cy) {
    float x = p.x + m->shear_x * p.z, y = p.y + m->shear_y * p.z;
    *cx = (int)floorf((x - m->x0) / m->cell), *cy = (int)floorf((y - m->y0) / m->cell);
    return *cx >= 0 && *cy >= 0 && *cx < m->w && *cy < m->h;
}

float rain_map_height(const RainMap* m, vec3 p) {
    int cx, cy;
    if (!m || !map_cell(m, p, &cx, &cy)) return m ? m->zmin : -FLT_MAX;
    size_t i = (size_t)cy * m->w + cx;
    return m->dyn && m->dyn[i] > m->height[i] ? m->dyn[i] : m->height[i];
}

bool rain_map_exposed(const RainMap* m, vec3 p) {
    float tol = RAIN_TOLERANCE(m->cell);
    return p.z >= rain_map_height(m, p) - tol;
}

static float smooth01(float a, float b, float x) {
    float t = fminf(fmaxf((x - a) / (b - a), 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float rain_map_reach(const RainMap* m, const RainSettings* r, vec3 p, vec3 N) {
    if (!m) return 1.0f;
    float tol = RAIN_TOLERANCE(m->cell);
    vec3 dir = rain_direction(r);
    float H = rain_map_height(m, p);
    float top = N.z > -0.2f ? smooth01(H - 1.5f * tol, H - tol, p.z) : 0.0f;
    float side = 0.0f;
    if (N.z < 0.6f) { // a wall: a step outside it, facing the rain
        float hl = sqrtf(N.x * N.x + N.y * N.y);
        vec3 po = v3_add(p, v3_scale(v3(N.x, N.y, 0.0f), 1.5f * m->cell / fmaxf(hl, 1e-3f)));
        float Ho = rain_map_height(m, po);
        float facing = fminf(fmaxf(-v3_dot(N, dir) * 3.0f + 0.2f, 0.0f), 1.0f);
        side = smooth01(Ho - 1.5f * tol, Ho - tol, p.z) * facing;
    }
    return fmaxf(top, side);
}

// --- The kernel's block ---------------------------------------------------------------------------------------------
static void put_int(float* f, int i, int v) { memcpy(&f[i], &v, sizeof v); }
static void put_uint(float* f, size_t i, uint32_t v) { memcpy(&f[i], &v, sizeof v); }

int rain_head_floats(const Scene* s) {
    const RainMap* m = s && s->rain.enabled ? rain_map_peek(s) : NULL;
    return m ? RAIN_DATA_SIZE + rain_obj_floats(s) : 0;
}

int rain_block_floats(const Scene* s) {
    const RainMap* m = s && s->rain.enabled ? rain_map_peek(s) : NULL;
    return m ? rain_head_floats(s) + RAIN_CELL_WORDS * m->w * m->h : 0;
}

void rain_kernel_header(const Scene* s, float* f) {
    const RainMap* m = rain_map_peek(s);
    memset(f, 0, sizeof(float) * RAIN_DATA_SIZE);
    if (!m) return;
    const RainSettings* r = &s->rain;
    put_int(f, RAIN_MAP_W, m->w);
    put_int(f, RAIN_MAP_H, m->h);
    f[RAIN_X0] = m->x0, f[RAIN_Y0] = m->y0;
    f[RAIN_SIZE] = m->cell * m->w;
    f[RAIN_Z0] = m->zmin, f[RAIN_ZRANGE] = m->zmax - m->zmin;
    f[RAIN_SHEAR] = m->shear_x, f[RAIN_SHEAR + 1] = m->shear_y;
    f[RAIN_WET] = rain_wet_max(s);
    f[RAIN_PUDDLE] = fminf(fmaxf(r->puddles, 0.0f), 1.0f);
    f[RAIN_DEPTH] = fmaxf(r->puddle_depth, 0.001f);
    f[RAIN_RIPPLES] = r->ripples * fminf(r->intensity / 20.0f, 3.0f);
    f[RAIN_STREAKS] = r->streaks;
    f[RAIN_INTENSITY] = r->intensity;
    vec3 d = rain_direction(r);
    f[RAIN_DIR] = d.x, f[RAIN_DIR + 1] = d.y, f[RAIN_DIR + 2] = d.z;
    f[RAIN_TOL] = RAIN_TOLERANCE(m->cell);
    bool snow = r->kind == RAIN_KIND_SNOW;
    put_int(f, RAIN_FLAGS, (r->wet_all ? RAINF_WET_ALL : 0) | (snow && r->snow_all ? RAINF_SNOW_ALL : 0) | RAINF_ON);
    f[RAIN_CELL] = m->cell;
    f[RAIN_TIME] = (float)s->frame_current < r->start_frame ? -1.0f : rain_elapsed(s);
    f[RAIN_WET_TIME] = fmaxf(r->wet_time, 0.0f);
    f[RAIN_PUDDLE_TIME] = fmaxf(r->puddle_time, 0.0f);
    f[RAIN_DRY_TIME] = fmaxf(r->dry_time, 0.0f);
    f[RAIN_SPLASHES] = fmaxf(r->splashes, 0.0f) * fminf(sqrtf(fmaxf(r->intensity, 0.0f) / 20.0f), 2.0f);
    f[RAIN_DROPS] = fminf(fmaxf(r->drops, 0.0f), 1.0f);
    f[RAIN_DROP_SIZE] = fmaxf(r->drop_scale, 1e-4f);
    f[RAIN_DROP_RUN] = fminf(0.25f + r->intensity / 40.0f, 1.0f);
    put_int(f, RAIN_CELLS_AT, rain_head_floats(s));
    put_int(f, RAIN_OBJS, rain_obj_floats(s) > 0 ? RAIN_DATA_SIZE : 0);
    put_int(f, RAIN_KIND, snow ? RAIN_KIND_SNOW : RAIN_KIND_RAIN);
    f[RAIN_COVER] = snow ? fminf(fmaxf(r->snow_cover, 0.0f), 1.0f) : 0.0f;
    f[RAIN_COVER_TIME] = fmaxf(r->cover_time, 0.0f) / fminf(fmaxf(r->intensity / 2.0f, 0.25f), 4.0f); // more snow: faster
    f[RAIN_COVER_COS] = cosf(fminf(fmaxf(r->cover_angle, 0.0f), 1.5707f));
    f[RAIN_COVER_Z] = r->cover_height;
    f[RAIN_SPLASH_SCALE] = fmaxf(r->splash_scale, 0.0f);
    if (snow) { // no puddles, splashes, ripples or drops; the surfaces only a little damp
        f[RAIN_WET] *= 0.25f;
        f[RAIN_PUDDLE] = f[RAIN_RIPPLES] = f[RAIN_SPLASHES] = f[RAIN_DROPS] = f[RAIN_STREAKS] = 0.0f;
    }
}

void rain_kernel_objects(const Scene* s, float* f) {
    if (rain_obj_floats(s) > 0) rain_obj_write(s, f, RAIN_DATA_SIZE);
}

void rain_kernel_rows(const Scene* s, float* f, int y0, int y1) {
    const RainMap* m = rain_map_peek(s);
    if (!m) return;
    if (y0 < 0) y0 = 0;
    if (y1 >= m->h) y1 = m->h - 1;
    float depth = fmaxf(s->rain.puddle_depth, 0.001f);
    float range = m->zmax - m->zmin, inv = range > 0.0f ? 65535.0f / range : 0.0f;
    float* cells = f + rain_head_floats(s);
    for (int y = y0; y <= y1; y++)
        for (int x = 0; x < m->w; x++) {
            size_t i = (size_t)y * m->w + x;
            uint32_t q = (uint32_t)(fminf(fmaxf((m->height[i] - m->zmin) * inv, 0.0f), 65535.0f) + 0.5f);
            uint32_t c = 0;
            if (m->covered[i] > -FLT_MAX) {
                c = (uint32_t)(fminf(fmaxf((m->covered[i] - m->zmin) * inv, 0.0f), 65535.0f) + 0.5f);
                c = c < 1 ? 1 : c;
            }
            uint32_t pud = (uint32_t)(fminf(m->puddle[i] / (2.0f * depth), 1.0f) * 255.0f + 0.5f);
            uint32_t fl = (uint32_t)(fminf(fmaxf(m->flow[i], 0.0f), 1.0f) * 255.0f + 0.5f);
            uint32_t ex = (uint32_t)(fminf(fmaxf(m->exposure[i], 0.0f), 1.0f) * 255.0f + 0.5f);
            put_uint(cells, i * RAIN_CELL_WORDS, q | c << 16);
            put_uint(cells, i * RAIN_CELL_WORDS + 1, pud | fl << 8 | ex << 16 | (uint32_t)m->wet0[i] << 24);
            cells[i * RAIN_CELL_WORDS + 2] = m->wet_since[i];
            uint32_t dq = 0;
            if (m->dyn && m->dyn[i] > -FLT_MAX) {
                dq = (uint32_t)(fminf(fmaxf((m->dyn[i] - m->zmin) * inv, 0.0f), 65535.0f) + 0.5f);
                dq = dq < 1 ? 1 : dq;
            }
            put_uint(cells, i * RAIN_CELL_WORDS + 3, dq);
        }
}

void rain_kernel_data(const Scene* s, float* f) {
    rain_kernel_header(s, f);
    rain_kernel_objects(s, f);
    const RainMap* m = rain_map_peek(s);
    if (m) rain_kernel_rows(s, f, 0, m->h - 1);
}

// --- The compiler's context ------------------------------------------------------------------------------------------
static __declspec(thread) const Scene* g_ctx;
void rain_context_set(const Scene* s) { g_ctx = s; }
void rain_context_clear(void) { g_ctx = NULL; }
bool rain_context_wet_all(void) { return g_ctx && g_ctx->rain.enabled && g_ctx->rain.wet_all; }
bool rain_context_moving(void) { return g_ctx && g_ctx->rain.enabled && rain_obj_floats(g_ctx) > 0; }
bool rain_context_snow_all(void) { return g_ctx && g_ctx->rain.enabled && g_ctx->rain.kind == RAIN_KIND_SNOW && g_ctx->rain.snow_all; }

uint64_t rain_scene_key(const Scene* s) {
    if (!s || !s->rain.enabled) return 0;
    uint64_t h = fnv(1469598103934665603ull, &s->rain, sizeof s->rain);
    h = fnv(h, &(int){ rain_obj_revision(s) }, sizeof(int));
    const RainMap* m = rain_map_peek(s);
    if (m) h = fnv(h, &m->revision, sizeof m->revision);
    float lv[2] = { rain_wet_level(s), rain_puddle_level(s) };
    return fnv(h, lv, sizeof lv);
}

uint64_t rain_structure_key(const Scene* s) {
    if (!s || !s->rain.enabled) return 0;
    const RainMap* m = rain_map_peek(s);
    int k[5] = { s->rain.wet_all, m ? m->w : 0, m ? m->h : 0, s->rain.kind == RAIN_KIND_SNOW && s->rain.snow_all, rain_obj_floats(s) };
    return fnv(fnv(1469598103934665603ull, k, sizeof k), &(uint64_t){ rain_obj_structure_key(s) }, sizeof(uint64_t));
}

RainStats rain_stats(const Scene* s) {
    RainStats st;
    memset(&st, 0, sizeof st);
    const RainMap* m = rain_map_peek(s);
    if (m) {
        st.map_ms = m->seconds * 1000.0;
        st.map_w = m->w, st.map_h = m->h;
        st.triangles = m->triangles;
        st.drips = m->drip_count;
        st.update_ms = m->update_ms;
        st.updates = m->updates;
    }
    st.building = rain_map_building(s);
    return st;
}

// --- Presets ---------------------------------------------------------------------------------------------------------
static const char* const PRESET_NAMES[RAIN_PRESET_COUNT] = { N_("Garoa"), N_("Chuva fraca"), N_("Chuva moderada"),
                                                             N_("Chuva forte"), N_("Tempestade de chuva"), N_("Neve fraca"),
                                                             N_("Neve"), N_("Nevasca") };
static const char* const PRESET_TIPS[RAIN_PRESET_COUNT] = {
    N_("Gotas finas e lentas: as superfícies escurecem devagar, quase sem poças."),
    N_("Chuva leve: o chão molha, algumas poças pequenas, poucas goteiras."),
    N_("Chuva comum: chão molhado, poças nas partes baixas, goteiras nas beiradas."),
    N_("Chuva pesada: muitas gotas e respingos, poças grandes e água escorrendo."),
    N_("Tempestade: chuva inclinada pelo vento, respingos fortes, céu escuro de tempestade."),
    N_("Flocos esparsos caindo devagar e oscilando: um véu de neve nas partes de cima."),
    N_("Neve comum: flocos oscilando, a neve juntando nas superfícies viradas para cima com o tempo."),
    N_("Nevasca: muitos flocos levados pelo vento forte, a neve cobrindo tudo depressa."),
};
const char* rain_preset_name(int p) { return p >= 0 && p < RAIN_PRESET_COUNT ? PRESET_NAMES[p] : ""; }
const char* rain_preset_tip(int p) { return p >= 0 && p < RAIN_PRESET_COUNT ? PRESET_TIPS[p] : ""; }

void rain_preset_settings(int p, RainSettings* r) {
    rain_settings_default(r);
    r->enabled = true;
    switch (p) {
    case RAIN_PRESET_DRIZZLE:
        r->intensity = 1.5f, r->drop_size = 0.7f, r->wind_speed = 0.8f, r->puddles = 0.15f, r->wetness = 0.7f;
        r->wet_time = 12.0f, r->drips = 0.3f, r->splashes = 0.2f, r->streaks = 0.3f, r->mist = 0.5f, r->drops = 0.4f;
        break;
    case RAIN_PRESET_LIGHT:
        r->intensity = 5.0f, r->drop_size = 1.3f, r->puddles = 0.35f, r->wet_time = 8.0f, r->drips = 0.5f;
        r->splashes = 0.6f, r->streaks = 0.6f, r->mist = 0.25f, r->drops = 0.55f;
        break;
    case RAIN_PRESET_MODERATE: break;
    case RAIN_PRESET_HEAVY:
        r->intensity = 50.0f, r->drop_size = 2.8f, r->wind_speed = 2.5f, r->puddles = 1.0f, r->puddle_depth = 0.03f;
        r->wet_time = 2.0f, r->puddle_time = 8.0f, r->mist = 0.45f, r->drops = 0.9f;
        break;
    case RAIN_PRESET_STORM:
        r->intensity = 100.0f, r->drop_size = 3.5f, r->wind_speed = 7.0f, r->wind_dir = 0.6f, r->puddles = 1.0f;
        r->puddle_depth = 0.04f, r->wet_time = 1.5f, r->puddle_time = 6.0f, r->mist = 0.7f, r->drops = 1.0f;
        break;
    case RAIN_PRESET_SNOW_LIGHT:
        r->kind = RAIN_KIND_SNOW, r->intensity = 0.5f, r->flake_size = 4.0f, r->wind_speed = 0.4f, r->sway = 0.7f;
        r->cover_time = 600.0f, r->snow_cover = 0.6f, r->mist = 0.3f;
        break;
    case RAIN_PRESET_SNOW:
        r->kind = RAIN_KIND_SNOW, r->intensity = 2.0f, r->flake_size = 7.0f, r->wind_speed = 0.8f, r->sway = 0.6f;
        r->cover_time = 240.0f, r->mist = 0.4f;
        break;
    case RAIN_PRESET_BLIZZARD:
        r->kind = RAIN_KIND_SNOW, r->intensity = 6.0f, r->flake_size = 5.0f, r->wind_speed = 9.0f, r->wind_dir = 0.6f;
        r->sway = 0.4f, r->cover_time = 90.0f, r->mist = 0.8f;
        break;
    default: break;
    }
}

bool rain_preset_apply(Scene* s, int p) {
    RainSettings r;
    rain_preset_settings(p, &r);
    r.start_frame = (float)s->frame_start;
    s->rain = r;
    rain_map_invalidate(s);
    int sky = p == RAIN_PRESET_STORM || p == RAIN_PRESET_BLIZZARD ? SKY_PRESET_STORM
              : p <= RAIN_PRESET_LIGHT || p == RAIN_PRESET_SNOW_LIGHT ? SKY_PRESET_OVERCAST
                                                                      : SKY_PRESET_RAIN;
    return sky_preset_apply(s, sky);
}

// --- The drops in the path tracers (F12) -------------------------------------------------------------------------------
// The same drops as the viewport's (rain.vert), as thin ribbons facing the camera: a streak of the exposure's length
// where a drop falls, nothing where it already hit a surface. Twice over the drops: counting, then writing.

// --- The force fields and where each drop is (shared with shaders/rain.vert) -------------------------------------------
static struct {
    const Scene* s;
    PhysWorld w;
    float* buf;     // the GPU's: system header + world
    int count;
    uint64_t key;
} g_fields;

void rain_fields_begin(const Scene* s) {
    if (!s->rain.use_fields) return;
    float frame = (float)s->frame_current;
    if (g_fields.s != s) {
        phys_world_free(&g_fields.w);
        memset(&g_fields.w, 0, sizeof g_fields.w);
        g_fields.s = s;
        g_fields.key = 0;
    }
    uint64_t k = g_fields.w.key;
    phys_world_build(&g_fields.w, s, frame, PHYS_WORLD_FIELDS);
    if (g_fields.w.key == k && g_fields.buf) return;
    free(g_fields.buf);
    g_fields.buf = NULL;
    g_fields.count = 0;
    g_fields.key = 0;
    if (!g_fields.w.data || !g_fields.w.fields) return;
    g_fields.buf = calloc((size_t)(PKS_HEADER + g_fields.w.count), sizeof(float));
    if (!g_fields.buf) return;
    PhysWeights wt;
    phys_weights_defaults(&wt);
    g_fields.buf[PKS_WEIGHTS] = wt.all;
    for (int i = 1; i < FIELD_TYPE_MAX; i++) g_fields.buf[PKS_WEIGHTS + i] = wt.type[i];
    memcpy(g_fields.buf + PKS_HEADER, g_fields.w.data, sizeof(float) * (size_t)g_fields.w.count);
    g_fields.count = PKS_HEADER + g_fields.w.count;
    g_fields.key = g_fields.w.key ? g_fields.w.key : 1;
}

vec3 rain_fields_drift(const Scene* s, vec3 p, float t) {
    if (!s->rain.use_fields || g_fields.s != s || !g_fields.w.fields) return v3(0, 0, 0);
    vec3 f = phys_world_force(&g_fields.w, NULL, p, v3(0, 0, 0), 0.001f, 0.0f, 0, (int)floorf(t * 24.0f));
    return v3_scale(f, s->rain.field_weight); // over 1 s: the air's velocity
}

const float* rain_fields_buffer(const Scene* s, int* count, uint64_t* key) {
    *count = 0, *key = 0;
    if (!s->rain.use_fields) return NULL;
    rain_fields_begin(s);
    if (g_fields.s != s || !g_fields.buf) return NULL;
    *count = g_fields.count, *key = g_fields.key;
    return g_fields.buf;
}

static float fmod_p(float a, float b) {
    float r = fmodf(a, b);
    return r < 0.0f ? r + b : r;
}
static uint32_t hash_p(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float hf_p(uint32_t h) { return (float)(h & 0xffffffu) / 16777216.0f; }

vec3 rain_particle_at(const Scene* s, int i, float t, vec3 eye, vec3* vel) {
    const RainSettings* r = &s->rain;
    vec3 dir = rain_direction(r); // (with a storm's gusts: rain_drop_direction, and rain.vert's too)
    float speed = rain_particle_speed(r);
    uint32_t h = hash_p((uint32_t)i * 747796405u + 2891336453u);
    float rx = hf_p(h), ry = hf_p(hash_p(h)), rz = hf_p(hash_p(h ^ 0x9e3779b9u));
    float hw = fmaxf(r->radius, 2.0f), hz = hw * 1.2f;
    vec3 lo = v3(eye.x - hw, eye.y - hw, eye.z - 0.35f * hz);
    vec3 p = v3(rx * 2 * hw + dir.x * speed * t, ry * 2 * hw + dir.y * speed * t, rz * hz + dir.z * speed * t);
    p = v3(lo.x + fmod_p(p.x - lo.x, 2 * hw), lo.y + fmod_p(p.y - lo.y, 2 * hw), lo.z + fmod_p(p.z - lo.z, hz));
    vec3 v = v3_scale(dir, speed);
    if (r->kind == RAIN_KIND_SNOW && r->sway > 0.0f) { // fluttering: side to side, a different rhythm each flake
        uint32_t g = hash_p(h ^ 0x51ed270bu);
        float a = 0.25f * r->sway * (0.5f + hf_p(g)), f1 = 6.2831853f * (0.35f + 0.5f * hf_p(hash_p(g))),
              f2 = 6.2831853f * (0.3f + 0.5f * hf_p(hash_p(g + 1u)));
        float p1 = 6.2831853f * hf_p(hash_p(g + 2u)), p2 = 6.2831853f * hf_p(hash_p(g + 3u));
        p.x += a * sinf(f1 * t + p1), p.y += a * cosf(f2 * t + p2);
        v.x += a * f1 * cosf(f1 * t + p1), v.y -= a * f2 * sinf(f2 * t + p2);
    }
    if (r->use_fields && g_fields.s == s && g_fields.w.fields) {
        // the drift of the air along the way down from the box's top (the drop comes in there)
        float tau = (lo.z + hz - p.z) / fmaxf(speed * -dir.z, 1e-3f);
        vec3 D = v3(0, 0, 0);
        for (int k = 0; k < RAIN_FIELD_STEPS; k++) {
            float ago = tau * (1.0f - (k + 0.5f) / RAIN_FIELD_STEPS);
            D = v3_add(D, v3_scale(rain_fields_drift(s, v3_sub(p, v3_scale(dir, speed * ago)), t - ago), tau / RAIN_FIELD_STEPS));
        }
        p.x = lo.x + fmod_p(p.x + D.x - lo.x, 2 * hw), p.y = lo.y + fmod_p(p.y + D.y - lo.y, 2 * hw), p.z += D.z;
        v = v3_add(v, rain_fields_drift(s, p, t));
    }
    if (vel) *vel = v;
    return p;
}

typedef struct DropCtx {
    const Scene* s;
    const RenderCamera* cam;
    const RainMap* m;
    vec3 dir;
    float speed, len, width, t;
    int drops, nfalls;   // the rain's drops, then the ones falling off the moving objects (rain_obj_falling)
    const float* falls;
} DropCtx;

// The streak of drop i (false: not seen or under a surface). A snow flake: a short one along its velocity.
static bool drop_streak(const DropCtx* c, int i, vec3* head, vec3* tail) {
    vec3 eye = c->cam->pos, vel;
    vec3 p;
    if (i >= c->drops) { // a drop falling off a moving object
        const float* f = c->falls + (size_t)(i - c->drops) * 8;
        p = v3(f[0], f[1], f[2]), vel = v3(f[4], f[5], f[6]);
    } else {
        p = rain_particle_at(c->s, i, c->t, eye, &vel);
    }
    vec3 d = v3_sub(p, eye);
    float z = v3_dot(d, c->cam->fwd);
    if (z < 0.3f) return false;
    if (!c->cam->ortho && !c->cam->pano &&
        (fabsf(v3_dot(d, c->cam->right)) > z * c->cam->half_w * 1.1f + 0.1f || fabsf(v3_dot(d, c->cam->up)) > z * c->cam->half_h * 1.1f + 0.1f))
        return false;
    if (c->m && p.z < rain_map_height(c->m, p)) return false;
    *head = p;
    float vl = v3_len(vel);
    if (i >= c->drops)
        *tail = v3_sub(p, v3_scale(vl > 1e-4f ? v3_scale(vel, 1.0f / vl) : v3(0, 0, -1), fmaxf(vl * 0.03f * c->s->rain.streak_length, 0.01f)));
    else if (c->s->rain.kind == RAIN_KIND_SNOW) // a flake: about its size, along the way it moves
        *tail = v3_sub(p, v3_scale(vl > 1e-4f ? v3_scale(vel, 1.0f / vl) : c->dir, c->s->rain.flake_size * 0.001f));
    else
        *tail = v3_sub(p, v3_scale(vl > 1e-4f ? v3_scale(vel, 1.0f / vl) : c->dir, c->len));
    return true;
}

int rain_render_count(const Scene* s, const RenderCamera* cam, int drops) {
    if (!s->rain.enabled || (float)s->frame_current < s->rain.start_frame) return 0;
    rain_fields_begin(s);
    DropCtx c = { s, cam, rain_map_peek(s), rain_direction(&s->rain), rain_particle_speed(&s->rain), 0, 0, 0 };
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    c.t = (float)(s->frame_current - 1) / fps;
    c.len = c.speed * 0.03f * s->rain.streak_length;
    c.drops = drops;
    c.nfalls = s->rain.kind == RAIN_KIND_SNOW ? 0 : rain_obj_falling(s, &c.falls);
    int n = 0;
    vec3 a, b;
    for (int i = 0; i < drops + c.nfalls; i++)
        if (drop_streak(&c, i, &a, &b)) n++;
    return n * 2;
}

static void put_i(float* f, int i, int v) { memcpy(&f[i], &v, sizeof v); }

void rain_render_emit(const Scene* s, const RenderCamera* cam, int drops, float* verts, float* attr, uint32_t first, int kmat,
                      int object, int max_tris) {
    DropCtx c = { s, cam, rain_map_peek(s), rain_direction(&s->rain), rain_particle_speed(&s->rain), 0, 0, 0 };
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    c.t = (float)(s->frame_current - 1) / fps;
    c.len = c.speed * 0.03f * s->rain.streak_length;
    float pix = 2.0f * cam->half_h / (float)(cam->height > 0 ? cam->height : 1080);
    int tri = 0;
    vec3 a, b;
    c.drops = drops;
    c.nfalls = s->rain.kind == RAIN_KIND_SNOW ? 0 : rain_obj_falling(s, &c.falls);
    for (int i = 0; i < drops + c.nfalls && tri + 2 <= max_tris; i++) {
        if (!drop_streak(&c, i, &a, &b)) continue;
        vec3 mid = v3_scale(v3_add(a, b), 0.5f);
        vec3 view = v3_norm(v3_sub(cam->pos, mid));
        vec3 side = v3_norm(v3_cross(c.dir, view));
        float dist = v3_len(v3_sub(mid, cam->pos));
        // at least ~0.7 pixel wide (sub-pixel streaks would only add noise): a thin drop is its transparency's job
        float size = s->rain.kind == RAIN_KIND_SNOW ? s->rain.flake_size : s->rain.drop_size;
        float w = 0.5f * fmaxf(size * 0.001f, 0.7f * pix * dist);
        vec3 pts[4] = { v3_sub(a, v3_scale(side, w)), v3_add(a, v3_scale(side, w)), v3_sub(b, v3_scale(side, w)), v3_add(b, v3_scale(side, w)) };
        static const int Q[2][3] = { { 0, 1, 3 }, { 0, 3, 2 } };
        for (int q = 0; q < 2; q++, tri++) {
            float* pv = verts + (size_t)(first + tri) * 9;
            float* at = attr + (size_t)(first + tri) * RAIN_RENDER_ATTR;
            memset(at, 0, sizeof(float) * RAIN_RENDER_ATTR);
            for (int v = 0; v < 3; v++) {
                vec3 p = pts[Q[q][v]];
                pv[v * 3] = p.x, pv[v * 3 + 1] = p.y, pv[v * 3 + 2] = p.z;
                at[v * 3] = view.x, at[v * 3 + 1] = view.y, at[v * 3 + 2] = view.z;
                at[9 + v * 2] = (float)(Q[q][v] & 1);
                at[10 + v * 2] = (float)(Q[q][v] >> 1);
            }
            put_i(at, 15, kmat);
            put_i(at, 16, object);
            put_i(at, 17, -1);
            put_i(at, 18, -1);
            put_i(at, 19, 0); // KPRIM_MESH
        }
    }
    for (; tri < max_tris; tri++) { // the rest (none: the count was exact) as empty triangles
        memset(verts + (size_t)(first + tri) * 9, 0, sizeof(float) * 9);
        float* at = attr + (size_t)(first + tri) * RAIN_RENDER_ATTR;
        memset(at, 0, sizeof(float) * RAIN_RENDER_ATTR);
        put_i(at, 15, kmat), put_i(at, 16, object), put_i(at, 17, -1), put_i(at, 18, -1);
    }
}

// The drops' material: clear water, mostly seen through, reflecting and refracting a little (Blender-like tree)
static void set_in(NodeTree* t, int n, const char* name, float a, float b, float c) {
    const NodeDef* d = node_def(t->nodes[n].type);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) {
            t->nodes[n].in[i][0] = a, t->nodes[n].in[i][1] = b, t->nodes[n].in[i][2] = c;
            return;
        }
}

NodeTree* rain_render_material(const Scene* s) {
    NodeTree* t = malloc(sizeof *t);
    if (!t) return NULL;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 400, 0);
    if (s && s->rain.kind == RAIN_KIND_SNOW) { // the flakes: white, lit through (thin ice crystals)
        int tl = nodetree_add_node(t, NODE_BSDF_TRANSLUCENT, 0, -100);
        int df = nodetree_add_node(t, NODE_BSDF_DIFFUSE, 0, 100);
        int mx = nodetree_add_node(t, NODE_MIX_SHADER, 200, 0);
        set_in(t, tl, "Color", 0.9f, 0.92f, 0.95f);
        set_in(t, df, "Color", 0.92f, 0.93f, 0.95f);
        set_in(t, mx, "Fac", 0.4f, 0, 0);
        nodetree_link(t, df, 0, mx, 1);
        nodetree_link(t, tl, 0, mx, 2);
        nodetree_link(t, mx, 0, out, 0);
        return t;
    }
    int mix = nodetree_add_node(t, NODE_MIX_SHADER, 200, 0);
    int tr = nodetree_add_node(t, NODE_BSDF_TRANSPARENT, 0, 100);
    int gl = nodetree_add_node(t, NODE_BSDF_GLASS, 0, -100);
    set_in(t, gl, "Color", 1, 1, 1);
    set_in(t, gl, "Roughness", 0.05f, 0, 0);
    set_in(t, gl, "IOR", 1.333f, 0, 0);
    set_in(t, mix, "Fac", 0.35f, 0, 0);
    nodetree_link(t, tr, 0, mix, 1);
    nodetree_link(t, gl, 0, mix, 2);
    nodetree_link(t, mix, 0, out, 0);
    return t;
}

int rain_drop_count(const RainSettings* r) {
    // the density games use (Unreal's Easy Rain): many more than the physical count of millimeter drops in the air, as
    // the eye sees the streaks of a camera exposure, not single drops
    float k = r->radius / 25.0f;
    // snow: a millimeter of water an hour is many flakes, falling slowly (more of them in the air at a time)
    float i = r->kind == RAIN_KIND_SNOW ? 5.0f * fmaxf(r->intensity, 0.0f) : fmaxf(r->intensity, 0.0f);
    float n = 30000.0f * powf(i, 0.6f) * k * k * (r->kind == RAIN_KIND_SNOW ? 1.5f : 1.0f);
    return (int)fminf(n, 400000.0f);
}
