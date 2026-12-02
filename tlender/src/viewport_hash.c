#include "viewport_hash.h"
#include "shgroup.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "crowd.h"
#include "hair.h"
#include "image.h"
#include "light.h"
#include "nodes.h"
#include "particles.h"
#include "platform.h"
#include "render.h"
#include "scene.h"
#include "sky.h"
#include "rain.h"
#include "view3d.h"
#include "volume_object.h"

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

#define FNV0 1469598103934665603ull

static bool grow(uint64_t** a, int* cap, int need) {
    if (need <= *cap) return true;
    int n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    uint64_t* p = realloc(*a, sizeof(uint64_t) * (size_t)n);
    if (!p) return false;
    *a = p;
    *cap = n;
    return true;
}

static uint64_t tree_hash(const NodeTree* t) {
    uint64_t h = FNV0;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    h = fnv(h, &t->link_count, sizeof t->link_count);
    for (int n = 0; n < t->node_count; n++) { // values and properties, not positions or selection
        const Node* nd = &t->nodes[n];
        h = fnv(h, &nd->type, sizeof nd->type);
        h = fnv(h, nd->prop, sizeof nd->prop);
        h = fnv(h, nd->in, sizeof nd->in);
        h = fnv(h, nd->value, sizeof nd->value);
        h = fnv(h, &nd->ramp_count, sizeof nd->ramp_count);
        h = fnv(h, nd->ramp, sizeof nd->ramp);
        if (node_type_uses_image(nd->type) && nd->image[0]) {
            const TlImage* im = image_cache_get(nd->image);
            h = fnv(h, nd->image, strlen(nd->image));
            if (im) h = fnv(h, &im->revision, sizeof im->revision); // Reload
        }
    }
    h = fnv(h, t->links, sizeof(NodeLink) * (size_t)t->link_count);
    uint64_t groups = shgroup_tree_key(t); // the node groups it uses
    return groups ? fnv(h, &groups, sizeof groups) : h;
}

static bool rain_texture_in(const NodeTree* t) {
    for (int n = 0; n < t->node_count; n++)
        if (t->nodes[n].type == NODE_TEX_RAIN_DROPS || t->nodes[n].type == NODE_TEX_RAIN_RIPPLES) return true;
    return false;
}

uint64_t vp_scene_hash(const Scene* s, bool live_mix, bool mesh_xforms, VpHash* out) {
    uint64_t part[VPH_COUNT];
    for (int i = 0; i < VPH_COUNT; i++) part[i] = FNV0;
    bool detail = out && out->detail;
    if (detail) {
        out->obj_count = grow(&out->obj, &out->obj_cap, s->object_count * VPO_COUNT) ? s->object_count : 0;
        out->mat_count = grow(&out->mat, &out->mat_cap, s->material_count + 1) ? s->material_count + 1 : 0;
    }

    RenderSettings rs = s->render;
    rs.exposure = 0.0f;
    rs.view_transform = 0;
    memset(&rs.rt, 0, sizeof rs.rt); // read every frame (the virtual textures are made when converting)
    rs.rt.vt = s->render.rt.vt;
    rs.rt.vt_pool_mb = s->render.rt.vt_pool_mb;
    rs.look = 0;
    rs.gamma = 1.0f;
    // the part a new job needs, and the part the job's kernel data takes (gpu_render_patch: no new build)
    RenderSettings key;
    render_settings_struct_key(&rs, &key);
    part[VPH_SETTINGS] = fnv(part[VPH_SETTINGS], &key, sizeof key);
    part[VPH_SETTINGS_KD] = fnv(part[VPH_SETTINGS_KD], &rs, sizeof rs);

    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_GPENCIL) continue; // drawn over the Rendered image: a stroke must not restart the render
        uint64_t oh[VPO_COUNT];
        for (int k = 0; k < VPO_COUNT; k++) oh[k] = FNV0;
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->type, sizeof o->type);
        mat4 world = object_matrix(o); // parents and bones included
        if (mesh_xforms || (o->type != OBJ_MESH && o->type != OBJ_CURVE)) oh[VPO_XFORM] = fnv(oh[VPO_XFORM], world.m, sizeof world.m);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], o->color, sizeof o->color);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->visible, sizeof o->visible);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->coll_hide_render, sizeof o->coll_hide_render);
        if (o->type != OBJ_LIGHT) oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->hide_render, sizeof o->hide_render); // lights: lighting_render_hash
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->instance_type, sizeof o->instance_type); // collection instances (their links: below)
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->instance_collection, sizeof o->instance_collection);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->mesh, sizeof o->mesh);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->cam_lens_mm, sizeof o->cam_lens_mm);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], &o->slot_count, sizeof o->slot_count);
        oh[VPO_OTHER] = fnv(oh[VPO_OTHER], o->mat_slots, sizeof(int) * (size_t)o->slot_count);
        if (o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            oh[VPO_MESH] = fnv(oh[VPO_MESH], &m->revision, sizeof m->revision);
            oh[VPO_MESH] = fnv(oh[VPO_MESH], &m->uv_revision, sizeof m->uv_revision);
            oh[VPO_MESH] = fnv(oh[VPO_MESH], &m->co, sizeof m->co);
            if (m->vert_count) oh[VPO_MESH] = fnv(oh[VPO_MESH], m->co, sizeof(vec3) * (m->vert_count < 64 ? m->vert_count : 64));
            oh[VPO_DEFORM] = fnv(oh[VPO_DEFORM], &m->deform_on, sizeof m->deform_on);
            if (m->deform_on) oh[VPO_DEFORM] = fnv(oh[VPO_DEFORM], &m->deform_serial, sizeof m->deform_serial); // modifiers, simulations
        }
        const Hair* hr = object_hair_c(s, o);
        if (hr) { // its settings and guides, and the shapes the dynamics gives them
            const HairGuideTable* gt = hair_runtime_guides(hr->rt);
            oh[VPO_HAIR] = fnv(oh[VPO_HAIR], &hr->revision, sizeof hr->revision);
            oh[VPO_HAIR] = fnv(oh[VPO_HAIR], &hr->guide_revision, sizeof hr->guide_revision);
            if (gt) oh[VPO_HAIR] = fnv(oh[VPO_HAIR], &gt->serial, sizeof gt->serial);
        }
        // lights, cameras and empties move without a new build (gpu_render_patch); an empty instancing a collection has geometry
        bool aux = o->type == OBJ_LIGHT || o->type == OBJ_CAMERA || (o->type == OBJ_EMPTY && o->instance_type == OBJ_INSTANCE_NONE);
        uint64_t* op = &part[aux ? VPH_AUX : VPH_OBJECTS];
        *op = fnv(fnv(*op, &oh[VPO_OTHER], 8), &oh[VPO_XFORM], 8);
        part[VPH_MESHES] = fnv(fnv(part[VPH_MESHES], &oh[VPO_MESH], 8), &oh[VPO_DEFORM], 8);
        part[VPH_HAIR] = fnv(part[VPH_HAIR], &oh[VPO_HAIR], 8);
        if (o->type == OBJ_VOLUME) { // the grids shown at this frame (a file's, or the smoke simulation's)
            uint64_t vk = volume_object_key((Scene*)s, i);
            part[VPH_SIMS] = fnv(part[VPH_SIMS], &vk, sizeof vk);
        }
        if (detail && i < out->obj_count) memcpy(&out->obj[(size_t)i * VPO_COUNT], oh, sizeof oh);
    }
    part[VPH_COLLECTIONS] = fnv(part[VPH_COLLECTIONS], &s->colls.revision, sizeof s->colls.revision);
    // The lights (light.h): with the live mix their power, color and on / off remix the image instead of a new render
    part[VPH_LIGHTS] = lighting_render_hash(s, live_mix, part[VPH_LIGHTS]);
    bool timed = false;
    for (int i = 0; i <= s->material_count; i++) { // the materials, then the World's tree
        bool world = i == s->material_count;
        if (!world && s->materials[i].is_gpencil) continue; // nothing of the render reads it
        const NodeTree* t = world ? s->world.tree : s->materials[i].tree;
        uint64_t* ph = &part[world ? VPH_WORLD : VPH_MATERIALS];
        uint64_t mh = FNV0;
        if (world) {
            mh = fnv(mh, &s->world.sampling, sizeof s->world.sampling);
            if (t) mh = fnv(mh, &s->world.map_resolution, sizeof s->world.map_resolution);
            uint64_t sk[2] = { sky_scene_key(s), rain_structure_key(s) }; // the sky's sun object and clouds' time, the rain
            mh = fnv(mh, sk, sizeof sk);
        }
        if (t) {
            uint64_t th = tree_hash(t);
            mh = fnv(mh, &th, sizeof th);
            timed = timed || rain_texture_in(t); // textures animated by the scene time (the rain's), node groups too
            const ShGroup* used[64];
            int nused = shgroup_used(t, used, 64);
            for (int n = 0; n < nused && !timed; n++) timed = rain_texture_in(used[n]->tree);
        }
        *ph = fnv(*ph, &mh, sizeof mh);
        if (detail && i < out->mat_count) out->mat[i] = mh;
    }
    // Crowds (crowd.h): the frame they show, their caches
    uint64_t ck = crowd_display_key(s);
    if (ck) part[VPH_SIMS] = fnv(part[VPH_SIMS], &ck, sizeof ck);
    // Particles: the frame shown (the GPU's or the CPU's), their settings and visibility
    if (s->rain.enabled) { // the rain's header: its settings, the map's revision, the levels, the frame (ripples, running water)
        uint64_t rk = rain_scene_key(s);
        part[VPH_RAIN] = fnv(fnv(part[VPH_RAIN], &rk, sizeof rk), &s->frame_current, sizeof s->frame_current);
    } else if (sky_scene_moving(s)) { // clouds the wind moves: the scene's time only (kernel_sky.h moves them, no new build)
        part[VPH_RAIN] = fnv(part[VPH_RAIN], &s->frame_current, sizeof s->frame_current);
    }
    if (mesh_xforms || s->particles.count || (timed && !s->rain.enabled))
        part[VPH_FRAME] = fnv(part[VPH_FRAME], &s->frame_current, sizeof s->frame_current);
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        uint64_t* ph = &part[VPH_PARTICLES];
        *ph = fnv(*ph, sys, sizeof *sys);
        if (sys->settings >= 0 && sys->settings < s->particles.settings_cap)
            *ph = fnv(*ph, &s->particles.settings[sys->settings], sizeof(ParticleSettings));
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (rt) {
            *ph = fnv(*ph, &rt->key, sizeof rt->key);
            *ph = fnv(*ph, &rt->world_key, sizeof rt->world_key);
        }
    }

    uint64_t h = FNV0;
    for (int i = 0; i < VPH_COUNT; i++) h = fnv(h, &part[i], sizeof part[i]);
    if (out) {
        memcpy(out->part, part, sizeof part);
        out->total = h;
    }
    return h;
}

void vp_hash_free(VpHash* h) {
    free(h->obj);
    free(h->mat);
    h->obj = h->mat = NULL;
    h->obj_count = h->obj_cap = h->mat_count = h->mat_cap = 0;
}

static const char* const PART_NAMES[VPH_COUNT] = { "settings", "objects", "meshes", "hair", "collections", "lights",
                                                   "materials", "world", "particles", "sims", "frame",
                                                   "settings (kernel data)", "lights, cameras and empties", "rain" };
static const char* const OBJ_NAMES[VPO_COUNT] = { "xform", "mesh", "deform", "hair", "other" };

const char* vp_hash_part_name(int part) { return part >= 0 && part < VPH_COUNT ? PART_NAMES[part] : "?"; }
const char* vp_obj_part_name(int part) { return part >= 0 && part < VPO_COUNT ? OBJ_NAMES[part] : "?"; }

void vp_hash_diff(const Scene* s, const VpHash* a, const VpHash* b, char* buf, size_t cap) {
    if (!cap) return;
    buf[0] = 0;
    size_t len = 0;
#define ADD(...) \
    do { \
        if (len < cap) { \
            int w_ = snprintf(buf + len, cap - len, __VA_ARGS__); \
            if (w_ > 0) len += (size_t)w_ < cap - len ? (size_t)w_ : cap - len - 1; \
        } \
    } while (0)
    for (int p = 0; p < VPH_COUNT; p++) {
        if (a->part[p] == b->part[p]) continue;
        ADD("%s%s", len ? ", " : "", PART_NAMES[p]);
        if ((p == VPH_OBJECTS || p == VPH_MESHES || p == VPH_HAIR || p == VPH_AUX) && a->obj && b->obj) {
            int n = a->obj_count < b->obj_count ? a->obj_count : b->obj_count, shown = 0;
            if (a->obj_count != b->obj_count) ADD(" (%d -> %d objects)", a->obj_count, b->obj_count);
            for (int i = 0; i < n && shown < 3; i++)
                for (int k = 0; k < VPO_COUNT; k++) {
                    bool in_part = p == VPH_OBJECTS || p == VPH_AUX ? (k == VPO_XFORM || k == VPO_OTHER)
                                 : p == VPH_MESHES  ? (k == VPO_MESH || k == VPO_DEFORM)
                                                    : k == VPO_HAIR;
                    if (!in_part || a->obj[(size_t)i * VPO_COUNT + k] == b->obj[(size_t)i * VPO_COUNT + k]) continue;
                    ADD(" [%s %s]", i < s->object_count ? s->objects[i].name : "?", OBJ_NAMES[k]);
                    shown++;
                }
        }
        if (p == VPH_MATERIALS && a->mat && b->mat) {
            int n = a->mat_count < b->mat_count ? a->mat_count : b->mat_count;
            for (int i = 0; i + 1 < n; i++)
                if (a->mat[i] != b->mat[i]) {
                    ADD(" [%s]", i < s->material_count ? s->materials[i].name : "?");
                    break;
                }
        }
    }
#undef ADD
}

int vp_divider(double sample_cost, double show_cost, int width, int height, double budget) {
    double cost = (sample_cost > 0.0 ? sample_cost : 1e-8) + (show_cost > 0.0 ? show_cost : 4e-9);
    int d = 1;
    while (d < 16 && cost * (double)(width / d) * (double)(height / d) > budget) d *= 2;
    return d;
}

static FILE* g_log;
static bool g_log_checked;

FILE* vp_log_file(void) {
    if (!g_log_checked) {
        g_log_checked = true;
        const char* v = getenv("TLENDER_VIEWPORT_LOG");
        if (v && v[0] && strcmp(v, "0") != 0) {
            g_log = tl_fopen(strcmp(v, "1") == 0 ? "viewport_log.txt" : v, "w");
            if (g_log) setvbuf(g_log, NULL, _IOLBF, 4096);
        }
    }
    return g_log;
}

void vp_log(const char* fmt, ...) {
    FILE* f = vp_log_file();
    if (!f) return;
    static double t0;
    double now = tl_time_seconds();
    if (t0 == 0.0) t0 = now;
    fprintf(f, "%8.3f ", now - t0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fflush(f);
}

void vp_hash_copy(VpHash* dst, const VpHash* src) {
    dst->total = src->total;
    memcpy(dst->part, src->part, sizeof dst->part);
    dst->obj_count = src->obj && grow(&dst->obj, &dst->obj_cap, src->obj_count * VPO_COUNT) ? src->obj_count : 0;
    if (dst->obj_count) memcpy(dst->obj, src->obj, sizeof(uint64_t) * (size_t)dst->obj_count * VPO_COUNT);
    dst->mat_count = src->mat && grow(&dst->mat, &dst->mat_cap, src->mat_count) ? src->mat_count : 0;
    if (dst->mat_count) memcpy(dst->mat, src->mat, sizeof(uint64_t) * (size_t)dst->mat_count);
}

void vp_camera_from_view(const View3D* v, RenderCamera* cam) {
    memset(cam, 0, sizeof *cam);
    int w = (int)(v->w * v->fb_scale_x), h = (int)(v->h * v->fb_scale_y);
    cam->width = w > 1 ? w : 1;
    cam->height = h > 1 ? h : 1;
    float aspect = (float)cam->width / (float)cam->height;
    cam->fwd = v3_norm(v->forward);
    cam->right = v3_norm(v->right);
    cam->up = v3_norm(v->up);
    cam->ortho = v->ortho && !v->camera_view;
    float half = tanf(v->fov * 0.5f);
    if (cam->ortho) {
        cam->half_h = v->dist * half;
        cam->pos = v3_sub(v->eye, v3_scale(cam->fwd, 1000.0f)); // start far behind: no near plane
    } else {
        cam->half_h = half;
        cam->pos = v->eye;
    }
    cam->half_w = cam->half_h * aspect;
}

int vp_pixel_size(int pref, float ui_scale, bool gpu) {
    if (pref == 1 || pref == 2 || pref == 4 || pref == 8) return pref;
    if (!gpu) return 3;                // CPU: a third of the resolution keeps it interactive
#ifdef __ANDROID__
    return ui_scale >= 1.75f ? 2 : 1; // a phone's dense screen: 2 (Blender's automatic on a retina display)
#else
    (void)ui_scale; // Blender's automatic on Windows: every pixel (its native pixel size is 1 there whatever the scaling;
    return 1;       // before, a 175% display rendered at half resolution, stretched: blurred)
#endif
}

void vp_job_resolution(RenderCamera* cam, int pixel_size) {
    // Before: the GPU rendered a viewport above 1 MP at half resolution, stretched with a linear filter: on a large
    // viewport the small, distant details came out blurred (and the denoiser smoothed them more). Now every pixel
    // unless the Pixel Size preference says otherwise; the coarse passes (vp_divider) keep navigating fluid.
    int d = pixel_size > 1 ? pixel_size : 1;
    cam->width = cam->width / d > 1 ? cam->width / d : 1;
    cam->height = cam->height / d > 1 ? cam->height / d : 1;
}

bool vp_hold_scene_restart(bool sims_busy, double seconds_since_scene_restart) {
    return sims_busy && seconds_since_scene_restart < 1.0;
}

unsigned vp_update_kind(const uint64_t before[VPH_COUNT], const uint64_t now[VPH_COUNT]) {
    unsigned what = 0;
    for (int p = 0; p < VPH_COUNT; p++) {
        if (before[p] == now[p]) continue;
        switch (p) {
        case VPH_SETTINGS_KD: what |= RPATCH_SETTINGS; break;
        case VPH_LIGHTS: what |= RPATCH_LIGHTS; break;
        case VPH_AUX: what |= RPATCH_LIGHTS | RPATCH_OBJECTS; break;
        case VPH_MATERIALS: what |= RPATCH_MATERIALS; break;
        case VPH_WORLD: what |= RPATCH_WORLD; break;
        case VPH_RAIN: what |= RPATCH_RAIN; break; // a new map of the rain refuses it (its cells: a new build)
        default: return VP_UPDATE_REBUILD; // geometry, hair, particles, simulations, the structural settings
        }
    }
    return what;
}

bool vp_hold_rebuild(bool interacting, double build_cost, double since_last_build_end) {
    if (!interacting || build_cost < 0.02) return false; // cheap scenes follow the drag at every frame
    double wait = 4.0 * build_cost > 0.25 ? 4.0 * build_cost : 0.25;
    return since_last_build_end < wait;
}
