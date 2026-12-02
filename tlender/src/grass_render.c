// Grass in the path tracer (grass_render.h).
#include "grass_render.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_svm_types.h"
#include "kernel/kernel_types.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "platform.h"
#include "scene.h"

typedef struct GkCtx {
    const float* params;
    const float* wind;
    const uint32_t* trample;
} GkCtx;
#define KG_ARG_GK const GkCtx* gk,
#define GK_PASS_GK gk,
#define GK_PARAM(i) (gk->params[i])
#define GK_WIND(i) (gk->wind[i])
#define GK_TRAMPLE(i) (gk->trample[i])
#include "grass_kernel.h"



static void put3(float* f, int at, vec3 v) { f[at] = v.x, f[at + 1] = v.y, f[at + 2] = v.z; }
static void put_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }

// The per blade cut and width of a root at the view (the shader's)
static float blade_lod(const GrassField* f, const GrassRenderField* rf, const float* r, vec3 eye, float lod_mult) {
    vec3 w = mat4_mul_point(rf->model, v3(r[0], r[1], r[2]));
    float d = v3_len(v3_sub(w, eye));
    uint32_t word;
    memcpy(&word, &r[3], sizeof word);
    float keep = grass_keep(f, d, lod_mult) * rf->scale;
    return gk_lod_width(keep, gk_root_rank(word));
}

typedef struct CountCtx {
    const GrassRenderField* rf;
    vec3 eye;
    float lod_mult;
} CountCtx;

static void count_draw(void* arg, int i) {
    CountCtx* c = arg;
    const GrassRenderField* rf = c->rf;
    const GrassDraw* d = &rf->draws[i];
    uint32_t n = 0;
    for (uint32_t k = 0; k < d->count; k++)
        if (blade_lod(rf->f, rf, rf->f->roots + (size_t)(d->first + k) * 4, c->eye, c->lod_mult) > 0.0f) n++;
    rf->draw_blades[i] = n;
}

bool grass_render_begin(const Scene* s, const RenderCamera* cam, GrassRender* gr) {
    memset(gr, 0, sizeof *gr);
    gr->eye = cam->pos;
    int n = grass_field_count(s);
    if (!n) return true;
    gr->fl = calloc((size_t)n, sizeof *gr->fl);
    if (!gr->fl) return false;
    // the camera's planes (a margin: blades just out of the frame still cast their shadows into it)
    GrassView v;
    memset(&v, 0, sizeof v);
    v.eye = cam->pos;
    if (!cam->ortho && !cam->pano) { // (a panoramic camera sees around: no planes)
        float l = cam->off_x - cam->half_w * 1.15f, r = cam->off_x + cam->half_w * 1.15f; // the shift moves the frame
        float b = cam->off_y - cam->half_h * 1.15f, t = cam->off_y + cam->half_h * 1.15f;
        vec3 dirs[4] = { v3_add(cam->fwd, v3_scale(cam->right, l)), v3_add(cam->fwd, v3_scale(cam->right, r)),
                         v3_add(cam->fwd, v3_scale(cam->up, b)), v3_add(cam->fwd, v3_scale(cam->up, t)) };
        vec3 axes[4] = { cam->up, v3_scale(cam->up, -1.0f), v3_scale(cam->right, -1.0f), cam->right };
        for (int p = 0; p < 4; p++) {
            vec3 nn = v3_norm(v3_cross(axes[p], dirs[p]));
            vec3 mid = v3_add(cam->fwd, v3_add(v3_scale(cam->right, cam->off_x), v3_scale(cam->up, cam->off_y)));
            if (v3_dot(nn, mid) < 0.0f) nn = v3_scale(nn, -1.0f); // inward: toward the frame's center
            v.planes[p][0] = nn.x, v.planes[p][1] = nn.y, v.planes[p][2] = nn.z, v.planes[p][3] = -v3_dot(nn, cam->pos);
        }
        v.planes[4][0] = cam->fwd.x, v.planes[4][1] = cam->fwd.y, v.planes[4][2] = cam->fwd.z;
        v.planes[4][3] = -v3_dot(cam->fwd, cam->pos) + 0.01f;
        v.nplanes = 5;
    }
    for (int i = 0; i < n; i++) {
        GrassField* f = grass_field_at(s, i);
        if (!f || !f->seen || f->object < 0 || f->object >= s->object_count || !f->root_count) continue;
        const Object* o = &s->objects[f->object];
        if (!object_renders(o)) continue;
        int mi = mods_find(s, f->object, MOD_GRASS);
        if (mi < 0 || !(s->mods.items[mi].flags & MODF_RENDER)) continue;
        GrassRenderField* rf = &gr->fl[gr->count];
        rf->f = f;
        rf->object = f->object;
        rf->model = object_matrix(o);
        v.lod_mult = f->set.render_lod > 0.0f ? f->set.render_lod : 1.0f;
        v.max_blades = 1e12;
        v.max_tris = (double)(f->set.render_budget > 0.0f ? f->set.render_budget : 10.0f) * 1e6;
        rf->draws = malloc(sizeof *rf->draws * (size_t)(f->tile_count > 0 ? f->tile_count : 1));
        if (!rf->draws) continue;
        double bl, tr;
        rf->ndraw = grass_plan(f, rf->model, &v, rf->draws, f->tile_count, &rf->scale, &bl, &tr);
        rf->draw_blades = malloc(sizeof *rf->draw_blades * (size_t)(rf->ndraw + 1));
        rf->draw_tris = malloc(sizeof *rf->draw_tris * (size_t)(rf->ndraw + 1));
        if (!rf->draw_blades || !rf->draw_tris) {
            free(rf->draws), free(rf->draw_blades), free(rf->draw_tris);
            memset(rf, 0, sizeof *rf);
            continue;
        }
        CountCtx cc = { rf, cam->pos, v.lod_mult };
        tl_parallel_for(rf->ndraw, count_draw, &cc);
        uint32_t b = 0, t = 0;
        for (int d = 0; d < rf->ndraw; d++) {
            uint32_t nb = rf->draw_blades[d];
            rf->draw_blades[d] = b;
            rf->draw_tris[d] = t;
            b += nb;
            t += nb * (uint32_t)grass_blade_tris(f, grass_segments(f, rf->draws[d].tier));
        }
        rf->draw_blades[rf->ndraw] = b;
        rf->draw_tris[rf->ndraw] = t;
        rf->blades = b;
        rf->tris = t;
        if ((uint64_t)gr->tris + t > 0x40000000u) { // never more than a billion triangles in all
            free(rf->draws), free(rf->draw_blades), free(rf->draw_tris);
            memset(rf, 0, sizeof *rf);
            continue;
        }
        gr->tris += t;
        gr->info_floats += b * KINFO_HAIR_SIZE;
        gr->count++;
    }
    return true;
}

void grass_render_free(GrassRender* gr) {
    for (int i = 0; i < gr->count; i++) {
        free(gr->fl[i].draws);
        free(gr->fl[i].draw_blades);
        free(gr->fl[i].draw_tris);
    }
    free(gr->fl);
    memset(gr, 0, sizeof *gr);
}

int grass_render_material(const Scene* s, const GrassRender* gr, int k, NodeTree** tree) {
    *tree = NULL;
    const GrassField* f = gr->fl[k].f;
    const GrassSettings* g = &f->set;
    for (int i = 0; g->material[0] && i < s->material_count; i++)
        if (strcmp(s->materials[i].name, g->material) == 0) return i;
    // the colors of the settings: the blade's color (Hair Info's Surface Color: its tip, with the dry patches and the
    // variation), darker toward the root (the root / tip ratio and the occlusion near the ground), a Principled BSDF
    // with some light through it (Translucent)
    NodeTree* t = malloc(sizeof *t);
    if (!t) return -1;
    nodetree_default_material(t);
    int out = nodetree_output_node(t), pr = nodetree_surface_principled(t);
    if (out < 0 || pr < 0) {
        free(t);
        return -1;
    }
    int info = nodetree_add_node(t, NODE_HAIR_INFO, -900, 0);
    int powf_ = nodetree_add_node(t, NODE_MATH, -700, 150);
    int ratio = nodetree_add_node(t, NODE_MIX, -500, 150);
    int sq = nodetree_add_node(t, NODE_MATH, -700, -100);
    int ao = nodetree_add_node(t, NODE_MAP_RANGE, -500, -100);
    int mul = nodetree_add_node(t, NODE_VECTOR_MATH, -300, 50);
    int scl = nodetree_add_node(t, NODE_VECTOR_MATH, -150, 50);
    int tl = nodetree_add_node(t, NODE_BSDF_TRANSLUCENT, 0, -250);
    int mix = nodetree_add_node(t, NODE_MIX_SHADER, 250, 0);
    if (info < 0 || powf_ < 0 || ratio < 0 || sq < 0 || ao < 0 || mul < 0 || scl < 0 || tl < 0 || mix < 0) {
        free(t);
        return -1;
    }
    t->nodes[powf_].prop[0] = MATH_POWER;
    t->nodes[powf_].in[1][0] = 0.8f;
    nodetree_link(t, info, 1, powf_, 0);
    t->nodes[ratio].prop[0] = MIX_DATA_COLOR;
    t->nodes[ratio].prop[1] = BLEND_MIX;
    for (int c = 0; c < 3; c++) {
        float tip = g->color_tip[c] > 1e-4f ? g->color_tip[c] : 1e-4f;
        float r = g->color_root[c] / tip;
        t->nodes[ratio].in[5][c] = r < 0.0f ? 0.0f : (r > 4.0f ? 4.0f : r);
        t->nodes[ratio].in[6][c] = 1.0f;
    }
    nodetree_link(t, powf_, 0, ratio, 0);
    t->nodes[sq].prop[0] = MATH_SQRT;
    nodetree_link(t, info, 1, sq, 0);
    t->nodes[ao].in[3][0] = 0.45f;
    t->nodes[ao].in[4][0] = 1.0f;
    nodetree_link(t, sq, 0, ao, 0);
    t->nodes[mul].prop[0] = VMATH_MULTIPLY;
    nodetree_link(t, info, 7, mul, 0);
    nodetree_link(t, ratio, 2, mul, 1);
    t->nodes[scl].prop[0] = VMATH_SCALE;
    nodetree_link(t, mul, 0, scl, 0);
    nodetree_link(t, ao, 0, scl, 3);
    nodetree_link(t, scl, 0, pr, 0);
    nodetree_link(t, scl, 0, tl, 0);
    t->nodes[pr].in[2][0] = g->roughness;
    t->nodes[pr].in[12][0] = 0.25f; // little specular: thin blades at grazing angles look frosted otherwise
    t->nodes[mix].in[0][0] = 0.5f * (g->translucency < 0.0f ? 0.0f : (g->translucency > 1.0f ? 1.0f : g->translucency));
    // the output's surface: the mix of the Principled (its current link) and the Translucent
    nodetree_unlink_input(t, out, 0);
    nodetree_link(t, pr, 0, mix, 1);
    nodetree_link(t, tl, 0, mix, 2);
    nodetree_link(t, mix, 0, out, 0);
    *tree = t;
    return -1;
}

typedef struct EmitCtx {
    const GrassRenderField* rf;
    float* verts;
    float* attr;
    uint32_t first;
    int kmat;
    float* info;
    uint32_t info_first;
    vec3 eye;
    float lod_mult;
    mat4 nm; // normals: the inverse transpose
} EmitCtx;

static void emit_draw(void* arg, int di) {
    EmitCtx* e = arg;
    const GrassRenderField* rf = e->rf;
    const GrassField* f = rf->f;
    const GrassDraw* d = &rf->draws[di];
    GkCtx c = { f->params, f->wind, f->trample };
    const GkCtx* gk = &c;
    int segs = grass_segments(f, d->tier);
    float tipw = f->params[GKP_TIP_WIDTH];
    bool pointed = tipw <= 0.0f;
    uint32_t blade = rf->draw_blades[di], tri = rf->draw_tris[di];
    vec3 pts[2 * 17], nrm[2 * 17];
    for (uint32_t k = 0; k < d->count; k++) {
        uint32_t root = d->first + k;
        const float* r = f->roots + (size_t)root * 4;
        float wl = blade_lod(f, rf, r, e->eye, e->lod_mult);
        if (!(wl > 0.0f)) continue;
        uint32_t word;
        memcpy(&word, &r[3], sizeof word);
        vec3 p = v3(r[0], r[1], r[2]);
        GkBlade b = gk_blade(gk, p, gk_root_normal(word), root);
        vec3 wroot = mat4_mul_point(rf->model, p);
        vec3 side_w = v3_norm(mat4_mul_dir(rf->model, b.side));
        vec3 to_eye = v3_sub(e->eye, wroot);
        float le = v3_len(to_eye);
        float sdot = le > 1e-6f ? fabsf(v3_dot(side_w, v3_scale(to_eye, 1.0f / le))) : 0.0f;
        float ws = wl * gk_edge_widen(sdot);
        for (int i = 0; i <= segs; i++) {
            float t = (float)i / (float)segs;
            for (int s2 = 0; s2 < 2; s2++) {
                float side = s2 ? 1.0f : -1.0f;
                pts[i * 2 + s2] = mat4_mul_point(rf->model, gk_point(b, t, side, tipw, ws));
                nrm[i * 2 + s2] = v3_norm(mat4_mul_dir(e->nm, gk_normal(b, t, side)));
            }
        }
        // info record: Hair Info's Random, Length, radii, the blade's color (its tip) and its face normal
        float* in = e->info + (size_t)blade * KINFO_HAIR_SIZE;
        memset(in, 0, sizeof(float) * KINFO_HAIR_SIZE);
        in[KINFO_HAIR_RANDOM] = b.rand;
        in[KINFO_HAIR_LENGTH] = b.h * v3_len(mat4_mul_dir(rf->model, v3(0, 0, 1)));
        in[KINFO_HAIR_RADIUS_ROOT] = 0.5f * b.width * ws;
        in[KINFO_HAIR_RADIUS_TIP] = 0.5f * b.width * ws * tipw;
        put3(in, KINFO_HAIR_SURFACE_COLOR, b.color_tip);
        put3(in, KINFO_HAIR_CURVE_NORMAL, nrm[0]);
        int rec = (int)(e->info_first + blade * KINFO_HAIR_SIZE);
        for (int i = 0; i < segs; i++) {
            int a = i * 2, bb = a + 1, cc = a + 3, dd = a + 2;
            bool last_pt = pointed && i == segs - 1;
            int quads[2][3] = { { a, bb, dd }, { bb, cc, dd } };
            int nt = last_pt ? 1 : 2;
            for (int q = 0; q < nt; q++) {
                const int* idx = quads[q];
                float* pv = e->verts + (size_t)(e->first + tri) * 9;
                float* at = e->attr + (size_t)(e->first + tri) * 20;
                for (int v = 0; v < 3; v++) {
                    int j = last_pt && v == 2 ? dd : idx[v];
                    put3(pv, v * 3, pts[j]);
                    put3(at, v * 3, nrm[j]);
                    at[9 + v * 2] = (float)(j & 1);
                    at[10 + v * 2] = (float)(j >> 1) / (float)segs;
                }
                put_int(at, 15, e->kmat);
                put_int(at, 16, rf->object);
                put_int(at, 17, -1);
                put_int(at, 18, rec);
                put_int(at, 19, KPRIM_HAIR);
                tri++;
            }
        }
        blade++;
    }
}

void grass_render_emit(const Scene* s, const GrassRender* gr, int k, float* verts, float* attr, uint32_t first, int kmat,
                       float* info, uint32_t info_first) {
    (void)s;
    const GrassRenderField* rf = &gr->fl[k];
    EmitCtx e = { rf, verts, attr, first, kmat, info, info_first, gr->eye, 1.0f, mat4_identity() };
    e.lod_mult = rf->f->set.render_lod > 0.0f ? rf->f->set.render_lod : 1.0f;
    mat4 inv;
    if (!mat4_inverse(rf->model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) e.nm.m[c * 4 + r] = inv.m[r * 4 + c];
    tl_parallel_for(rf->ndraw, emit_draw, &e);
}
