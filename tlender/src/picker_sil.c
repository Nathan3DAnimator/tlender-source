// The character's silhouette behind the character picker (picker.h, sugestão #101): the meshes an armature object
// deforms or parents, at rest, in the armature's space (the picker's units: front X/Z, side Y/Z), rasterized on a coarse
// grid and kept as runs of covered cells per row, so the UI draws it with a few rectangles a row.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "picker.h"
#include "scene.h"

void picker_sil_free(PickerSil* p) {
    free(p->spans);
    memset(p, 0, sizeof *p);
}

static bool sil_mesh_of(const Scene* s, int armature_obj, int i) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0 || !o->visible) return false;
    return o->parent == armature_obj || object_deform_armature(s, o) == armature_obj;
}

uint64_t picker_sil_key(const Scene* s, int armature_obj) {
    if (armature_obj < 0 || armature_obj >= s->object_count) return 0;
    uint64_t h = 1469598103934665603ull;
    mat4 am = object_matrix(&s->objects[armature_obj]);
    const unsigned char* b = (const unsigned char*)am.m;
    for (size_t k = 0; k < sizeof am.m; k++) h = (h ^ b[k]) * 1099511628211ull;
    for (int i = 0; i < s->object_count; i++) {
        if (!sil_mesh_of(s, armature_obj, i)) continue;
        const Object* o = &s->objects[i];
        mat4 m = object_matrix(o);
        b = (const unsigned char*)m.m;
        for (size_t k = 0; k < sizeof m.m; k++) h = (h ^ b[k]) * 1099511628211ull;
        h = (h ^ (uint64_t)(uint32_t)i) * 1099511628211ull;
        h = (h ^ (uint64_t)s->meshes[o->mesh].revision) * 1099511628211ull;
        h = (h ^ (uint64_t)s->meshes[o->mesh].vert_count) * 1099511628211ull;
    }
    return h ? h : 1;
}

// One triangle into the mask: the cells whose centers it covers (either winding).
static void sil_tri(uint8_t* mask, int cols, int rows, const float* a, const float* b, const float* c) {
    float x0 = fminf(a[0], fminf(b[0], c[0])), x1 = fmaxf(a[0], fmaxf(b[0], c[0]));
    float y0 = fminf(a[1], fminf(b[1], c[1])), y1 = fmaxf(a[1], fmaxf(b[1], c[1]));
    int i0 = (int)floorf(x0), i1 = (int)ceilf(x1), j0 = (int)floorf(y0), j1 = (int)ceilf(y1);
    if (i0 < 0) i0 = 0;
    if (j0 < 0) j0 = 0;
    if (i1 > cols - 1) i1 = cols - 1;
    if (j1 > rows - 1) j1 = rows - 1;
    float area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    if (fabsf(area) < 1e-12f) { // a sliver seen edge-on: its cells along the longest edge
        if (i0 <= i1 && j0 <= j1 && (i1 - i0) * (j1 - j0) <= 4) mask[(size_t)j0 * cols + i0] = 1;
        return;
    }
    float s = area > 0.0f ? 1.0f : -1.0f;
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            float px = (float)i + 0.5f, py = (float)j + 0.5f;
            float w0 = ((b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])) * s;
            float w1 = ((c[0] - b[0]) * (py - b[1]) - (c[1] - b[1]) * (px - b[0])) * s;
            float w2 = ((a[0] - c[0]) * (py - c[1]) - (a[1] - c[1]) * (px - c[0])) * s;
            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) mask[(size_t)j * cols + i] = 1;
        }
    // a triangle thinner than a cell still marks the cell under its center
    float cx = (a[0] + b[0] + c[0]) / 3.0f, cy = (a[1] + b[1] + c[1]) / 3.0f;
    int ci = (int)cx, cj = (int)cy;
    if (ci >= 0 && ci < cols && cj >= 0 && cj < rows) mask[(size_t)cj * cols + ci] = 1;
}

bool picker_sil_build(const Scene* s, int armature_obj, int view, int rows, PickerSil* out) {
    picker_sil_free(out);
    if (armature_obj < 0 || armature_obj >= s->object_count || rows < 8) return false;
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[armature_obj]), &inv)) return false;
    // the bounds in the view's units (armature space)
    float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    size_t nverts = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!sil_mesh_of(s, armature_obj, i)) continue;
        const Object* o = &s->objects[i];
        const Mesh* m = &s->meshes[o->mesh];
        mat4 to = mat4_mul(inv, object_matrix(o));
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(to, m->co[v]);
            float u = view == PICKER_SIDE ? p.y : p.x;
            lo[0] = fminf(lo[0], u), hi[0] = fmaxf(hi[0], u);
            lo[1] = fminf(lo[1], p.z), hi[1] = fmaxf(hi[1], p.z);
        }
        nverts += m->vert_count;
    }
    if (!nverts || !(hi[0] > lo[0]) || !(hi[1] > lo[1])) return false;
    float cell = (hi[1] - lo[1]) / (float)rows;
    int cols = (int)ceilf((hi[0] - lo[0]) / cell) + 2;
    if (cols > rows * 4) { // a flat, wide character: the width sets the cells
        cols = rows * 4;
        cell = (hi[0] - lo[0]) / (float)(cols - 2);
        rows = (int)ceilf((hi[1] - lo[1]) / cell) + 2;
    } else {
        rows += 2;
    }
    out->u0 = lo[0] - cell;
    out->v0 = lo[1] - cell;
    out->cell = cell;
    out->rows = rows;
    out->cols = cols;
    uint8_t* mask = calloc((size_t)rows * cols, 1);
    if (!mask) return false;
    float inv_cell = 1.0f / cell;
    for (int i = 0; i < s->object_count; i++) {
        if (!sil_mesh_of(s, armature_obj, i)) continue;
        const Object* o = &s->objects[i];
        const Mesh* m = &s->meshes[o->mesh];
        mat4 to = mat4_mul(inv, object_matrix(o));
        float* g = malloc(sizeof(float) * 2 * (m->vert_count ? m->vert_count : 1));
        if (!g) continue;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(to, m->co[v]);
            g[v * 2] = ((view == PICKER_SIDE ? p.y : p.x) - out->u0) * inv_cell;
            g[v * 2 + 1] = (p.z - out->v0) * inv_cell;
        }
        for (uint32_t f = 0; f < m->face_count; f++) { // each face as a fan
            uint32_t st = m->face_start[f], n = m->face_size[f];
            for (uint32_t k = 1; k + 1 < n; k++)
                sil_tri(mask, cols, rows, &g[m->loops[st] * 2], &g[m->loops[st + k] * 2], &g[m->loops[st + k + 1] * 2]);
        }
        free(g);
    }
    // close the pinholes between triangles that miss cell centers (a cell with covered cells on both sides)
    for (int j = 1; j < rows - 1; j++)
        for (int i = 1; i < cols - 1; i++) {
            uint8_t* c = &mask[(size_t)j * cols + i];
            if (*c) continue;
            if ((c[-1] && c[1]) || (c[-cols] && c[cols])) *c = 2;
        }
    // runs per row
    int cap = 64;
    out->spans = malloc(sizeof(int) * 3 * (size_t)cap);
    if (!out->spans) {
        free(mask);
        return false;
    }
    for (int j = 0; j < rows; j++) {
        const uint8_t* r = &mask[(size_t)j * cols];
        for (int i = 0; i < cols;) {
            if (!r[i]) {
                i++;
                continue;
            }
            int e = i;
            while (e + 1 < cols && r[e + 1]) e++;
            if (out->nspan == cap) {
                int* ns = realloc(out->spans, sizeof(int) * 3 * (size_t)cap * 2);
                if (!ns) break;
                out->spans = ns;
                cap *= 2;
            }
            int* sp = &out->spans[out->nspan++ * 3];
            sp[0] = j, sp[1] = i, sp[2] = e;
            i = e + 1;
        }
    }
    free(mask);
    out->key = picker_sil_key(s, armature_obj);
    return out->nspan > 0;
}
