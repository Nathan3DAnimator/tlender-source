// Hair in the path tracer (hair_render.h).
#include "hair_render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair_shade.h"
#include "kernel/kernel_types.h"
#include "platform.h"
#include "scene.h"

// The side normals lean this much toward the camera: interpolated across the ribbon they pass through the view
// direction in the middle, like a cylinder's.
#define RIBBON_LEAN 0.5f
#define MIN_RADIUS 1e-6f

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh >= 0 && strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static float avg_scale(mat4 m) {
    vec3 sx = v3(m.m[0], m.m[1], m.m[2]), sy = v3(m.m[4], m.m[5], m.m[6]), sz = v3(m.m[8], m.m[9], m.m[10]);
    return (v3_len(sx) + v3_len(sy) + v3_len(sz)) / 3.0f;
}

bool hair_render_viewport;

// The strands' info records (KINFO_HAIR_*) and, in the surface material mode, the face slot of each root.
static void strand_records(const Scene* s, const Hair* h, const Mesh* rest, HairRenderObj* r) {
    uint32_t n = r->strands;
    r->info = calloc((size_t)n * KINFO_HAIR_SIZE + 1, sizeof(float));
    if (!r->info) return;
    r->mat_mode = h->mat_mode;
    r->surface = hair_surface_object(s, h);
    mat4 model = object_matrix(&s->objects[r->object]), inv, nm;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    for (int a = 0; a < 4; a++)
        for (int b = 0; b < 4; b++) nm.m[b * 4 + a] = inv.m[a * 4 + b];
    float scale = avg_scale(model);
    HairRoots roots;
    HairShade sh;
    memset(&sh, 0, sizeof sh);
    bool have_roots = hair_strand_roots(h, hair_render_viewport, &roots) && roots.count == n;
    bool have_shade = have_roots && hair_shade_build(s, h, &roots, true, &sh);
    if (have_roots && h->mat_mode == HAIR_MAT_SURFACE) r->slot = calloc(n ? n : 1, 1);
    int np = r->segs + 1;
    for (uint32_t i = 0; i < n; i++) {
        float* rec = r->info + (size_t)i * KINFO_HAIR_SIZE;
        const vec3* p = r->pts + (size_t)i * np;
        float len = 0.0f;
        for (int k = 0; k + 1 < np; k++) len += v3_len(v3_sub(p[k + 1], p[k]));
        rec[KINFO_HAIR_RANDOM] = hair_strand_random(have_roots ? roots.seed[i] : i * 2654435761u);
        rec[KINFO_HAIR_LENGTH] = len * scale;
        rec[KINFO_HAIR_RADIUS_ROOT] = r->radius ? r->radius[(size_t)i * np] * scale : 0.0f;
        rec[KINFO_HAIR_RADIUS_TIP] = r->radius ? r->radius[(size_t)i * np + np - 1] * scale : 0.0f;
        vec3 n0 = v3(0, 0, 1);
        if (have_roots && roots.tri[i] < rest->tri_count) {
            vec3 nrm;
            float uv[2];
            hair_surface_point(rest, roots.tri[i], roots.bary[i], &nrm, uv);
            rec[KINFO_HAIR_ROOT_UV] = uv[0];
            rec[KINFO_HAIR_ROOT_UV + 1] = uv[1];
            n0 = nrm;
            if (r->slot) {
                uint32_t fi = rest->tri_face ? rest->tri_face[roots.tri[i]] : 0;
                int slot = rest->face_mat && fi < rest->face_count ? rest->face_mat[fi] : 0;
                r->slot[i] = (uint8_t)(slot < 0 ? 0 : (slot > 255 ? 255 : slot));
            }
        }
        // The curve's normal across the root: perpendicular to the strand and to the surface normal (what Blender's
        // minimum twist starts from on a strand lying on its surface); along the normal, any perpendicular
        vec3 wt = v3_norm(mat4_mul_dir(model, v3_sub(p[np > 1 ? 1 : 0], p[0])));
        vec3 wn = v3_cross(wt, v3_norm(mat4_mul_dir(nm, n0)));
        if (v3_dot(wn, wn) < 1e-6f) wn = v3_cross(wt, fabsf(wt.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0));
        wn = v3_norm(wn);
        rec[KINFO_HAIR_CURVE_NORMAL] = wn.x, rec[KINFO_HAIR_CURVE_NORMAL + 1] = wn.y, rec[KINFO_HAIR_CURVE_NORMAL + 2] = wn.z;
        const float* c = have_shade ? sh.color + (size_t)i * 3 : h->color;
        rec[KINFO_HAIR_SURFACE_COLOR] = c[0], rec[KINFO_HAIR_SURFACE_COLOR + 1] = c[1], rec[KINFO_HAIR_SURFACE_COLOR + 2] = c[2];
    }
    hair_shade_clear(&sh);
    if (have_roots) hair_roots_free(&roots);
}

bool hair_render_begin(const Scene* s, HairRender* hr) {
    memset(hr, 0, sizeof *hr);
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_HAIR && object_renders(&s->objects[i])) n++;
    if (!n) return true;
    hr->o = calloc((size_t)n, sizeof *hr->o);
    if (!hr->o) return false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_HAIR || !object_renders(o)) continue;
        Hair* h = (Hair*)object_hair_c(s, o);
        const vec3* def = NULL;
        const Mesh* rest = h ? hair_rest_mesh(s, h, &def, NULL) : NULL;
        if (!rest || !hair_runtime(h, rest)) continue;
        HairRenderObj* r = &hr->o[hr->count++];
        r->object = i;
        if (h->kind == HAIR_STRANDS) {
            int segs = hair_render_viewport ? h->segments_view : h->segments_render; // the viewport's strands in the Rendered view
            r->segs = segs < 1 ? 1 : (segs > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : segs);
            r->strands = hair_eval_strands(h, rest, def, r->segs, hair_render_viewport, !hair_render_viewport, &r->pts, &r->radius);
            r->tris = r->strands * (uint32_t)r->segs * 2u;
            if (r->strands) strand_records(s, h, rest, r);
            if (!r->info) r->strands = r->tris = 0; // without memory for the records: no strands
            hr->info_floats += r->strands * KINFO_HAIR_SIZE;
        } else {
            r->inst = hair_eval_instances(h, rest, def, hair_render_viewport, &r->mats, r->obj_start);
            for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) {
                r->src[k] = k < h->inst_count ? find_object(s, h->inst_objects[k]) : -1;
                if (r->src[k] < 0) continue;
                const Mesh* m = object_eval_mesh(s, &s->objects[r->src[k]]);
                r->tris += (r->obj_start[k + 1] - r->obj_start[k]) * (m ? m->tri_count : 0);
            }
        }
        hr->tris += r->tris;
    }
    return true;
}

void hair_render_free(HairRender* hr) {
    for (int i = 0; i < hr->count; i++) {
        free(hr->o[i].pts);
        free(hr->o[i].radius);
        free(hr->o[i].mats);
        free(hr->o[i].info);
        free(hr->o[i].slot);
    }
    free(hr->o);
    memset(hr, 0, sizeof *hr);
}

static inline void put3(float* f, vec3 v) { f[0] = v.x, f[1] = v.y, f[2] = v.z; }
static inline void put_int(float* f, int v) { memcpy(f, &v, sizeof v); }

typedef struct EmitJob {
    const HairRenderObj* r;
    const RenderCamera* cam;
    mat4 model, normal_m;
    float scale;          // the object's average scale (radius in the world)
    float* verts;
    float* attr;
    uint32_t first;
    int kmat, object;
    int slot_kmat[256];   // HAIR_MAT_SURFACE: the material of each surface slot
    // instances
    const Mesh* src_mesh[HAIR_MAX_INSTANCE_OBJECTS];
    int* src_kmat[HAIR_MAX_INSTANCE_OBJECTS]; // per material slot of the source (its face slots)
    int src_slots[HAIR_MAX_INSTANCE_OBJECTS];
    uint32_t tri_base[HAIR_MAX_INSTANCE_OBJECTS]; // first triangle of each group
} EmitJob;

#define STRAND_CHUNK 2048

static void emit_strands(void* arg, int chunk) {
    EmitJob* j = arg;
    const HairRenderObj* r = j->r;
    uint32_t s0 = (uint32_t)chunk * STRAND_CHUNK, s1 = s0 + STRAND_CHUNK < r->strands ? s0 + STRAND_CHUNK : r->strands;
    int np = r->segs + 1;
    vec3 wp[HAIR_MAX_SEGMENTS + 1], side[HAIR_MAX_SEGMENTS + 1], view[HAIR_MAX_SEGMENTS + 1];
    float rad[HAIR_MAX_SEGMENTS + 1];
    for (uint32_t s = s0; s < s1; s++) {
        const vec3* p = r->pts + (size_t)s * np;
        for (int k = 0; k < np; k++) {
            wp[k] = mat4_mul_point(j->model, p[k]);
            float rr = r->radius[(size_t)s * np + k] * j->scale;
            rad[k] = rr > MIN_RADIUS ? rr : MIN_RADIUS;
        }
        for (int k = 0; k < np; k++) {
            vec3 t = v3_sub(wp[k < np - 1 ? k + 1 : k], wp[k > 0 ? k - 1 : k]);
            vec3 v = j->cam->ortho ? v3_scale(j->cam->fwd, -1.0f) : v3_sub(j->cam->pos, wp[k]);
            v = v3_norm(v);
            vec3 sd = v3_cross(t, v);
            if (v3_dot(sd, sd) < 1e-24f) sd = v3_cross(t, fabsf(t.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0));
            side[k] = v3_norm(sd);
            view[k] = v;
        }
        int kmat = r->slot ? j->slot_kmat[r->slot[s]] : j->kmat;
        uint32_t ti = j->first + (uint32_t)(s * r->segs * 2);
        for (int k = 0; k < r->segs; k++) {
            vec3 a0 = v3_sub(wp[k], v3_scale(side[k], rad[k])), a1 = v3_add(wp[k], v3_scale(side[k], rad[k]));
            vec3 b0 = v3_sub(wp[k + 1], v3_scale(side[k + 1], rad[k + 1])), b1 = v3_add(wp[k + 1], v3_scale(side[k + 1], rad[k + 1]));
            vec3 na0 = v3_norm(v3_add(v3_scale(side[k], -1.0f), v3_scale(view[k], RIBBON_LEAN)));
            vec3 na1 = v3_norm(v3_add(side[k], v3_scale(view[k], RIBBON_LEAN)));
            vec3 nb0 = v3_norm(v3_add(v3_scale(side[k + 1], -1.0f), v3_scale(view[k + 1], RIBBON_LEAN)));
            vec3 nb1 = v3_norm(v3_add(side[k + 1], v3_scale(view[k + 1], RIBBON_LEAN)));
            float ta = (float)k / (float)r->segs, tb = (float)(k + 1) / (float)r->segs;
            vec3 tp[2][3] = { { a0, a1, b1 }, { a0, b1, b0 } };
            vec3 tn[2][3] = { { na0, na1, nb1 }, { na0, nb1, nb0 } };
            float tuv[2][3][2] = { { { 0, ta }, { 1, ta }, { 1, tb } }, { { 0, ta }, { 1, tb }, { 0, tb } } };
            for (int q = 0; q < 2; q++, ti++) {
                float* pv = j->verts + (size_t)ti * 9;
                float* at = j->attr + (size_t)ti * RENDER_TRI_ATTR;
                for (int c = 0; c < 3; c++) {
                    put3(pv + 3 * c, tp[q][c]);
                    put3(at + 3 * c, tn[q][c]);
                    at[9 + 2 * c] = tuv[q][c][0];
                    at[10 + 2 * c] = tuv[q][c][1];
                }
                put_int(at + 15, kmat);
                put_int(at + 16, j->object);
                put_int(at + 17, -1);
                put_int(at + 18, (int)(r->info_first + s * KINFO_HAIR_SIZE));
                put_int(at + 19, KPRIM_HAIR);
            }
        }
    }
}

#define INST_CHUNK 256

static void emit_instances(void* arg, int chunk) {
    EmitJob* j = arg;
    const HairRenderObj* r = j->r;
    uint32_t i0 = (uint32_t)chunk * INST_CHUNK, i1 = i0 + INST_CHUNK < r->inst ? i0 + INST_CHUNK : r->inst;
    for (uint32_t i = i0; i < i1; i++) {
        int k = 0;
        while (k < HAIR_MAX_INSTANCE_OBJECTS - 1 && i >= r->obj_start[k + 1]) k++;
        const Mesh* m = j->src_mesh[k];
        if (!m) continue;
        const float* x = r->mats + (size_t)i * 12;
        mat4 im = mat4_identity();
        for (int row = 0; row < 3; row++)
            for (int c = 0; c < 4; c++) im.m[c * 4 + row] = x[row * 4 + c];
        mat4 world = mat4_mul(j->model, im), inv, nm;
        if (!mat4_inverse(world, &inv)) inv = mat4_identity();
        for (int a = 0; a < 4; a++)
            for (int b = 0; b < 4; b++) nm.m[b * 4 + a] = inv.m[a * 4 + b];
        uint32_t ti = j->tri_base[k] + (i - r->obj_start[k]) * m->tri_count;
        for (uint32_t t = 0; t < m->tri_count; t++, ti++) {
            float* pv = j->verts + (size_t)ti * 9;
            float* at = j->attr + (size_t)ti * RENDER_TRI_ATTR;
            uint32_t f = m->tri_face ? m->tri_face[t] : 0;
            bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->rvert_count == m->loop_count && mesh_face_smooth(m, f);
            vec3 fn = v3_norm(mat4_mul_dir(nm, mesh_face_normal(m, f)));
            for (int c = 0; c < 3; c++) {
                uint32_t loop = m->rindices[3 * t + c];
                put3(pv + 3 * c, mat4_mul_point(world, m->co[m->loops[loop]]));
                const float* cn = m->rverts[loop].nrm;
                put3(at + 3 * c, smooth ? v3_norm(mat4_mul_dir(nm, v3(cn[0], cn[1], cn[2]))) : fn);
                at[9 + 2 * c] = m->uv ? m->uv[loop][0] : 0.0f;
                at[10 + 2 * c] = m->uv ? m->uv[loop][1] : 0.0f;
            }
            int slot = m->face_mat ? m->face_mat[f] : 0;
            int ns = j->src_slots[k];
            put_int(at + 15, j->src_kmat[k][slot < ns ? slot : (ns ? ns - 1 : 0)]);
            put_int(at + 16, j->object);
            put_int(at + 17, -1);
        }
    }
}

void hair_render_emit(const Scene* s, const HairRender* hr, int k, const RenderCamera* cam, float* verts, float* attr,
                      uint32_t first, HairRenderMaterial material, void* user) {
    const HairRenderObj* r = &hr->o[k];
    EmitJob j;
    memset(&j, 0, sizeof j);
    j.r = r;
    j.cam = cam;
    j.model = object_matrix(&s->objects[r->object]);
    j.verts = verts;
    j.attr = attr;
    j.first = first;
    j.object = r->object;
    vec3 sx = v3(j.model.m[0], j.model.m[1], j.model.m[2]), sy = v3(j.model.m[4], j.model.m[5], j.model.m[6]),
         sz = v3(j.model.m[8], j.model.m[9], j.model.m[10]);
    j.scale = (v3_len(sx) + v3_len(sy) + v3_len(sz)) / 3.0f;
    if (r->strands) {
        j.kmat = material(user, r->object, 0, r->mat_mode == HAIR_MAT_SURFACE_COLOR);
        if (r->slot && r->surface >= 0) { // the surface's material of each slot its roots use
            bool used[256] = { 0 };
            for (uint32_t i = 0; i < r->strands; i++) used[r->slot[i]] = true;
            for (int k = 0; k < 256; k++) j.slot_kmat[k] = used[k] ? material(user, r->surface, k, false) : j.kmat;
        }
        tl_parallel_for((int)((r->strands + STRAND_CHUNK - 1) / STRAND_CHUNK), emit_strands, &j);
        return;
    }
    if (!r->inst) return;
    uint32_t base = first;
    int* slots_mem[HAIR_MAX_INSTANCE_OBJECTS] = { 0 };
    for (int g = 0; g < HAIR_MAX_INSTANCE_OBJECTS; g++) {
        j.tri_base[g] = base;
        if (r->src[g] < 0) continue;
        const Object* so = &s->objects[r->src[g]];
        const Mesh* m = object_eval_mesh(s, so);
        if (!m) continue;
        j.src_mesh[g] = m;
        int ns = so->slot_count > 0 ? so->slot_count : 1;
        slots_mem[g] = malloc(sizeof(int) * (size_t)ns);
        if (!slots_mem[g]) {
            j.src_mesh[g] = NULL;
            continue;
        }
        for (int q = 0; q < ns; q++) slots_mem[g][q] = material(user, r->src[g], q, false);
        j.src_kmat[g] = slots_mem[g];
        j.src_slots[g] = ns;
        base += (r->obj_start[g + 1] - r->obj_start[g]) * m->tri_count;
    }
    tl_parallel_for((int)((r->inst + INST_CHUNK - 1) / INST_CHUNK), emit_instances, &j);
    for (int g = 0; g < HAIR_MAX_INSTANCE_OBJECTS; g++) free(slots_mem[g]);
}
