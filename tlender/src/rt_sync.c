// Real-time engine: what in a scene changed since it was converted, on the CPU (rt_internal.h). The engine updates in
// place what a frame of animation or a light tweak changes (Lumen and MegaLights need a scene that moves without being
// built again): object transforms (their instances), deformations (their triangles made again from the mesh corners),
// lamps (their records and the CDF), hiding, deleting and adding objects. Everything else (materials, settings,
// particles, hair, volumes...) is in the structure hash: when it changes the scene is converted again.
#include "rt_internal.h"
#include "shgroup.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "collection.h"
#include "crowd.h"
#include "hair.h"
#include "light.h"
#include "modifier.h"
#include "modifier_types.h"
#include "particles.h"
#include "render_motion.h"
#include "volume_object.h"
#include "rain.h"
#include "sky.h"
#include "render_light.h"
#include "svm_compile.h"
#include "surface_layers.h"

#include "kernel/kernel_types.h"
#include "kernel/kernel_random.h"

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { // a word at a time (the per-face arrays of large meshes are hashed every frame)
        uint64_t w;
        memcpy(&w, p + i, sizeof w);
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static uint64_t fnv64(uint64_t h, uint64_t v) { return fnv(h, &v, sizeof v); }

static void kput_i(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int kget_i(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

void rt_rows_of(const Object* o, float rows[12]) {
    mat4 m = object_matrix(o);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) rows[r * 4 + c] = m.m[c * 4 + r];
}

// A node tree's values and links (not positions or selection).
static uint64_t tree_hash(uint64_t h, const NodeTree* t) {
    if (!t) return fnv64(h, 0x9e37);
    h = fnv(h, &t->node_count, sizeof t->node_count);
    h = fnv(h, &t->link_count, sizeof t->link_count);
    for (int n = 0; n < t->node_count; n++) {
        const Node* nd = &t->nodes[n];
        h = fnv(h, &nd->type, sizeof nd->type);
        h = fnv(h, nd->prop, sizeof nd->prop);
        h = fnv(h, nd->in, sizeof nd->in);
        h = fnv(h, nd->value, sizeof nd->value);
        h = fnv(h, &nd->ramp_count, sizeof nd->ramp_count);
        h = fnv(h, nd->ramp, sizeof nd->ramp);
        if (nd->image[0]) {
            h = fnv(h, nd->image, strlen(nd->image));
            const TlImage* im = node_type_uses_image(nd->type) ? image_cache_get(nd->image) : NULL;
            if (im) h = fnv(h, &im->revision, sizeof im->revision), h = fnv(h, &im->gpu_rev, sizeof im->gpu_rev);
        }
    }
    h = fnv(h, t->links, sizeof(NodeLink) * (size_t)t->link_count);
    uint64_t groups = shgroup_tree_key(t); // the node groups it uses
    return groups ? fnv(h, &groups, sizeof groups) : h;
}

// What each object is to the engine. Meshes go into the static level when what converting makes of them depends on
// more than their pose: hair surfaces, particle instances, grass, liquids and terrains, members of instanced
// collections (any empty instancing a collection: every mesh, to keep it simple).
void rt_object_kinds(const Scene* s, int* kind) {
    bool instancing = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        instancing = instancing || (o->type == OBJ_EMPTY && o->instance_type == OBJ_INSTANCE_COLLECTION);
        kind[i] = o->type == OBJ_LIGHT ? RTO_LIGHT
                  : (o->type == OBJ_HAIR || o->type == OBJ_VOLUME ||
                     (o->type == OBJ_EMPTY && o->instance_type == OBJ_INSTANCE_COLLECTION)) ? RTO_STATIC
                  : (o->type == OBJ_MESH || o->type == OBJ_CURVE) ? RTO_MESH
                  : RTO_OTHER;
    }
    bool all_static = getenv("TLENDER_RT_ALL_STATIC") != NULL; // (tests: one level for every mesh)
    for (int i = 0; i < s->object_count; i++) {
        if (kind[i] != RTO_MESH) continue;
        if (instancing || all_static || mods_find(s, i, MOD_GRASS) >= 0 || mods_find(s, i, MOD_LIQUID) >= 0 || mods_find(s, i, MOD_VOXEL_FLUID) >= 0 ||
            mods_find(s, i, MOD_GRANULAR_TERRAIN) >= 0)
            kind[i] = RTO_STATIC;
    }
    bool dyn_hair = getenv("TLENDER_RT_STATIC_HAIR") == NULL; // (tests, benches: the hair in the static level, as before)
    for (int i = 0; i < s->object_count; i++) { // strands: a level of their own with ribbons made on the GPU
        const Hair* hr = kind[i] == RTO_STATIC && s->objects[i].type == OBJ_HAIR ? object_hair_c(s, &s->objects[i]) : NULL;
        if (hr && dyn_hair && hr->kind == HAIR_STRANDS && !all_static && !instancing) kind[i] = RTO_HAIR;
    }
    for (int k = 0; k < s->object_count; k++) { // the surfaces of scattered instances and of the static level's strands
        const Object* q = &s->objects[k];
        const Hair* hr = q->type == OBJ_HAIR ? object_hair_c(s, q) : NULL;
        if (!hr || !hr->surface[0] || kind[k] == RTO_HAIR) continue; // strands follow their surface on the GPU
        for (int i = 0; i < s->object_count; i++)
            if (kind[i] == RTO_MESH && strncmp(hr->surface, s->objects[i].name, sizeof hr->surface) == 0) kind[i] = RTO_STATIC;
    }
    for (int p = 0; p < s->particles.count; p++) { // objects instanced by particles
        const ParticleSystem* sys = &s->particles.systems[p];
        if (sys->settings < 0 || sys->settings >= s->particles.settings_cap) continue;
        int objs[64], counts[64];
        int n = particles_instance_objects(s, &s->particles.settings[sys->settings], objs, counts, 64);
        for (int k = 0; k < n; k++)
            if (objs[k] >= 0 && objs[k] < s->object_count && kind[objs[k]] == RTO_MESH) kind[objs[k]] = RTO_STATIC;
    }
}

uint64_t rt_object_look(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &o->type, sizeof o->type);
    h = fnv(h, &o->mesh, sizeof o->mesh);
    h = fnv(h, o->color, sizeof o->color);
    h = fnv(h, &o->slot_count, sizeof o->slot_count);
    h = fnv(h, o->mat_slots, sizeof(int) * (size_t)o->slot_count);
    return h;
}

uint64_t rt_object_look_rest(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &o->type, sizeof o->type);
    h = fnv(h, o->color, sizeof o->color);
    h = fnv(h, &o->slot_count, sizeof o->slot_count);
    h = fnv(h, o->mat_slots, sizeof(int) * (size_t)o->slot_count);
    return h;
}

uint64_t rt_mesh_topology(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->vert_count, sizeof m->vert_count);
    h = fnv(h, &m->face_count, sizeof m->face_count);
    h = fnv(h, &m->loop_count, sizeof m->loop_count);
    h = fnv(h, &m->rvert_count, sizeof m->rvert_count);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    h = fnv(h, &m->normals_domain, sizeof m->normals_domain);
    h = fnv(h, &m->wn.on, sizeof m->wn.on);
    if (m->face_size) h = fnv(h, m->face_size, sizeof(uint32_t) * m->face_count);
    if (m->face_mat) h = fnv(h, m->face_mat, sizeof m->face_mat[0] * m->face_count);
    if (m->fflag) h = fnv(h, m->fflag, sizeof m->fflag[0] * m->face_count);
    if (m->uv) h = fnv(h, m->uv, sizeof m->uv[0] * (m->loop_count < 256 ? m->loop_count : 256));
    return h;
}

// The positions of a mesh, sampled (an edit that moves vertices without rebuilding the mesh).
static uint64_t position_sample(uint64_t h, const Mesh* m) {
    if (!m->co || !m->vert_count) return h;
    uint32_t n = m->vert_count, step = n > 64 ? n / 64 : 1;
    for (uint32_t v = 0; v < n; v += step) h = fnv(h, &m->co[v], sizeof m->co[v]);
    return fnv(h, &m->co[n - 1], sizeof m->co[n - 1]);
}

uint64_t rt_mesh_dkey(const Scene* s, const Object* o) {
    if (o->mesh < 0 || o->mesh >= s->mesh_cap) return 0;
    const Mesh* m = &s->meshes[o->mesh];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->revision, sizeof m->revision);
    h = fnv(h, &m->uv_revision, sizeof m->uv_revision);
    h = fnv(h, &m->shade_revision, sizeof m->shade_revision);
    h = fnv(h, &m->deform_on, sizeof m->deform_on);
    if (m->deform_on) h = fnv(h, &m->deform_serial, sizeof m->deform_serial);
    return position_sample(h, m);
}

uint64_t rt_lamp_config(const Object* o) {
    const LightSettings* lx = &o->lx;
    uint64_t h = 1469598103934665603ull;
    int cfg[9] = { lx->gobo, lx->ies, lx->ies_normalize, lx->receivers, lx->receivers_exclude,
                   lx->blockers, lx->blockers_exclude, lx->group, lx->portal && o->light_type == LIGHT_AREA };
    return fnv(h, cfg, sizeof cfg);
}

_Thread_local int rt_conv_plain;

uint64_t rt_structure_hash(const Scene* s, const int* kind) {
    uint64_t h = 1469598103934665603ull;
    RenderSettings rs = s->render;
    rs.exposure = 0.0f;
    rs.view_transform = 0;
    rs.look = 0;
    rs.gamma = 1.0f;
    memset(&rs.rt, 0, sizeof rs.rt);
    rs.rt.vt = s->render.rt.vt; // the virtual textures are made when converting
    rs.rt.vt_pool_mb = s->render.rt.vt_pool_mb;
    rs.motion_blur = 0; // read every frame (rt_vol.c): the fog, the motion blur
    memset(&rs.fog, 0, sizeof rs.fog);
    rs.mb_shutter = 0.0f;
    rs.mb_position = 0;
    memset(rs.mb_curve, 0, sizeof rs.mb_curve);
    rs.rt.nanite = s->render.rt.nanite; // the LOD hierarchy too (rt_lod.c)
    if (rt_conv_plain) rs.rt.vt = rs.rt.vt_pool_mb = rs.rt.nanite = 0; // a final render's view: neither (RtView.plain)
    rs.samples = 0;
    h = fnv(h, &rs, sizeof rs);
    h = fnv(h, &s->world.sampling, sizeof s->world.sampling);
    h = fnv(h, &s->world.map_resolution, sizeof s->world.map_resolution);
    h = tree_hash(h, s->world.tree);
    uint64_t sk[2] = { sky_scene_key(s), rain_structure_key(s) }; // the sky's sun object and clouds; the rain's block is rewritten in place (rt_dynamic.c)
    h = fnv(h, sk, sizeof sk);
    h = fnv(h, &s->material_count, sizeof s->material_count);
    for (int i = 0; i < s->material_count; i++) h = tree_hash(h, s->materials[i].tree);
    // Lighting files (gobos, IES) and light linking (the objects' light sets follow the collections)
    const SceneLighting* L = &s->lighting;
    h = fnv(h, &L->world_group, sizeof L->world_group);
    for (int i = 0; i < L->file_count; i++) h = fnv(h, L->files[i].path, strlen(L->files[i].path));
    bool linking = false, instancing = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_LIGHT && (o->lx.receivers || o->lx.blockers)) linking = true;
        if (o->type == OBJ_EMPTY && o->instance_type == OBJ_INSTANCE_COLLECTION) instancing = true;
    }
    if (linking || instancing) h = fnv(h, &s->colls.revision, sizeof s->colls.revision);
    // The Burn / Wet Layer objects (surface_layers.h): their attributes change every frame (converted again)
    for (int i = 0; i < s->object_count; i++)
        if (surface_layers_on(s, i)) {
            uint64_t lh = surface_layers_hash(s, i);
            h = fnv(h, &lh, sizeof lh);
            h = fnv(h, &s->frame_current, sizeof s->frame_current);
        }
    // S35: a final render sampling the shutter with "Simulations and instances" converts again at each sample's moment
    // when something of the scene moves by a velocity (particles, liquids, volumes)
    if (render_motion_subframe != 0.0f) {
        bool vel = s->particles.count > 0;
        for (int i = 0; !vel && i < s->object_count; i++)
            vel = s->objects[i].type == OBJ_VOLUME || mods_find(s, i, MOD_LIQUID) >= 0;
        if (vel) h = fnv(h, &render_motion_subframe, sizeof render_motion_subframe);
    }
    // Particles: the frame they show, their settings and states
    if (s->particles.count) h = fnv(h, &s->frame_current, sizeof s->frame_current);
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        h = fnv(h, sys, sizeof *sys);
        if (sys->settings >= 0 && sys->settings < s->particles.settings_cap)
            h = fnv(h, &s->particles.settings[sys->settings], sizeof(ParticleSettings));
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        if (rt) {
            h = fnv(h, &rt->key, sizeof rt->key);
            h = fnv(h, &rt->world_key, sizeof rt->world_key);
            h = fnv(h, &rt->frame, sizeof rt->frame);
        }
    }
    // Crowds (crowd.h): their agents are instances in the static level, made for the frame a crowd shows (its key: the
    // crowd, the frame shown, its colors and pose caches)
    uint64_t crowd_key = crowd_display_key(s);
    h = fnv(h, &crowd_key, sizeof crowd_key);
    // The static level's objects, everything about them
    for (int i = 0; i < s->object_count; i++) {
        if (kind[i] != RTO_STATIC) continue;
        const Object* o = &s->objects[i];
        h = fnv(h, o->name, strlen(o->name));
        h = fnv64(h, rt_object_look(s, i));
        float rows[12];
        rt_rows_of(o, rows);
        h = fnv(h, rows, sizeof rows);
        bool r = object_renders(o);
        h = fnv(h, &r, sizeof r);
        if (o->type == OBJ_VOLUME) { // S11: its fire lights are made by the conversion
            const VolumeData* vd = object_volume_c(s, o);
            if (vd) {
                h = fnv(h, &vd->smoke.fire_light, sizeof vd->smoke.fire_light);
                h = fnv(h, &vd->smoke.fire_light_count, sizeof vd->smoke.fire_light_count);
            }
        }
        h = fnv(h, &o->instance_collection, sizeof o->instance_collection);
        h = fnv64(h, rt_mesh_dkey(s, o));
        const Hair* hr = object_hair_c(s, o);
        if (hr) {
            const HairGuideTable* gt = hair_runtime_guides(hr->rt);
            h = fnv(h, &hr->revision, sizeof hr->revision);
            h = fnv(h, &hr->guide_revision, sizeof hr->guide_revision);
            if (gt) h = fnv(h, &gt->serial, sizeof gt->serial);
        }
        if (o->type == OBJ_VOLUME || o->mesh < 0 || mods_find(s, i, MOD_GRASS) >= 0)
            h = fnv(h, &s->frame_current, sizeof s->frame_current); // simulations, wind
    }
    // The strands with a level of their own: what changes their triangles' count, materials or records (their shapes,
    // the surface's deformation and the camera are made again on the GPU)
    for (int i = 0; i < s->object_count; i++) {
        if (kind[i] != RTO_HAIR) continue;
        const Object* o = &s->objects[i];
        const Hair* hr = object_hair_c(s, o);
        h = fnv(h, o->name, strlen(o->name));
        h = fnv64(h, rt_object_look(s, i));
        bool r = object_renders(o);
        h = fnv(h, &r, sizeof r);
        if (!hr) continue;
        uint32_t n = hair_viewport_strands_all(hr);
        h = fnv(h, &hr->revision, sizeof hr->revision);
        h = fnv(h, &n, sizeof n);
        h = fnv(h, &hr->segments_view, sizeof hr->segments_view);
        h = fnv(h, &hr->display_fraction, sizeof hr->display_fraction);
        h = fnv(h, &hr->mat_mode, sizeof hr->mat_mode);
        h = fnv(h, hr->surface, strlen(hr->surface));
    }
    return h;
}

// --- Triangles of a mesh object (render.c's emit_mesh) ----------------------------------------------------------

typedef struct EmitOut {
    float* verts;
    float* attr;
    uint32_t* corners;
    uint32_t cap, n;
} EmitOut;

// Walks the triangles converting makes of mesh m at `model`: out may only count (verts NULL).
static int walk_triangles(const Scene* s, int i, const Mesh* m, mat4 model, int kobj, const float* kf, int mat_off,
                          int nmat_scene, int default_mat, EmitOut* out) {
    const Object* o = &s->objects[i];
    mat4 inv, normal_m;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) normal_m.m[c * 4 + r] = inv.m[r * 4 + c];
    bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->rvert_count == m->loop_count;
    bool custom = m->wn.on && m->rvert_count == m->loop_count;
    for (uint32_t fi = 0, rb = 0; fi < m->face_count; rb += m->face_size[fi], fi++) {
        uint32_t fs = m->face_start[fi], n = m->face_size[fi];
        if (n < 3) continue;
        bool face_smooth = custom || (smooth && mesh_face_smooth(m, fi));
        int kmat = -1;
        if (out->verts) {
            kmat = object_material(o, m->face_mat ? m->face_mat[fi] : 0);
            if (kmat < 0 || kmat >= nmat_scene) kmat = default_mat;
            else if (kget_i(kf + mat_off + kmat * KMAT_SIZE, KMAT_FLAGS) & KMAT_FLAG_EMISSIVE) return -1; // a light
        }
        vec3 fn = v3_norm(mat4_mul_dir(normal_m, mesh_face_normal(m, fi)));
        uint32_t small[3 * 62], *tris = n <= 64 ? small : malloc(sizeof *tris * 3 * (n - 2));
        if (!tris) return -1;
        mesh_face_triangles(m, fi, fs, tris);
        for (uint32_t k = 0; k + 2 < n; k++) {
            uint32_t corner[3] = { tris[3 * k], tris[3 * k + 1], tris[3 * k + 2] };
            vec3 p[3];
            for (int c = 0; c < 3; c++) p[c] = mat4_mul_point(model, m->co[m->loops[corner[c]]]);
            if (v3_len(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]))) < 1e-14f) continue; // degenerate
            if (out->n >= out->cap) {
                if (tris != small) free(tris);
                return -1;
            }
            uint32_t ti = out->n++;
            if (out->corners)
                for (int c = 0; c < 3; c++) out->corners[ti * 3 + c] = rb + (corner[c] - fs);
            if (!out->verts) continue;
            float* pv = out->verts + (size_t)ti * 9;
            float* a = out->attr + (size_t)ti * RENDER_TRI_ATTR;
            memset(a, 0, sizeof(float) * RENDER_TRI_ATTR);
            for (int c = 0; c < 3; c++) {
                pv[c * 3] = p[c].x, pv[c * 3 + 1] = p[c].y, pv[c * 3 + 2] = p[c].z;
                const float* cn = m->rverts[rb + (corner[c] - fs)].nrm;
                vec3 nn = face_smooth ? v3_norm(mat4_mul_dir(normal_m, v3(cn[0], cn[1], cn[2]))) : fn;
                a[c * 3] = nn.x, a[c * 3 + 1] = nn.y, a[c * 3 + 2] = nn.z;
                a[9 + c * 2] = m->uv ? m->uv[corner[c]][0] : 0.0f;
                a[10 + c * 2] = m->uv ? m->uv[corner[c]][1] : 0.0f;
            }
            kput_i(a, 15, kmat);
            kput_i(a, 16, kobj);
            kput_i(a, 17, -1);
        }
        if (tris != small) free(tris);
    }
    return (int)out->n;
}

bool rt_tri_corners(const Scene* s, int i, const Mesh* m, uint32_t count, uint32_t* out) {
    EmitOut e = { NULL, NULL, out, count, 0 };
    int n = walk_triangles(s, i, m, object_matrix(&s->objects[i]), 0, NULL, 0, 0, 0, &e);
    return n == (int)count;
}

int rt_emit_object(const Scene* s, int i, int kobj, const float* kf, int mat_off, int nmat_scene, int default_mat, float* verts,
                   float* attr, uint32_t* corners, uint32_t cap) {
    const Object* o = &s->objects[i];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->face_count) return 0;
    EmitOut e = { verts, attr, corners, cap, 0 };
    return walk_triangles(s, i, m, object_matrix(o), kobj, kf, mat_off, nmat_scene, default_mat, &e);
}

void rt_object_record(const Scene* s, int i, int k, float* g) {
    const Object* o = &s->objects[i];
    memset(g, 0, sizeof(float) * KOBJ_SIZE);
    mat4 model = object_matrix(o), inv;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) {
            g[KOBJ_TFM + r * 4 + c] = model.m[c * 4 + r];
            g[KOBJ_ITFM + r * 4 + c] = inv.m[c * 4 + r];
        }
    g[KOBJ_COLOR] = o->color[0];
    g[KOBJ_COLOR + 1] = o->color[1];
    g[KOBJ_COLOR + 2] = o->color[2];
    g[KOBJ_RANDOM] = (float)(hash_u32((kuint)k * 2654435761u + 17u) >> 8) * (1.0f / 16777216.0f);
    const Mesh* m = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
    vec3 bmin = v3(0, 0, 0), ext = v3(1, 1, 1);
    if (m) {
        bmin = m->bmin;
        ext = v3_sub(m->bmax, m->bmin);
    }
    float sc[3] = { ext.x > 1e-8f ? 1.0f / ext.x : 1.0f, ext.y > 1e-8f ? 1.0f / ext.y : 1.0f, ext.z > 1e-8f ? 1.0f / ext.z : 1.0f };
    float bm[3] = { bmin.x, bmin.y, bmin.z };
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) g[KOBJ_GENERATED + r * 4 + c] = inv.m[c * 4 + r] * sc[r];
        g[KOBJ_GENERATED + r * 4 + 3] = (inv.m[12 + r] - bm[r]) * sc[r];
    }
    kput_i(g, KOBJ_GRIDS, -1);
    // Its light sets (A5): set 0 without linking (every mask has it); with some light linked, the sets the scene gives
    // it now (a change of the collections converts the scene again: rt_structure_hash)
    int lset = 0, sset = 0;
    bool linking = false;
    for (int q = 0; q < s->object_count && !linking; q++)
        linking = s->objects[q].type == OBJ_LIGHT && (s->objects[q].lx.receivers || s->objects[q].lx.blockers);
    LightLinkSets ls;
    if (linking && lighting_link_sets(s, &ls)) {
        lset = ls.light_set[i];
        sset = ls.shadow_set[i];
        lighting_link_sets_free(&ls);
    }
    kput_i(g, KOBJ_LIGHT_SET, lset);
    kput_i(g, KOBJ_SHADOW_SET, sset);
}

// --- Lamps ---------------------------------------------------------------------------------------------------

static int gobo_any(void* user, const char* path, int kind) {
    (void)user, (void)path, (void)kind;
    return 0; // the image converted for it is kept (rt_lights_update)
}

static RtObj* find_obj(RtCpuScene* c, const char* name, int kind) {
    for (int k = 0; k < c->obj_cap; k++)
        if (c->obj[k].kind == kind && c->obj[k].name[0] && strcmp(c->obj[k].name, name) == 0) return &c->obj[k];
    return NULL;
}

// Why the lights need a conversion (TLENDER_RT_SYNC_DEBUG=1 prints the line of rt_sync.c). Always false.
static bool lights_why(int line) {
    if (getenv("TLENDER_RT_SYNC_DEBUG")) printf("  [rt_lights_update: conversão pela linha %d de rt_sync.c]\n", line);
    return false;
}

bool rt_lights_update(const Scene* s, RtCpuScene* c, float* kd, bool* changed) {
    *changed = false;
    RenderLights rl;
    if (!render_lights_prepare(s, false, &rl, gobo_any, NULL)) return lights_why(__LINE__);
    int nl = rl.nlamps;
    float* tmp = calloc((size_t)(nl ? nl : 1) * KL_SIZE + (size_t)nl + 1, sizeof(float));
    bool* seen = calloc((size_t)(c->lamp_cap ? c->lamp_cap : 1), sizeof(bool));
    bool ok = tmp && seen;
    float kdc[KD_SIZE];
    memcpy(kdc, kd, sizeof kdc);
    double psum = 0.0;
    if (ok)
        render_lights_write_lamps(s, &rl, tmp, kdc, 0, (uint32_t)nl * KL_SIZE, 0,
                                  v3(kd[KD_WORLD], kd[KD_WORLD + 1], kd[KD_WORLD + 2]), c->scene_r2, &psum);
    for (int i = 0, li = 0; ok && i < s->object_count; i++) {
        if (!render_light_included(s, &rl, i)) continue;
        const Object* o = &s->objects[i];
        const float* rec = tmp + (size_t)li * KL_SIZE;
        float w = tmp[(size_t)nl * KL_SIZE + li];
        li++;
        RtObj* ob = find_obj(c, o->name, RTO_LIGHT);
        uint64_t cfg = rt_lamp_config(o);
        if (ob && ob->lamp >= 0 && ob->lamp_cfg != cfg) ok = lights_why(__LINE__); // a gobo, IES or linking changed: convert again
        if (!ob || ob->lamp < 0) { // a new light: a free slot, when it needs nothing converted
            if (o->lx.gobo || o->lx.ies || o->lx.receivers || o->lx.blockers) {
                ok = lights_why(__LINE__);
                break;
            }
            if (!ob) {
                for (int k = 0; k < c->obj_cap && !ob; k++)
                    if (!c->obj[k].name[0] && c->obj[k].kind == RTO_OTHER) ob = &c->obj[k];
                if (!ob) {
                    ok = lights_why(__LINE__);
                    break;
                }
                memset(ob, 0, sizeof *ob);
                snprintf(ob->name, sizeof ob->name, "%s", o->name);
                ob->type = OBJ_LIGHT;
                ob->kind = RTO_LIGHT;
                ob->block = -1;
                ob->lamp = -1;
            }
            for (int k = 0; k < c->lamp_cap && ob->lamp < 0; k++) {
                bool used = false;
                for (int q = 0; q < c->obj_cap && !used; q++) used = c->obj[q].kind == RTO_LIGHT && c->obj[q].lamp == k;
                if (!used) ob->lamp = k;
            }
            if (ob->lamp < 0) {
                ok = lights_why(__LINE__);
                break;
            }
            ob->lamp_cfg = cfg;
        }
        if (!ok) break;
        float* dst = c->kf + c->light_off + (size_t)ob->lamp * KL_SIZE;
        float nrec[KL_SIZE];
        memcpy(nrec, rec, sizeof nrec);
        kput_i(nrec, KL_GOBO, kget_i(dst, KL_GOBO)); // the converted image and table
        kput_i(nrec, KL_IES, kget_i(dst, KL_IES));
        if (memcmp(nrec, dst, sizeof nrec) != 0 || c->lw[ob->lamp] != w) *changed = true;
        memcpy(dst, nrec, sizeof nrec);
        c->lw[ob->lamp] = w;
        seen[ob->lamp] = true;
    }
    if (ok) { // the loops over the lamps stop after the last slot in use
        c->lamp_end = 0;
        for (int k = 0; k < c->lamp_cap; k++)
            if (seen[k]) c->lamp_end = k + 1;
    }
    // S11: the fire's lights (made by the conversion, rt_scene.c) in the lowest lamp slots no scene light uses
    for (int q = 0; ok && q < c->nfire; q++) {
        int slot = -1;
        for (int k = 0; k < c->lamp_cap && slot < 0; k++) {
            if (seen[k]) continue;
            bool used = false;
            for (int j = 0; j < c->obj_cap && !used; j++) used = c->obj[j].kind == RTO_LIGHT && c->obj[j].name[0] && c->obj[j].lamp == k;
            if (!used) slot = k;
        }
        if (slot < 0) break; // no room: the rest stay out
        const FireLight* fl = &c->fire[q];
        float rec[KL_SIZE];
        memset(rec, 0, sizeof rec);
        kput_i(rec, KL_TYPE, KLIGHT_POINT);
        rec[KL_POS] = fl->pos.x, rec[KL_POS + 1] = fl->pos.y, rec[KL_POS + 2] = fl->pos.z;
        rec[KL_DIR + 2] = -1.0f;
        rec[KL_STRENGTH] = fl->intensity.x, rec[KL_STRENGTH + 1] = fl->intensity.y, rec[KL_STRENGTH + 2] = fl->intensity.z;
        rec[KL_RADIUS] = fl->radius;
        rec[KL_AXIS_U] = 1.0f, rec[KL_AXIS_V + 1] = 1.0f;
        kput_i(rec, KL_GROUP, -1);
        kput_i(rec, KL_LINK, -1);
        kput_i(rec, KL_SHADOW_LINK, -1);
        kput_i(rec, KL_IES, -1);
        kput_i(rec, KL_GOBO, -1);
        rec[KL_GOBO_SCALE] = 1.0f;
        float w = (0.2126f * fl->intensity.x + 0.7152f * fl->intensity.y + 0.0722f * fl->intensity.z) * 4.0f * TL_PI;
        float* dst = c->kf + c->light_off + (size_t)slot * KL_SIZE;
        if (memcmp(rec, dst, sizeof rec) != 0 || c->lw[slot] != w) *changed = true;
        memcpy(dst, rec, sizeof rec);
        c->lw[slot] = w;
        seen[slot] = true;
        if (slot + 1 > c->lamp_end) c->lamp_end = slot + 1;
    }
    for (int k = 0; ok && k < c->lamp_cap; k++) { // lights gone or out of the render: dark, never picked
        if (seen[k]) continue;
        float* dst = c->kf + c->light_off + (size_t)k * KL_SIZE;
        if (dst[KL_STRENGTH] != 0.0f || dst[KL_STRENGTH + 1] != 0.0f || dst[KL_STRENGTH + 2] != 0.0f || c->lw[k] != 0.0f)
            *changed = true;
        dst[KL_STRENGTH] = dst[KL_STRENGTH + 1] = dst[KL_STRENGTH + 2] = 0.0f;
        c->lw[k] = 0.0f;
    }
    if (ok) { // the flags of the lighting only grow (a light that stops using a feature costs nothing)
        int f = kget_i(kd, KD_FLAGS) | (kget_i(kdc, KD_FLAGS) & (KD_FLAG_LAMPS | KD_FLAG_LIGHT_EXTRA | KD_FLAG_PORTALS));
        if (f != kget_i(kd, KD_FLAGS)) *changed = true;
        kput_i(kd, KD_FLAGS, f);
    }
    free(tmp);
    free(seen);
    render_lights_free(&rl);
    return ok;
}

void rt_lights_cdf(RtCpuScene* c, const bool* obj_hidden) {
    float* cdf = c->kf + c->cdf_off;
    double total = 0.0;
    for (int k = 0; k < c->nlights; k++) {
        int ob = c->lt_obj ? c->lt_obj[k] : -1;
        bool hid = ob >= 0 && obj_hidden && obj_hidden[ob];
        total += hid ? 0.0 : (double)c->lw[k];
    }
    double acc = 0.0;
    for (int k = 0; k < c->nlights; k++) {
        int ob = c->lt_obj ? c->lt_obj[k] : -1;
        bool hid = ob >= 0 && obj_hidden && obj_hidden[ob];
        cdf[k] = (float)(total > 0.0 ? acc / total : (double)k / c->nlights);
        acc += hid ? 0.0 : (double)c->lw[k];
    }
    cdf[c->nlights] = 1.0f;
}
