// The Mocap tab's face preview: see mocap_face_preview.h.
#include "mocap_face_preview.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "face_rig.h"
#include "material.h"
#include "mocap_face.h"
#include "nodes.h"
#include "scene.h"
#include "shapekey.h"

typedef struct PvKey {
    uint32_t n;
    uint32_t* vi; // into the preview's whole vertex array
    float (*d)[3];
} PvKey;

struct MfPreview {
    uint32_t nv, nt;
    float (*co)[3];       // rest, head space (centered on the head, X the actor's left, Y back, Z up)
    uint32_t (*tri)[3];
    uint8_t (*col)[3];    // per triangle: the material's color (sRGB)
    PvKey key[MF_ARKIT];
    // work
    float (*p)[3], (*n)[3];
    float* lit;           // per vertex: the light (0..)
    float* zb;
    int zw, zh;
    float* acc;           // the supersampled color before the downsample (rgba floats)
};

static void base_color(const Scene* s, int mat, uint8_t out[3]) {
    float c[3] = { 0.7f, 0.55f, 0.45f };
    if (mat >= 0 && mat < s->material_count && s->materials[mat].tree) {
        const NodeTree* t = s->materials[mat].tree;
        int pn = nodetree_surface_principled(t);
        const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
        for (int k = 0; pn >= 0 && pd && k < pd->nin; k++)
            if (strcmp(pd->in[k].name, "Base Color") == 0) c[0] = t->nodes[pn].in[k][0], c[1] = t->nodes[pn].in[k][1], c[2] = t->nodes[pn].in[k][2];
    }
    for (int k = 0; k < 3; k++) { // linear -> sRGB
        float x = c[k] <= 0.0031308f ? c[k] * 12.92f : 1.055f * powf(c[k], 1.0f / 2.4f) - 0.055f;
        out[k] = (uint8_t)fminf(255.0f, fmaxf(0.0f, x * 255.0f + 0.5f));
    }
}

void mf_preview_free(MfPreview* p) {
    if (!p) return;
    free(p->co), free(p->tri), free(p->col), free(p->p), free(p->n), free(p->lit), free(p->zb), free(p->acc);
    for (int k = 0; k < MF_ARKIT; k++) free(p->key[k].vi), free(p->key[k].d);
    free(p);
}

MfPreview* mf_preview_new(char* err, size_t cap) {
    Scene* s = mf_scene_new();
    MfHead h;
    if (!s || !mf_head_build(s, MF_RIG_SHAPES, &h, err, cap)) {
        mf_scene_free(s);
        return NULL;
    }
    MfPreview* p = calloc(1, sizeof *p);
    // the meshes of the bust (not the backdrop)
    uint32_t nv = 0, nt = 0;
    for (int pass = 0; p && pass < 2; pass++) {
        nv = nt = 0;
        for (int oi = 0; oi < s->object_count; oi++) {
            const Object* o = &s->objects[oi];
            if (!object_has_mesh(o)) continue;
            const Mesh* m = &s->meshes[o->mesh];
            int m0 = o->slot_count > 0 ? o->mat_slots[0] : -1;
            if (m0 >= 0 && m0 < s->material_count && strcmp(s->materials[m0].name, "Fundo") == 0) continue;
            if (pass == 1) {
                for (uint32_t v = 0; v < m->vert_count; v++) {
                    p->co[nv + v][0] = m->co[v].x - h.center.x;
                    p->co[nv + v][1] = m->co[v].y - h.center.y;
                    p->co[nv + v][2] = m->co[v].z - h.center.z;
                }
                for (uint32_t f = 0, t = nt; f < m->face_count; f++) {
                    uint32_t a = m->face_start[f], sz = m->face_size[f];
                    int slot = m->face_mat ? m->face_mat[f] : 0;
                    uint8_t c[3];
                    base_color(s, slot < o->slot_count ? o->mat_slots[slot] : m0, c);
                    for (uint32_t k = 1; k + 1 < sz; k++, t++) {
                        p->tri[t][0] = nv + m->loops[a], p->tri[t][1] = nv + m->loops[a + k], p->tri[t][2] = nv + m->loops[a + k + 1];
                        memcpy(p->col[t], c, 3);
                    }
                }
                // the ARKit keys of this mesh
                for (int k = 0; m->sk && k < m->sk->count; k++) {
                    int c = face_arkit_find(m->sk->keys[k].name);
                    const ShapeKey* sk = &m->sk->keys[k];
                    if (c < 0 || sk->n == 0) continue;
                    PvKey* pk = &p->key[c];
                    uint32_t* vi = realloc(pk->vi, sizeof(uint32_t) * (pk->n + sk->n));
                    float(*d)[3] = realloc(pk->d, sizeof(float[3]) * (pk->n + sk->n));
                    if (vi) pk->vi = vi;
                    if (d) pk->d = d;
                    if (!vi || !d) continue;
                    for (uint32_t e = 0; e < sk->n; e++) {
                        pk->vi[pk->n + e] = nv + sk->vi[e];
                        pk->d[pk->n + e][0] = sk->d[e].x, pk->d[pk->n + e][1] = sk->d[e].y, pk->d[pk->n + e][2] = sk->d[e].z;
                    }
                    pk->n += sk->n;
                }
            }
            nv += m->vert_count;
            for (uint32_t f = 0; f < m->face_count; f++) nt += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
        }
        if (pass == 0) {
            p->nv = nv, p->nt = nt;
            p->co = malloc(sizeof(float[3]) * nv);
            p->tri = malloc(sizeof(uint32_t[3]) * nt);
            p->col = malloc(3 * (size_t)nt);
            p->p = malloc(sizeof(float[3]) * nv);
            p->n = malloc(sizeof(float[3]) * nv);
            p->lit = malloc(sizeof(float) * 2 * nv);
            if (!p->co || !p->tri || !p->col || !p->p || !p->n || !p->lit) {
                mf_preview_free(p);
                p = NULL;
            }
        }
    }
    mf_scene_free(s);
    if (!p) snprintf(err, cap, "sem memória");
    return p;
}

static inline float edge(float ax, float ay, float bx, float by, float px, float py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); }

void mf_preview_render(MfPreview* p, const float* arkit, const float* Rin, int w, int h, uint8_t* rgba) {
    if (!p || w < 2 || h < 2) return;
    memset(rgba, 0, (size_t)w * h * 4);
    const int SS = 2; // supersampling
    int W = w * SS, H = h * SS;
    if (p->zw != W || p->zh != H) {
        free(p->zb), free(p->acc);
        p->zb = malloc(sizeof(float) * (size_t)W * H);
        p->acc = malloc(sizeof(float) * 4 * (size_t)W * H);
        p->zw = p->zb && p->acc ? W : 0, p->zh = p->zb && p->acc ? H : 0;
        if (!p->zb || !p->acc) return;
    }
    // the head as the camera sees it: p = R h (h: X left, Y back, Z up); straight on: x = X, y = -Z, z = Y
    float R[9] = { 1, 0, 0, 0, 0, -1, 0, 1, 0 };
    if (Rin) memcpy(R, Rin, sizeof R);
    // deformed, turned
    float (*P)[3] = p->p;
    memcpy(P, p->co, sizeof(float[3]) * p->nv);
    for (int c = 0; arkit && c < MF_ARKIT; c++) {
        float v = arkit[c];
        if (v <= 1e-3f) continue;
        const PvKey* k = &p->key[c];
        for (uint32_t e = 0; e < k->n; e++) {
            float* q = P[k->vi[e]];
            q[0] += v * k->d[e][0], q[1] += v * k->d[e][1], q[2] += v * k->d[e][2];
        }
    }
    for (uint32_t i = 0; i < p->nv; i++) {
        float x = P[i][0], y = P[i][1], z = P[i][2];
        P[i][0] = R[0] * x + R[1] * y + R[2] * z;
        P[i][1] = R[3] * x + R[4] * y + R[5] * z;
        P[i][2] = R[6] * x + R[7] * y + R[8] * z;
    }
    // smooth normals
    memset(p->n, 0, sizeof(float[3]) * p->nv);
    for (uint32_t t = 0; t < p->nt; t++) {
        const uint32_t* tr = p->tri[t];
        float *a = P[tr[0]], *b = P[tr[1]], *c = P[tr[2]];
        float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
        float nn[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
        for (int k = 0; k < 3; k++)
            for (int e = 0; e < 3; e++) p->n[tr[k]][e] += nn[e];
    }
    // the light per vertex (camera axes; the viewer looks along +z): a key light from the upper left, a fill, a rim
    static const float key[3] = { -0.45f, -0.55f, -0.70f }, fill[3] = { 0.6f, -0.1f, -0.8f };
    float kl = sqrtf(key[0] * key[0] + key[1] * key[1] + key[2] * key[2]), fl = sqrtf(fill[0] * fill[0] + fill[1] * fill[1] + fill[2] * fill[2]);
    for (uint32_t i = 0; i < p->nv; i++) {
        float* n = p->n[i];
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 0) n[0] /= l, n[1] /= l, n[2] /= l;
        float d1 = -(n[0] * key[0] + n[1] * key[1] + n[2] * key[2]) / kl; // the normal faces the light: negative dot
        float d2 = -(n[0] * fill[0] + n[1] * fill[1] + n[2] * fill[2]) / fl;
        // (both sides lit alike: fabsf below; the triangles' winding is not known)
        float facing = fabsf(n[2]);
        float rim = powf(1.0f - facing, 3.0f) * 0.35f;
        p->lit[i * 2] = 0.22f + 0.85f * fabsf(d1) * 0.9f + 0.25f * fabsf(d2) + rim;
        float hx = key[0] / kl, hy = key[1] / kl, hz = key[2] / kl - 1.0f, hl = sqrtf(hx * hx + hy * hy + hz * hz);
        float sp = fabsf(n[0] * hx + n[1] * hy + n[2] * hz) / hl;
        p->lit[i * 2 + 1] = 0.18f * powf(sp, 24.0f);
    }
    // the frame: the bust's top part (the head) fills the image
    const float dist = 0.75f, scale = (float)H / 0.40f * dist;
    float cx = W * 0.5f, cy = H * 0.52f;
    for (size_t i = 0; i < (size_t)W * H; i++) p->zb[i] = 1e30f;
    memset(p->acc, 0, sizeof(float) * 4 * (size_t)W * H);
    float(*S)[3] = p->n; // reuse after the light: the screen positions (x, y, depth)
    for (uint32_t i = 0; i < p->nv; i++) {
        float z = P[i][2] + dist;
        if (z < 0.05f) z = 0.05f;
        S[i][0] = cx + P[i][0] * scale / z, S[i][1] = cy + P[i][1] * scale / z, S[i][2] = z;
    }
    for (uint32_t t = 0; t < p->nt; t++) {
        const uint32_t* tr = p->tri[t];
        const float *a = S[tr[0]], *b = S[tr[1]], *c = S[tr[2]];
        float area = edge(a[0], a[1], b[0], b[1], c[0], c[1]);
        if (fabsf(area) < 1e-6f) continue;
        int x0 = (int)floorf(fminf(a[0], fminf(b[0], c[0]))), x1 = (int)ceilf(fmaxf(a[0], fmaxf(b[0], c[0])));
        int y0 = (int)floorf(fminf(a[1], fminf(b[1], c[1]))), y1 = (int)ceilf(fmaxf(a[1], fmaxf(b[1], c[1])));
        if (x1 < 0 || y1 < 0 || x0 >= W || y0 >= H) continue;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= W) x1 = W - 1;
        if (y1 >= H) y1 = H - 1;
        float inv = 1.0f / area;
        const uint8_t* col = p->col[t];
        float la = p->lit[tr[0] * 2], lb = p->lit[tr[1] * 2], lc = p->lit[tr[2] * 2];
        float sa = p->lit[tr[0] * 2 + 1], sb = p->lit[tr[1] * 2 + 1], sc = p->lit[tr[2] * 2 + 1];
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = edge(b[0], b[1], c[0], c[1], px, py) * inv, w1 = edge(c[0], c[1], a[0], a[1], px, py) * inv, w2 = 1.0f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float z = w0 * a[2] + w1 * b[2] + w2 * c[2];
                size_t o = (size_t)y * W + x;
                if (z >= p->zb[o]) continue;
                p->zb[o] = z;
                float L = w0 * la + w1 * lb + w2 * lc, Sp = w0 * sa + w1 * sb + w2 * sc;
                float* q = &p->acc[o * 4];
                for (int k = 0; k < 3; k++) q[k] = fminf(255.0f, col[k] * L + 255.0f * Sp);
                q[3] = 255.0f;
            }
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float s4[4] = { 0, 0, 0, 0 };
            for (int dy = 0; dy < SS; dy++)
                for (int dx = 0; dx < SS; dx++) {
                    const float* q = &p->acc[((size_t)(y * SS + dy) * W + x * SS + dx) * 4];
                    for (int k = 0; k < 4; k++) s4[k] += q[k];
                }
            uint8_t* o = &rgba[((size_t)y * w + x) * 4];
            float a = s4[3] / (SS * SS);
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)(a > 0 ? fminf(255.0f, s4[k] / (SS * SS) * 255.0f / a) : 0); // straight alpha
            o[3] = (uint8_t)(a + 0.5f);
        }
}
