#include "vpaint.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_attr.h"
#include "wpaint.h"

void vpaint_brush_default(VPaintBrush* b) {
    memset(b, 0, sizeof *b);
    b->tool = VP_TOOL_DRAW;
    b->blend = VPB_MIX;
    b->color[0] = b->color[1] = b->color[2] = 1.0f;
    b->radius = 50.0f;
    b->strength = 1.0f;
}

float vpaint_srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
float vpaint_linear_to_srgb(float c) {
    if (c <= 0.0f) return 0.0f;
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

const char* vpaint_ensure_attribute(Mesh* m) {
    const MeshAttr* a = mesh_attr_first_color(m);
    if (a) return a->name;
    float* d = mesh_attr_ensure(m, "Color", MESH_ATTR_CORNER, 4, true);
    if (!d) return NULL;
    for (uint32_t i = 0; i < m->loop_count * 4; i++) d[i] = 1.0f; // Blender's new color attribute: white
    mesh_attr_changed(m, "Color");
    a = mesh_attr_first_color(m);
    return a ? a->name : NULL;
}

// The painted attribute's data (NULL when it went stale)
static float* attr_data(Mesh* m, const char* name, uint32_t count) {
    const MeshAttr* a = mesh_attr_find(m, name);
    return a && a->comps == 4 && a->count == count ? a->data : NULL;
}

bool vpaint_stroke_begin(VPaintStroke* st, Mesh* m) {
    vpaint_stroke_end(st);
    const char* name = vpaint_ensure_attribute(m);
    const MeshAttr* a = name ? mesh_attr_find(m, name) : NULL;
    if (!a || a->comps != 4) return false;
    uint32_t n = a->count, nv = m->vert_count;
    st->orig = malloc(sizeof *st->orig * 4 * (n ? n : 1));
    st->alpha = calloc(n ? n : 1, sizeof *st->alpha);
    st->adj_start = calloc(nv + 1, sizeof *st->adj_start);
    st->adj = malloc(sizeof *st->adj * (m->edge_count * 2 + 1));
    uint32_t* fill = malloc(sizeof *fill * (nv ? nv : 1));
    if (!st->orig || !st->alpha || !st->adj_start || !st->adj || !fill) {
        free(fill);
        vpaint_stroke_end(st);
        return false;
    }
    memcpy(st->orig, a->data, sizeof *st->orig * 4 * n);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        st->adj_start[m->edges[e][0] + 1]++;
        st->adj_start[m->edges[e][1] + 1]++;
    }
    for (uint32_t v = 0; v < nv; v++) st->adj_start[v + 1] += st->adj_start[v];
    memcpy(fill, st->adj_start, sizeof *fill * nv);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t x = m->edges[e][0], y = m->edges[e][1];
        st->adj[fill[x]++] = y;
        st->adj[fill[y]++] = x;
    }
    free(fill);
    snprintf(st->attr, sizeof st->attr, "%s", a->name);
    st->count = n;
    st->corners = a->domain == MESH_ATTR_CORNER;
    st->active = true;
    st->last_x = st->last_y = -1e30f;
    return true;
}

void vpaint_stroke_end(VPaintStroke* st) {
    free(st->orig);
    free(st->alpha);
    free(st->adj_start);
    free(st->adj);
    memset(st, 0, sizeof *st);
}

static float blend_channel(int mode, float o, float c, float a) {
    switch (mode) {
    case VPB_ADD: return o + c * a;
    case VPB_SUBTRACT: return fmaxf(o - c * a, 0.0f);
    case VPB_MULTIPLY: return o + (o * c - o) * a;
    case VPB_LIGHTEN: return o + (fmaxf(o, c) - o) * a;
    case VPB_DARKEN: return o + (fminf(o, c) - o) * a;
    default: return o + (c - o) * a;
    }
}

// The new rgba of an element from its rgba o, the target color c (linear) and the dab's strength a
static void blend_rgba(int mode, const float o[4], const float c[3], float a, float out[4]) {
    if (mode == VPB_ERASE_ALPHA || mode == VPB_ADD_ALPHA) {
        memcpy(out, o, sizeof(float) * 3);
        out[3] = clampf(mode == VPB_ERASE_ALPHA ? o[3] - a : o[3] + a, 0.0f, 1.0f);
        return;
    }
    for (int k = 0; k < 3; k++) out[k] = blend_channel(mode, o[k], c[k], a);
    out[3] = o[3];
}

// Per vertex: the average rgba of the elements around it (its corners, or its point)
static void vertex_colors(const Mesh* m, const float* data, bool corners, float* out) {
    uint32_t nv = m->vert_count;
    if (!corners) {
        memcpy(out, data, sizeof(float) * 4 * nv);
        return;
    }
    float* cnt = calloc(nv ? nv : 1, sizeof *cnt);
    memset(out, 0, sizeof(float) * 4 * nv);
    for (uint32_t l = 0; l < m->loop_count; l++) {
        uint32_t v = m->loops[l];
        for (int k = 0; k < 4; k++) out[v * 4 + k] += data[(size_t)l * 4 + k];
        if (cnt) cnt[v] += 1.0f;
    }
    for (uint32_t v = 0; v < nv && cnt; v++)
        if (cnt[v] > 0.0f)
            for (int k = 0; k < 4; k++) out[v * 4 + k] /= cnt[v];
    free(cnt);
}

int vpaint_dab(VPaintStroke* st, Mesh* m, const Mesh* drawn, mat4 model, vec3 center, float radius, vec3 view_dir,
               const VPaintBrush* b) {
    if (!st->active || !drawn || drawn->vert_count != m->vert_count || drawn->loop_count != m->loop_count) return 0;
    float* data = attr_data(m, st->attr, st->count);
    if (!data) return 0;
    uint32_t nv = m->vert_count;
    // per vertex: the brush's strength there (0 outside, behind or masked)
    float* fall = calloc(nv ? nv : 1, sizeof *fall);
    vec3* nrm = b->front_faces ? calloc(nv ? nv : 1, sizeof *nrm) : NULL;
    if (!fall) {
        free(nrm);
        return 0;
    }
    if (nrm) {
        for (uint32_t f = 0; f < drawn->face_count; f++) {
            vec3 fn = mesh_face_normal(drawn, f);
            for (uint32_t k = 0; k < drawn->face_size[f]; k++) {
                uint32_t v = drawn->loops[drawn->face_start[f] + k];
                nrm[v] = v3_add(nrm[v], fn);
            }
        }
    }
    float strength = clampf(b->strength, 0.0f, 1.0f);
    uint32_t inside = 0;
    for (uint32_t v = 0; v < nv; v++) {
        vec3 p = mat4_mul_point(model, drawn->co[v]);
        float d = v3_len(v3_sub(p, center));
        if (d >= radius) continue;
        if (nrm && v3_dot(mat4_mul_dir(model, nrm[v]), view_dir) >= 0.0f) continue;
        fall[v] = strength * wpaint_falloff(d, radius);
        inside += fall[v] > 0.0f;
    }
    free(nrm);
    if (!inside) {
        free(fall);
        return 0;
    }
    bool* face_ok = NULL;
    if (b->face_mask) { // Face Selection Masking: only the selected faces' corners (and their points)
        face_ok = calloc(m->face_count ? m->face_count : 1, sizeof *face_ok);
        if (face_ok)
            for (uint32_t f = 0; f < m->face_count; f++) face_ok[f] = mesh_face_selected(m, f);
    }
    float target[3] = { vpaint_srgb_to_linear(b->color[0]), vpaint_srgb_to_linear(b->color[1]), vpaint_srgb_to_linear(b->color[2]) };
    // Blur / Average / Smear read the colors before this dab (the result doesn't depend on the order)
    float* vcol = NULL;
    float avg[4] = { 0, 0, 0, 0 };
    if (b->tool != VP_TOOL_DRAW) {
        vcol = malloc(sizeof *vcol * 4 * (nv ? nv : 1));
        if (!vcol) {
            free(fall);
            free(face_ok);
            return 0;
        }
        vertex_colors(m, data, st->corners, vcol);
        if (b->tool == VP_TOOL_AVERAGE) {
            float wsum = 0.0f;
            for (uint32_t v = 0; v < nv; v++) {
                if (fall[v] <= 0.0f) continue;
                for (int k = 0; k < 4; k++) avg[k] += vcol[v * 4 + k] * fall[v];
                wsum += fall[v];
            }
            for (int k = 0; k < 4 && wsum > 0.0f; k++) avg[k] /= wsum;
        }
    }
    vec3 smear_dir = st->have_last ? v3_sub(center, st->last_hit) : v3(0, 0, 0);
    if (face_ok && !st->corners) { // points: those of a selected face
        for (uint32_t v = 0; v < nv; v++)
            if (fall[v] > 0.0f) fall[v] = -fall[v];
        for (uint32_t f = 0; f < m->face_count; f++)
            for (uint32_t q = 0; face_ok[f] && q < m->face_size[f]; q++) {
                uint32_t v = m->loops[m->face_start[f] + q];
                if (fall[v] < 0.0f) fall[v] = -fall[v];
            }
    }
    int painted = 0;
    uint32_t nruns = st->corners ? m->face_count : 1; // corners: face by face; points: one run over them
    for (uint32_t f = 0; f < nruns; f++) {
        if (st->corners && face_ok && !face_ok[f]) continue;
        uint32_t e0 = st->corners ? m->face_start[f] : 0, e1 = st->corners ? e0 + m->face_size[f] : nv;
        for (uint32_t e = e0; e < e1 && e < st->count; e++) {
            uint32_t v = st->corners ? m->loops[e] : e;
            float a = fall[v];
            if (a <= 0.0f) continue;
            float* px = data + (size_t)e * 4;
            float out[4];
            if (b->tool == VP_TOOL_DRAW) {
                if (b->accumulate) {
                    blend_rgba(b->blend, px, target, a, out);
                } else {
                    if (a <= st->alpha[e]) continue; // a weaker dab than one already applied changes nothing
                    st->alpha[e] = a;
                    blend_rgba(b->blend, st->orig + (size_t)e * 4, target, a, out);
                }
            } else {
                float c[4];
                if (b->tool == VP_TOOL_AVERAGE) {
                    memcpy(c, avg, sizeof c);
                } else if (b->tool == VP_TOOL_BLUR) {
                    uint32_t cnt = 0;
                    memset(c, 0, sizeof c);
                    for (uint32_t k = st->adj_start[v]; k < st->adj_start[v + 1]; k++, cnt++)
                        for (int ch = 0; ch < 4; ch++) c[ch] += vcol[st->adj[k] * 4 + ch];
                    if (!cnt) continue;
                    for (int ch = 0; ch < 4; ch++) c[ch] /= (float)cnt;
                } else { // Smear: the color of the neighbor behind the stroke's motion
                    if (v3_len(smear_dir) <= 0.0f) continue;
                    vec3 pv = drawn->co[v];
                    uint32_t best = UINT32_MAX;
                    float best_d = 0.0f;
                    for (uint32_t k = st->adj_start[v]; k < st->adj_start[v + 1]; k++) {
                        vec3 dn = mat4_mul_dir(model, v3_sub(drawn->co[st->adj[k]], pv));
                        float dd = -v3_dot(dn, smear_dir); // behind: against the motion
                        if (dd > best_d) best_d = dd, best = st->adj[k];
                    }
                    if (best == UINT32_MAX) continue;
                    memcpy(c, vcol + best * 4, sizeof c);
                }
                for (int ch = 0; ch < 4; ch++) out[ch] = px[ch] + (c[ch] - px[ch]) * a;
            }
            memcpy(px, out, sizeof out);
            painted++;
        }
    }
    free(vcol);
    free(fall);
    free(face_ok);
    st->last_hit = center;
    st->have_last = true;
    if (painted) mesh_attr_changed(m, st->attr);
    st->painted += (uint32_t)painted;
    return painted;
}

bool vpaint_fill(Mesh* m, const float srgb[3], bool face_mask) {
    const char* name = vpaint_ensure_attribute(m);
    const MeshAttr* a = name ? mesh_attr_find(m, name) : NULL;
    if (!a || a->comps != 4) return false;
    float c[3] = { vpaint_srgb_to_linear(srgb[0]), vpaint_srgb_to_linear(srgb[1]), vpaint_srgb_to_linear(srgb[2]) };
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (face_mask && !mesh_face_selected(m, f)) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            uint32_t e = a->domain == MESH_ATTR_CORNER ? l : m->loops[l];
            if (e < a->count) memcpy(a->data + (size_t)e * 4, c, sizeof c);
        }
    }
    mesh_attr_changed(m, name);
    return true;
}

bool vpaint_sample(const Mesh* m, const Mesh* drawn, mat4 model, uint32_t face, vec3 hit, float srgb[3]) {
    const MeshAttr* a = mesh_attr_first_color(m);
    if (!a || !drawn || face >= drawn->face_count || drawn->loop_count != m->loop_count) return false;
    uint32_t best = drawn->face_start[face];
    float best_d = 1e30f;
    for (uint32_t k = 0; k < drawn->face_size[face]; k++) {
        uint32_t l = drawn->face_start[face] + k;
        float d = v3_len(v3_sub(mat4_mul_point(model, drawn->co[drawn->loops[l]]), hit));
        if (d < best_d) best_d = d, best = l;
    }
    float c[4];
    mesh_attr_corner_value(m, a, face, best, c);
    for (int k = 0; k < 3; k++) srgb[k] = clampf(vpaint_linear_to_srgb(c[k]), 0.0f, 1.0f);
    return true;
}
