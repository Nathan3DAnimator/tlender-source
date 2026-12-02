#include "bone_shape.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"

bool bone_shape_object_ok(const Scene* s, const Object* o) {
    return (o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used) || o->type == OBJ_EMPTY;
}

static uint32_t name_hash(const char* p) {
    uint32_t h = 2166136261u;
    while (*p) h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}

bool bone_shape_resolve(const Scene* s, const Armature* a, int* out) {
    bool any = false;
    for (int b = 0; b < a->bone_count && !any; b++) any = a->bones[b].shape_object[0] != 0;
    if (!any) return false;
    uint32_t cap = 16;
    while (cap < (uint32_t)s->object_count * 2u) cap *= 2;
    int* table = malloc(sizeof *table * cap);
    for (int b = 0; b < a->bone_count; b++) out[b] = -1;
    if (!table) { // no memory: one by one
        for (int b = 0; b < a->bone_count; b++) out[b] = bone_shape_object(s, a, b);
        return true;
    }
    memset(table, 0xff, sizeof *table * cap);
    for (int i = 0; i < s->object_count; i++) {
        uint32_t k = name_hash(s->objects[i].name) & (cap - 1);
        while (table[k] >= 0 && strcmp(s->objects[table[k]].name, s->objects[i].name) != 0) k = (k + 1) & (cap - 1);
        if (table[k] < 0) table[k] = i; // the first of equal names, as the linear search
    }
    for (int b = 0; b < a->bone_count; b++) {
        const char* n = a->bones[b].shape_object;
        if (!n[0]) continue;
        uint32_t k = name_hash(n) & (cap - 1);
        while (table[k] >= 0 && strcmp(s->objects[table[k]].name, n) != 0) k = (k + 1) & (cap - 1);
        if (table[k] >= 0 && bone_shape_object_ok(s, &s->objects[table[k]])) out[b] = table[k];
    }
    free(table);
    return true;
}

int bone_shape_object(const Scene* s, const Armature* a, int b) {
    const char* n = a->bones[b].shape_object;
    if (!n[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, n) == 0) return bone_shape_object_ok(s, &s->objects[i]) ? i : -1;
    return -1;
}

// ---------------------------------------------------------------------------
// Picking
// ---------------------------------------------------------------------------

typedef struct PickBest {
    float dist, depth;
} PickBest;

static void pick_segment(const View3D* v, vec3 p0, vec3 p1, float mx, float my, PickBest* best) {
    float x0, y0, x1, y1;
    if (!view3d_project(v, p0, &x0, &y0) || !view3d_project(v, p1, &x1, &y1)) return;
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-9f ? clampf(((mx - x0) * dx + (my - y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    float cx = x0 + dx * t - mx, cy = y0 + dy * t - my, d = sqrtf(cx * cx + cy * cy);
    float depth = v3_dot(v3_sub(v3_add(p0, v3_scale(v3_sub(p1, p0), t)), v->eye), v->forward);
    if (d < best->dist || (d == best->dist && depth < best->depth)) {
        best->dist = d;
        best->depth = depth;
    }
}

bool bone_shape_pick(const Scene* s, const View3D* v, mat4 world, const Object* shape, bool solid, float mx, float my,
                     float* dist, float* depth) {
    PickBest best = { 1e30f, 0.0f };
    if (shape->type == OBJ_EMPTY) {
        float sz = shape->empty_size > 0.0f ? shape->empty_size : 1.0f;
        for (int k = 0; k < 3; k++) {
            vec3 d = v3(0, 0, 0);
            v3_set(&d, k, sz);
            pick_segment(v, mat4_mul_point(world, v3_scale(d, -1.0f)), mat4_mul_point(world, d), mx, my, &best);
        }
    } else if (shape->type == OBJ_MESH && shape->mesh >= 0) {
        const Mesh* m = &s->meshes[shape->mesh];
        if (!m->vert_count) return false;
        vec3* wp = malloc(sizeof *wp * m->vert_count);
        float(*sp)[2] = malloc(sizeof *sp * m->vert_count);
        bool* on = malloc(sizeof *on * m->vert_count);
        if (!wp || !sp || !on) {
            free(wp);
            free(sp);
            free(on);
            return false;
        }
        for (uint32_t i = 0; i < m->vert_count; i++) {
            wp[i] = mat4_mul_point(world, m->co[i]);
            on[i] = view3d_project(v, wp[i], &sp[i][0], &sp[i][1]);
        }
        for (uint32_t e = 0; e < m->edge_count + m->loose_count; e++) {
            const uint32_t* ev = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
            if (ev[0] < m->vert_count && ev[1] < m->vert_count && on[ev[0]] && on[ev[1]])
                pick_segment(v, wp[ev[0]], wp[ev[1]], mx, my, &best);
        }
        // Inside a face of a solid shape: distance 0 at the depth of the point under the mouse
        for (uint32_t f = 0; solid && f < m->face_count; f++) {
            uint32_t st = m->face_start[f], n = m->face_size[f], a0 = m->loops[st];
            for (uint32_t i = 1; i + 1 < n; i++) {
                uint32_t a1 = m->loops[st + i], a2 = m->loops[st + i + 1];
                if (!on[a0] || !on[a1] || !on[a2]) continue;
                float ax = sp[a0][0], ay = sp[a0][1], bx = sp[a1][0] - ax, by = sp[a1][1] - ay;
                float cx = sp[a2][0] - ax, cy = sp[a2][1] - ay, px = mx - ax, py = my - ay;
                float den = bx * cy - by * cx;
                if (fabsf(den) < 1e-9f) continue;
                float u = (px * cy - py * cx) / den, w = (bx * py - by * px) / den;
                if (u < 0.0f || w < 0.0f || u + w > 1.0f) continue;
                vec3 at = v3_add(wp[a0], v3_add(v3_scale(v3_sub(wp[a1], wp[a0]), u), v3_scale(v3_sub(wp[a2], wp[a0]), w)));
                float d = v3_dot(v3_sub(at, v->eye), v->forward);
                if (best.dist > 0.0f || d < best.depth) {
                    best.dist = 0.0f;
                    best.depth = d;
                }
            }
        }
        free(wp);
        free(sp);
        free(on);
    }
    if (best.dist >= 1e30f) return false;
    *dist = best.dist;
    *depth = best.depth;
    return true;
}

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

void bone_shape_mirror_object(const Scene* s, char* name, size_t cap) {
    if (!name[0]) return;
    char m[TL_NAME_LEN];
    bone_mirror_name(name, m, (int)sizeof m);
    if (strcmp(m, name) == 0) return;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, m) == 0) {
            snprintf(name, cap, "%s", m);
            return;
        }
}

void bone_shapes_object_renamed(Scene* s, const char* from, const char* to) {
    if (!from || !from[0] || strcmp(from, to) == 0) return;
    for (int a = 0; a < s->armature_cap; a++) {
        Armature* arm = &s->armatures[a];
        if (!arm->used) continue;
        for (int b = 0; b < arm->bone_count; b++)
            if (strcmp(arm->bones[b].shape_object, from) == 0)
                snprintf(arm->bones[b].shape_object, sizeof arm->bones[b].shape_object, "%s", to);
    }
}

void bone_shapes_object_removed(Scene* s, const char* name) {
    if (!name || !name[0]) return;
    for (int a = 0; a < s->armature_cap; a++) {
        Armature* arm = &s->armatures[a];
        if (!arm->used) continue;
        for (int b = 0; b < arm->bone_count; b++)
            if (strcmp(arm->bones[b].shape_object, name) == 0) arm->bones[b].shape_object[0] = '\0';
    }
}
