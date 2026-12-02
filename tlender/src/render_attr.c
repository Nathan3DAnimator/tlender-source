#include "render_attr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "mesh_attr.h"
#include "mesh_pointiness.h"
#include "rain_obj.h"
#include "kernel/kernel_rain_types.h"
#include "svm_compile.h"

static int resolve(void* user, const char* name, bool color) {
    RenderAttrs* ra = user;
    if (!name) name = "";
    if (!name[0] && !color) return -1;
    for (int i = 0; i < ra->n; i++)
        if (ra->color[i] == color && strcmp(ra->names[i], name) == 0) return i;
    if (ra->n >= RENDER_MAX_ATTRS) return -1;
    int i = ra->n++;
    snprintf(ra->names[i], sizeof ra->names[i], "%s", name);
    ra->color[i] = color;
    ra->data[i] = NULL;
    return i;
}

void render_attrs_begin(RenderAttrs* ra, size_t room) {
    memset(ra, 0, sizeof *ra);
    ra->room = room;
    svm_set_attribute_resolver(resolve, ra);
}

void render_attrs_end_compile(RenderAttrs* ra) {
    (void)ra;
    svm_set_attribute_resolver(NULL, NULL);
}

void render_attrs_no_object(RenderAttrs* ra) {
    for (int i = 0; i < ra->n; i++) {
        ra->src_mesh[i] = NULL;
        ra->src_attr[i] = NULL;
        ra->src_group[i] = -1;
        ra->src_rain[i] = NULL;
        ra->src_point[i] = false;
    }
}

static bool pointiness_of(RenderAttrs* ra, const Mesh* m) {
    uint32_t key[4] = { m->vert_count, m->topo_stamp, m->revision, m->deform_serial };
    if (ra->scratch_mesh == m && ra->scratch_co == m->co && memcmp(ra->scratch_key, key, sizeof key) == 0) return true;
    if ((size_t)m->vert_count + 1 > ra->scratch_cap) {
        float* p = realloc(ra->scratch, sizeof *p * ((size_t)m->vert_count + 1));
        if (!p) return false;
        ra->scratch = p;
        ra->scratch_cap = (size_t)m->vert_count + 1;
    }
    mesh_pointiness(m, ra->scratch); // without memory: 0.5, a flat surface
    ra->scratch_mesh = m;
    ra->scratch_co = m->co;
    memcpy(ra->scratch_key, key, sizeof key);
    return true;
}

void render_attrs_object(RenderAttrs* ra, const Mesh* eval, const Mesh* base) {
    render_attrs_no_object(ra);
    for (int i = 0; i < ra->n; i++) {
        const Mesh* owner = NULL;
        const MeshAttr* a = NULL;
        if (!ra->color[i] && strcmp(ra->names[i], RAIN_OBJ_ATTR) == 0) { // a moving object's rain (reference shape, slot, vertex)
            if (rain_obj_mesh(eval)) {
                ra->src_rain[i] = eval;
                ra->src_mesh[i] = eval;
                if (!ra->data[i]) ra->data[i] = calloc(ra->room * 12 + 1, sizeof(float));
            }
            continue;
        }
        if (!ra->color[i] && strcmp(ra->names[i], RENDER_ATTR_POINTINESS) == 0) {
            if (pointiness_of(ra, eval)) {
                ra->src_point[i] = true;
                ra->src_mesh[i] = eval;
                if (!ra->data[i]) ra->data[i] = calloc(ra->room * 12 + 1, sizeof(float));
            }
            continue;
        }
        if (ra->color[i] && !ra->names[i][0]) { // the first color attribute
            a = mesh_attr_first_color(eval);
            owner = eval;
            if (!a && base) a = mesh_attr_first_color(base), owner = base;
        } else {
            a = mesh_attr_pick(eval, base, ra->names[i], &owner);
        }
        if (a) {
            ra->src_mesh[i] = owner;
            ra->src_attr[i] = a;
        } else if (!ra->color[i]) { // a vertex group of that name (the mesh rendered has the same vertices)
            const Mesh* g = eval;
            for (int k = 0; k < 2 && ra->src_group[i] < 0; k++, g = base)
                for (int v = 0; g && v < g->vgroup_count; v++)
                    if (strcmp(g->vgroups[v].name, ra->names[i]) == 0 && g->vert_count == eval->vert_count) {
                        ra->src_group[i] = v;
                        ra->src_mesh[i] = g;
                        break;
                    }
        }
        if ((ra->src_attr[i] || ra->src_group[i] >= 0) && !ra->data[i]) ra->data[i] = calloc(ra->room * 12 + 1, sizeof(float));
    }
}

void render_attrs_triangle(RenderAttrs* ra, uint32_t ti, uint32_t face, const uint32_t corner[3]) {
    if (ti >= ra->room) return;
    for (int i = 0; i < ra->n; i++) {
        if (!ra->data[i] || !ra->src_mesh[i]) continue;
        float* d = ra->data[i] + (size_t)ti * 12;
        const Mesh* m = ra->src_mesh[i];
        for (int c = 0; c < 3; c++) {
            if (ra->src_point[i]) {
                float p = ra->scratch[m->loops[corner[c]]];
                d[c * 4] = d[c * 4 + 1] = d[c * 4 + 2] = p;
                d[c * 4 + 3] = 1.0f;
            } else if (ra->src_rain[i]) {
                if (!rain_obj_corner(m, m->loops[corner[c]], d + c * 4)) memset(d + c * 4, 0, sizeof(float) * 4);
            } else if (ra->src_attr[i]) {
                mesh_attr_corner_value(m, ra->src_attr[i], face, corner[c], d + c * 4);
            } else {
                float w = m->vgroups[ra->src_group[i]].w[m->loops[corner[c]]];
                d[c * 4] = d[c * 4 + 1] = d[c * 4 + 2] = w;
                d[c * 4 + 3] = 1.0f;
            }
        }
    }
}

uint32_t render_attrs_floats(const RenderAttrs* ra, uint32_t ntris) {
    uint32_t n = 1 + (uint32_t)ra->n;
    for (int i = 0; i < ra->n; i++)
        if (ra->data[i]) n += ntris * 12;
    return n;
}

void render_attrs_write(const RenderAttrs* ra, float* kf, uint32_t off, uint32_t ntris) {
    int32_t v = ra->n;
    memcpy(&kf[off], &v, sizeof v);
    uint32_t at = off + 1 + (uint32_t)ra->n;
    for (int i = 0; i < ra->n; i++) {
        int32_t base = ra->data[i] ? (int32_t)at : -1;
        memcpy(&kf[off + 1 + i], &base, sizeof base);
        if (!ra->data[i]) continue;
        memcpy(&kf[at], ra->data[i], sizeof(float) * 12 * (size_t)ntris);
        at += ntris * 12;
    }
}

void render_attrs_free(RenderAttrs* ra) {
    for (int i = 0; i < ra->n; i++) free(ra->data[i]);
    free(ra->scratch);
    memset(ra, 0, sizeof *ra);
}
