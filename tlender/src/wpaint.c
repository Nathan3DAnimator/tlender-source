#include "wpaint.h"

#include <stdlib.h>
#include <string.h>

void wpaint_brush_default(WPaintBrush* b) {
    memset(b, 0, sizeof *b);
    b->weight = 1.0f;
    b->radius = 50.0f;
    b->strength = 1.0f;
    b->blend = WP_MIX;
}

void wpaint_weight_color(float w, float rgb[3]) {
    // Blender's weight_to_rgb: four ramps, brighter toward 1.
    if (!(w >= 0.0f && w <= 1.0f)) { // outside the range (or NaN): magenta, as in Blender
        rgb[0] = 1.0f;
        rgb[1] = 0.0f;
        rgb[2] = 1.0f;
        return;
    }
    float blend = w * 0.5f + 0.5f;
    if (w <= 0.25f) {
        rgb[0] = 0.0f;
        rgb[1] = blend * w * 4.0f;
        rgb[2] = blend;
    } else if (w <= 0.5f) {
        rgb[0] = 0.0f;
        rgb[1] = blend;
        rgb[2] = blend * (1.0f - (w - 0.25f) * 4.0f);
    } else if (w <= 0.75f) {
        rgb[0] = blend * (w - 0.5f) * 4.0f;
        rgb[1] = blend;
        rgb[2] = 0.0f;
    } else {
        rgb[0] = blend;
        rgb[1] = blend * (1.0f - (w - 0.75f) * 4.0f);
        rgb[2] = 0.0f;
    }
}

float wpaint_falloff(float d, float r) {
    if (r <= 0.0f || d >= r) return 0.0f;
    float p = 1.0f - d / r; // Blender's Smooth curve preset
    return p * p * (3.0f - 2.0f * p);
}

bool wpaint_stroke_begin(WPaintStroke* st, Mesh* m) {
    wpaint_stroke_end(st);
    int g = m->vgroup_active;
    if (g < 0 || g >= m->vgroup_count) return false;
    uint32_t n = m->vert_count;
    st->orig = malloc(sizeof *st->orig * (n ? n : 1));
    st->alpha = calloc(n ? n : 1, sizeof *st->alpha);
    st->adj_start = calloc(n + 1, sizeof *st->adj_start);
    st->adj = malloc(sizeof *st->adj * (m->edge_count * 2 + 1));
    if (!st->orig || !st->alpha || !st->adj_start || !st->adj) {
        wpaint_stroke_end(st);
        return false;
    }
    memcpy(st->orig, m->vgroups[g].w, sizeof *st->orig * n);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        st->adj_start[m->edges[e][0] + 1]++;
        st->adj_start[m->edges[e][1] + 1]++;
    }
    for (uint32_t v = 0; v < n; v++) st->adj_start[v + 1] += st->adj_start[v];
    uint32_t* fill = malloc(sizeof *fill * (n ? n : 1));
    if (!fill) {
        wpaint_stroke_end(st);
        return false;
    }
    memcpy(fill, st->adj_start, sizeof *fill * n);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        st->adj[fill[a]++] = b;
        st->adj[fill[b]++] = a;
    }
    free(fill);
    st->group = g;
    st->count = n;
    st->active = true;
    st->last_x = st->last_y = -1e30f;
    return true;
}

void wpaint_stroke_end(WPaintStroke* st) {
    free(st->orig);
    free(st->alpha);
    free(st->adj_start);
    free(st->adj);
    memset(st, 0, sizeof *st);
}

void wpaint_normalize_vertex(Mesh* m, uint32_t v, int keep, const bool* deform) {
    float others = 0.0f;
    for (int g = 0; g < m->vgroup_count; g++)
        if (g != keep && (!deform || deform[g])) others += m->vgroups[g].w[v];
    if (others <= 1e-6f) return; // nothing to scale: the kept group stays as painted
    float kept = keep >= 0 && keep < m->vgroup_count ? m->vgroups[keep].w[v] : 0.0f;
    float k = (1.0f - kept) / others;
    if (k < 0.0f) k = 0.0f;
    for (int g = 0; g < m->vgroup_count; g++)
        if (g != keep && (!deform || deform[g])) m->vgroups[g].w[v] = clampf(m->vgroups[g].w[v] * k, 0.0f, 1.0f);
}

int wpaint_dab(WPaintStroke* st, Mesh* m, const Mesh* drawn, mat4 model, vec3 center, float radius, vec3 view_dir,
               const WPaintBrush* b, const bool* deform) {
    if (!st->active || st->group >= m->vgroup_count || st->count != m->vert_count || !drawn ||
        drawn->vert_count != m->vert_count)
        return 0;
    uint32_t n = m->vert_count;
    float* w = m->vgroups[st->group].w;
    vec3* nrm = NULL;
    if (b->front_faces) { // vertex normals of the shown surface, world space
        nrm = calloc(n ? n : 1, sizeof *nrm);
        if (nrm) {
            for (uint32_t f = 0; f < drawn->face_count; f++) {
                vec3 fn = mesh_face_normal(drawn, f);
                for (uint32_t k = 0; k < drawn->face_size[f]; k++) {
                    uint32_t v = drawn->loops[drawn->face_start[f] + k];
                    nrm[v] = v3_add(nrm[v], fn);
                }
            }
            for (uint32_t v = 0; v < n; v++) nrm[v] = mat4_mul_dir(model, nrm[v]);
        }
    }
    // Blur reads the weights before this dab, so its result doesn't depend on the vertex order.
    float* before = b->blend == WP_BLUR ? malloc(sizeof *before * (n ? n : 1)) : NULL;
    if (before) memcpy(before, w, sizeof *before * n);
    int painted = 0;
    for (uint32_t v = 0; v < n; v++) {
        vec3 p = mat4_mul_point(model, drawn->co[v]);
        float d = v3_len(v3_sub(p, center));
        if (d >= radius) continue;
        if (nrm && v3_dot(nrm[v], view_dir) >= 0.0f) continue;
        float a = clampf(b->strength, 0.0f, 1.0f) * wpaint_falloff(d, radius);
        if (a <= 0.0f) continue;
        float nw;
        if (b->blend == WP_BLUR) {
            if (!before) continue;
            float sum = 0.0f;
            uint32_t cnt = 0;
            for (uint32_t k = st->adj_start[v]; k < st->adj_start[v + 1]; k++, cnt++) sum += before[st->adj[k]];
            if (!cnt) continue;
            nw = before[v] + (sum / (float)cnt - before[v]) * a;
        } else {
            if (a <= st->alpha[v]) continue; // a weaker dab than one already applied changes nothing
            st->alpha[v] = a;
            float o = st->orig[v], t = clampf(b->weight, 0.0f, 1.0f);
            if (b->blend == WP_ADD) nw = o + t * a;
            else if (b->blend == WP_SUBTRACT) nw = o - t * a;
            else nw = o + (t - o) * a;
        }
        w[v] = clampf(nw, 0.0f, 1.0f);
        if (b->auto_normalize) wpaint_normalize_vertex(m, v, st->group, deform);
        painted++;
    }
    free(before);
    free(nrm);
    if (painted) mesh_weights_changed(m);
    st->painted += (uint32_t)painted;
    return painted;
}
