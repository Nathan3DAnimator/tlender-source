#include "scene.h"

#include "geonodes.h"
#include "shgroup.h"
#include "texgraph.h"
#include "shots.h"
#include "takes.h"
#include "history.h"
#include "usd_layers.h"
#include "skin_layers.h"
#include "pose_interp.h"
#include "platform.h"
#include "scene_eval.h"
#include "sequencer.h"
#include "volume_object.h"
#include "scene_set.h"
#include "scene_embed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animgraph.h"
#include "channel_set.h"
#include "nla.h"
#include "bone_shape.h"
#include "crowd.h"
#include "i18n.h"
#include "imagelib.h"
#include "io_abc.h"
#include "shapekey.h"
#include "sim.h"
#include "simnodes.h"
#include "texpaint.h"
#include "destruction.h"
#include "foliage.h"
#include "modifier_eval.h"
#include "mesh_attr.h"
#include "rigphys.h"
#include "pipeline.h"
#include "rain.h"
#include "movieclip.h"
#include "drawover.h"

// ---------------------------------------------------------------------------
// Primitives (same default dimensions as Blender's Add > Mesh menu)
// ---------------------------------------------------------------------------

static void quad(Mesh* m, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t v[4] = { a, b, c, d };
    mesh_add_face(m, v, 4);
}

static void tri(Mesh* m, uint32_t a, uint32_t b, uint32_t c) {
    uint32_t v[3] = { a, b, c };
    mesh_add_face(m, v, 3);
}

static void build_plane(Mesh* m, float h) { // h: half the size (1 for Blender's default of 2 m)
    uint32_t a = mesh_add_vert(m, v3(-h, -h, 0)), b = mesh_add_vert(m, v3(h, -h, 0));
    uint32_t c = mesh_add_vert(m, v3(h, h, 0)), d = mesh_add_vert(m, v3(-h, h, 0));
    quad(m, a, b, c, d);
}

static void build_cube(Mesh* m, float h) {
    uint32_t v[8];
    for (int i = 0; i < 8; i++) {
        float x = (i == 1 || i == 2 || i == 5 || i == 6) ? h : -h;
        float y = (i == 2 || i == 3 || i == 6 || i == 7) ? h : -h;
        float z = i >= 4 ? h : -h;
        v[i] = mesh_add_vert(m, v3(x, y, z));
    }
    quad(m, v[0], v[3], v[2], v[1]); // bottom
    quad(m, v[4], v[5], v[6], v[7]); // top
    quad(m, v[0], v[1], v[5], v[4]); // front (-Y)
    quad(m, v[2], v[3], v[7], v[6]); // back (+Y)
    quad(m, v[1], v[2], v[6], v[5]); // right (+X)
    quad(m, v[3], v[0], v[4], v[7]); // left (-X)
}

static void build_uv_sphere(Mesh* m, int segments, int rings, float radius) {
    uint32_t top = mesh_add_vert(m, v3(0, 0, radius));
    uint32_t first = m->vert_count;
    for (int i = 1; i < rings; i++) {
        float theta = TL_PI * (float)i / (float)rings;
        for (int j = 0; j < segments; j++) {
            float phi = 2.0f * TL_PI * (float)j / (float)segments;
            mesh_add_vert(m, v3(radius * sinf(theta) * cosf(phi), radius * sinf(theta) * sinf(phi), radius * cosf(theta)));
        }
    }
    uint32_t bottom = mesh_add_vert(m, v3(0, 0, -radius));
#define RING(i, j) (first + (uint32_t)((i) - 1) * (uint32_t)segments + (uint32_t)((j) % segments))
    for (int j = 0; j < segments; j++) tri(m, top, RING(1, j), RING(1, j + 1));
    for (int i = 1; i < rings - 1; i++)
        for (int j = 0; j < segments; j++) quad(m, RING(i, j), RING(i + 1, j), RING(i + 1, j + 1), RING(i, j + 1));
    for (int j = 0; j < segments; j++) tri(m, bottom, RING(rings - 1, j + 1), RING(rings - 1, j));
#undef RING
}

static void build_ico_sphere(Mesh* m, int subdivisions, float radius) {
    const float t = (1.0f + sqrtf(5.0f)) * 0.5f;
    vec3 pts[12] = { { -1, t, 0 }, { 1, t, 0 }, { -1, -t, 0 }, { 1, -t, 0 }, { 0, -1, t }, { 0, 1, t },
                     { 0, -1, -t }, { 0, 1, -t }, { t, 0, -1 }, { t, 0, 1 }, { -t, 0, -1 }, { -t, 0, 1 } };
    static const int base_faces[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 },
                                           { 1, 5, 9 }, { 5, 11, 4 }, { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 },
                                           { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 }, { 3, 8, 9 },
                                           { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };
    // Work mesh on the unit sphere; each pass splits every triangle in four.
    Mesh w;
    mesh_reset(&w);
    for (int i = 0; i < 12; i++) mesh_add_vert(&w, v3_norm(pts[i]));
    for (int i = 0; i < 20; i++) tri(&w, (uint32_t)base_faces[i][0], (uint32_t)base_faces[i][1], (uint32_t)base_faces[i][2]);
    for (int s = 0; s < subdivisions; s++) {
        Mesh next;
        mesh_reset(&next);
        for (uint32_t i = 0; i < w.vert_count; i++) mesh_add_vert(&next, w.co[i]);
        // Midpoint cache: (lo, hi, index) triples
        uint32_t cap = w.face_count * 3, nm = 0;
        uint32_t(*mids)[3] = malloc(sizeof *mids * cap);
        for (uint32_t f = 0; f < w.face_count; f++) {
            const uint32_t* fv = w.loops + w.face_start[f];
            uint32_t mid[3];
            for (int e = 0; e < 3; e++) {
                uint32_t a = fv[e], b = fv[(e + 1) % 3];
                uint32_t lo = a < b ? a : b, hi = a < b ? b : a, found = UINT32_MAX;
                for (uint32_t k = 0; k < nm; k++)
                    if (mids[k][0] == lo && mids[k][1] == hi) { found = mids[k][2]; break; }
                if (found == UINT32_MAX) {
                    found = mesh_add_vert(&next, v3_norm(v3_scale(v3_add(w.co[lo], w.co[hi]), 0.5f)));
                    mids[nm][0] = lo; mids[nm][1] = hi; mids[nm][2] = found;
                    nm++;
                }
                mid[e] = found;
            }
            tri(&next, fv[0], mid[0], mid[2]);
            tri(&next, fv[1], mid[1], mid[0]);
            tri(&next, fv[2], mid[2], mid[1]);
            tri(&next, mid[0], mid[1], mid[2]);
        }
        free(mids);
        mesh_free(&w);
        w = next;
    }
    for (uint32_t i = 0; i < w.vert_count; i++) mesh_add_vert(m, v3_scale(w.co[i], radius));
    for (uint32_t f = 0; f < w.face_count; f++) mesh_add_face(m, w.loops + w.face_start[f], w.face_size[f]);
    mesh_free(&w);
}

static void build_cylinder(Mesh* m, int n, float radius, float depth) {
    uint32_t first = m->vert_count;
    for (int j = 0; j < n; j++) {
        float phi = 2.0f * TL_PI * (float)j / (float)n;
        mesh_add_vert(m, v3(radius * cosf(phi), radius * sinf(phi), -depth * 0.5f));
        mesh_add_vert(m, v3(radius * cosf(phi), radius * sinf(phi), depth * 0.5f));
    }
#define BOT(j) (first + (uint32_t)(((j) % n) * 2))
#define TOP(j) (first + (uint32_t)(((j) % n) * 2 + 1))
    for (int j = 0; j < n; j++) quad(m, BOT(j), BOT(j + 1), TOP(j + 1), TOP(j));
    uint32_t* cap = malloc(sizeof(uint32_t) * (size_t)n);
    for (int j = 0; j < n; j++) cap[j] = TOP(j);
    mesh_add_face(m, cap, (uint32_t)n);
    for (int j = 0; j < n; j++) cap[j] = BOT(n - 1 - j);
    mesh_add_face(m, cap, (uint32_t)n);
    free(cap);
#undef BOT
#undef TOP
}

static void build_cone(Mesh* m, int n, float radius, float depth) {
    uint32_t first = m->vert_count;
    for (int j = 0; j < n; j++) {
        float phi = 2.0f * TL_PI * (float)j / (float)n;
        mesh_add_vert(m, v3(radius * cosf(phi), radius * sinf(phi), -depth * 0.5f));
    }
    uint32_t apex = mesh_add_vert(m, v3(0, 0, depth * 0.5f));
    for (int j = 0; j < n; j++) tri(m, first + (uint32_t)j, first + (uint32_t)((j + 1) % n), apex);
    uint32_t* cap = malloc(sizeof(uint32_t) * (size_t)n);
    for (int j = 0; j < n; j++) cap[j] = first + (uint32_t)(n - 1 - j);
    mesh_add_face(m, cap, (uint32_t)n);
    free(cap);
}

static void build_torus(Mesh* m, int major_seg, int minor_seg, float major_r, float minor_r) {
    uint32_t first = m->vert_count;
    for (int i = 0; i < major_seg; i++) {
        float u = 2.0f * TL_PI * (float)i / (float)major_seg;
        for (int j = 0; j < minor_seg; j++) {
            float v = 2.0f * TL_PI * (float)j / (float)minor_seg;
            float r = major_r + minor_r * cosf(v);
            mesh_add_vert(m, v3(r * cosf(u), r * sinf(u), minor_r * sinf(v)));
        }
    }
#define TP(i, j) (first + (uint32_t)(((i) % major_seg) * minor_seg + ((j) % minor_seg)))
    for (int i = 0; i < major_seg; i++)
        for (int j = 0; j < minor_seg; j++) quad(m, TP(i, j), TP(i + 1, j), TP(i + 1, j + 1), TP(i, j + 1));
#undef TP
}

// ---------------------------------------------------------------------------
// Default UV maps (laid out like Blender's primitives), set on faces in build order
// ---------------------------------------------------------------------------

static void set_uv(Mesh* m, uint32_t f, uint32_t corner, float u, float v) {
    m->uv[m->face_start[f] + corner][0] = u;
    m->uv[m->face_start[f] + corner][1] = v;
}

static void square_uv(Mesh* m, uint32_t f, float u0, float v0, float size) {
    set_uv(m, f, 0, u0, v0);
    set_uv(m, f, 1, u0 + size, v0);
    set_uv(m, f, 2, u0 + size, v0 + size);
    set_uv(m, f, 3, u0, v0 + size);
}

static void circle_uv(Mesh* m, uint32_t f, float cu, float cv, float r, bool reverse) {
    uint32_t n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) {
        float a = 2.0f * TL_PI * (float)(reverse ? n - 1 - i : i) / (float)n;
        set_uv(m, f, i, cu + r * cosf(a), cv + (reverse ? -r : r) * sinf(a));
    }
}

static void uv_sphere_uvs(Mesh* m, uint32_t f, int segments, int rings) {
    float s = (float)segments, r = (float)rings;
    for (int j = 0; j < segments; j++, f++) {
        set_uv(m, f, 0, (j + 0.5f) / s, 1.0f);
        set_uv(m, f, 1, j / s, 1.0f - 1.0f / r);
        set_uv(m, f, 2, (j + 1) / s, 1.0f - 1.0f / r);
    }
    for (int i = 1; i < rings - 1; i++)
        for (int j = 0; j < segments; j++, f++) {
            set_uv(m, f, 0, j / s, 1.0f - i / r);
            set_uv(m, f, 1, j / s, 1.0f - (i + 1) / r);
            set_uv(m, f, 2, (j + 1) / s, 1.0f - (i + 1) / r);
            set_uv(m, f, 3, (j + 1) / s, 1.0f - i / r);
        }
    for (int j = 0; j < segments; j++, f++) {
        set_uv(m, f, 0, (j + 0.5f) / s, 0.0f);
        set_uv(m, f, 1, (j + 1) / s, 1.0f / r);
        set_uv(m, f, 2, j / s, 1.0f / r);
    }
}

static void assign_primitive_uvs(Mesh* m, PrimitiveType type, const PrimParams* p) {
    switch (type) {
    case PRIM_PLANE: square_uv(m, 0, 0.0f, 0.0f, 1.0f); break;
    case PRIM_CUBE: { // the cross of Blender's default cube
        static const float at[6][2] = { { 0.375f, 0.0f }, { 0.375f, 0.5f }, { 0.375f, 0.25f },
                                        { 0.375f, 0.75f }, { 0.625f, 0.5f }, { 0.125f, 0.5f } };
        for (uint32_t f = 0; f < 6; f++) square_uv(m, f, at[f][0], at[f][1], 0.25f);
        break;
    }
    case PRIM_UV_SPHERE: uv_sphere_uvs(m, 0, p->segments, p->rings); break;
    case PRIM_CYLINDER: {
        uint32_t n = (uint32_t)p->segments;
        float fn = (float)n;
        for (uint32_t j = 0; j < n; j++) {
            float u0 = j / fn, u1 = (j + 1) / fn;
            set_uv(m, j, 0, u0, 0.0f);
            set_uv(m, j, 1, u1, 0.0f);
            set_uv(m, j, 2, u1, 0.5f);
            set_uv(m, j, 3, u0, 0.5f);
        }
        circle_uv(m, n, 0.25f, 0.75f, 0.24f, false);
        circle_uv(m, n + 1, 0.75f, 0.75f, 0.24f, true);
        break;
    }
    case PRIM_CONE: {
        uint32_t n = (uint32_t)p->segments;
        float fn = (float)n;
        for (uint32_t j = 0; j < n; j++) {
            set_uv(m, j, 0, j / fn, 0.0f);
            set_uv(m, j, 1, (j + 1) / fn, 0.0f);
            set_uv(m, j, 2, (j + 0.5f) / fn, 0.5f);
        }
        circle_uv(m, n, 0.5f, 0.75f, 0.24f, true);
        break;
    }
    case PRIM_TORUS: {
        uint32_t nu = (uint32_t)p->segments, nv = (uint32_t)p->rings;
        float fu = (float)nu, fv = (float)nv;
        for (uint32_t i = 0, f = 0; i < nu; i++)
            for (uint32_t j = 0; j < nv; j++, f++) {
                set_uv(m, f, 0, i / fu, j / fv);
                set_uv(m, f, 1, (i + 1) / fu, j / fv);
                set_uv(m, f, 2, (i + 1) / fu, (j + 1) / fv);
                set_uv(m, f, 3, i / fu, (j + 1) / fv);
            }
        break;
    }
    case PRIM_ICO_SPHERE: // spherical projection, faces across the seam wrapped
        for (uint32_t f = 0; f < m->face_count; f++) {
            float u[3], v[3];
            for (uint32_t k = 0; k < 3; k++) {
                vec3 p = v3_norm(m->co[m->loops[m->face_start[f] + k]]);
                u[k] = 0.5f + atan2f(p.y, p.x) / (2.0f * TL_PI);
                v[k] = 0.5f + asinf(clampf(p.z, -1.0f, 1.0f)) / TL_PI;
            }
            float umax = fmaxf(u[0], fmaxf(u[1], u[2]));
            for (uint32_t k = 0; k < 3; k++) {
                if (umax - u[k] > 0.5f) u[k] += 1.0f;
                set_uv(m, f, k, u[k], v[k]);
            }
        }
        break;
    default: break;
    }
}

const char* primitive_name(PrimitiveType type) {
    switch (type) {
    case PRIM_PLANE: return "Plane";
    case PRIM_CUBE: return "Cube";
    case PRIM_UV_SPHERE: return "Sphere";
    case PRIM_ICO_SPHERE: return "Icosphere";
    case PRIM_CYLINDER: return "Cylinder";
    case PRIM_CONE: return "Cone";
    case PRIM_TORUS: return "Torus";
    default: return "Mesh";
    }
}

// --- Growing arrays: doubled when full; new elements are zeroed -------------------------------------------------

static bool grow_array(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int nc = *cap > 0 ? *cap : 16;
    while (nc < need) nc = nc > (1 << 29) ? need : nc * 2;
    void* q = realloc(*p, (size_t)nc * elem);
    if (!q) return false;
    memset((char*)q + (size_t)*cap * elem, 0, (size_t)(nc - *cap) * elem);
    *p = q;
    *cap = nc;
    return true;
}

bool scene_reserve_objects(Scene* s, int count) {
    return grow_array((void**)&s->objects, &s->object_cap, count, sizeof *s->objects);
}
bool scene_reserve_meshes(Scene* s, int count) {
    return grow_array((void**)&s->meshes, &s->mesh_cap, count, sizeof *s->meshes);
}
bool scene_reserve_materials(Scene* s, int count) {
    return grow_array((void**)&s->materials, &s->material_cap, count, sizeof *s->materials);
}

int scene_alloc_mesh(Scene* s) {
    // Free slots are reused from the start, so indices stay small; a full array grows.
    for (int i = s->mesh_hint; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used) {
            mesh_reset(&s->meshes[i]);
            if (s->history) history_remove(s, i); // MI29: a reused slot is a new mesh, without the old one's history
            s->mesh_hint = i + 1;
            return i;
        }
    }
    int i = s->mesh_cap;
    for (int k = 0; k < s->mesh_hint && k < s->mesh_cap; k++)
        if (!s->meshes[k].used) {
            i = k;
            break;
        }
    if (i == s->mesh_cap && !scene_reserve_meshes(s, s->mesh_cap + 1)) return -1;
    mesh_reset(&s->meshes[i]);
    if (s->history) history_remove(s, i); // MI29
    s->mesh_hint = i + 1;
    return i;
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

// Unique object name: the stem if free, else stem.NNN with the lowest free number, like Blender. One pass over the
// objects (a scene may hold very many): the numbers in use are marked in a bitmap.
// The names of new objects: Blender's ("Cube", "Cube.001") or Maya's ("pCube1", "pCube2"; plan item MI24). Set by the
// interface profile in use; the scene's files are the same either way (a name is just a name).
static int g_name_style;

void scene_set_name_style(int style) { g_name_style = style == SCENE_NAMES_MAYA ? SCENE_NAMES_MAYA : SCENE_NAMES_BLENDER; }
int scene_name_style(void) { return g_name_style; }

// Maya: the kind's own stem ("Cube" -> "pCube") and the lowest free number right after it, from 1.
static void maya_unique_name(const Scene* s, const char* base, char* out, int except) {
    static const char* const MAP[][2] = {
        { "Plane", "pPlane" },       { "Cube", "pCube" },       { "Sphere", "pSphere" },   { "Icosphere", "pSolid" },
        { "Cylinder", "pCylinder" }, { "Cone", "pCone" },       { "Torus", "pTorus" },     { "Mesh", "polySurface" },
        { "Empty", "locator" },      { "Camera", "camera" },    { "Light", "pointLight" }, { "Armature", "joint" },
        { "Group", "group" },        { "Curve", "curve" },      { "Circle", "nurbsCircle" },
    };
    char stem[TL_NAME_LEN];
    snprintf(stem, sizeof stem, "%.50s", base);
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9') stem[len - 4] = '\0'; // "Cube.001"
    len = strlen(stem);
    while (len > 1 && stem[len - 1] >= '0' && stem[len - 1] <= '9') stem[--len] = '\0'; // a copy of "pCube1" is "pCube2"
    for (size_t i = 0; i < sizeof MAP / sizeof MAP[0]; i++)
        if (strcmp(stem, MAP[i][0]) == 0) snprintf(stem, sizeof stem, "%s", MAP[i][1]);
    for (int k = 1; k <= s->object_count + 1; k++) {
        snprintf(out, TL_NAME_LEN, "%s%d", stem, k);
        bool taken = false;
        for (int i = 0; i < s->object_count && !taken; i++) taken = i != except && strcmp(s->objects[i].name, out) == 0;
        if (!taken) return;
    }
}

static void unique_name(const Scene* s, const char* base, char* out, int except) {
    if (g_name_style == SCENE_NAMES_MAYA) {
        maya_unique_name(s, base, out, except);
        return;
    }
    // Strip an existing ".NNN" suffix so copies of "Cube.001" become "Cube.002".
    char stem[TL_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base);
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    len = strlen(stem);
    int bits = s->object_count + 2; // one of 1..object_count+1 is always free
    uint8_t* used = calloc((size_t)(bits + 7) / 8, 1);
    bool stem_taken = false;
    for (int i = 0; i < s->object_count; i++) {
        if (i == except) continue;
        const char* n = s->objects[i].name;
        if (strncmp(n, stem, len) != 0) continue;
        if (n[len] == '\0') {
            stem_taken = true;
        } else if (n[len] == '.' && used) {
            char* end = NULL;
            long k = strtol(n + len + 1, &end, 10);
            if (end && *end == '\0' && end - (n + len + 1) >= 3 && k > 0 && k < bits) used[k >> 3] |= (uint8_t)(1 << (k & 7));
        }
    }
    snprintf(out, TL_NAME_LEN, "%s", stem);
    if (stem_taken) {
        int k = 1;
        while (used && k < bits - 1 && (used[k >> 3] & (1 << (k & 7)))) k++;
        snprintf(out, TL_NAME_LEN, "%s.%03d", stem, k);
    }
    free(used);
}

void scene_unique_object_name(const Scene* s, const char* base, char* out) { unique_name(s, base ? base : "", out, -1); }

void scene_rename_object(Scene* s, int index, const char* name) {
    if (index < 0 || index >= s->object_count || !name || !name[0]) return;
    bool taken = false;
    for (int i = 0; i < s->object_count && !taken; i++) taken = i != index && strcmp(s->objects[i].name, name) == 0;
    char out[TL_NAME_LEN];
    if (taken) unique_name(s, name, out, index); // like Blender: the lowest free "name.NNN"
    else snprintf(out, sizeof out, "%s", name);
    char old[TL_NAME_LEN];
    memcpy(old, s->objects[index].name, sizeof old);
    memcpy(s->objects[index].name, out, sizeof out);
    rig_object_renamed(s, old, out); // constraint targets name their objects
    shots_object_renamed(s, old, out); // the shots name their cameras
    markers_object_renamed(s, old, out); // and the camera markers (Ctrl+B)
    if (strcmp(s->camera, old) == 0) snprintf(s->camera, sizeof s->camera, "%s", out); // and the scene camera
    takes_object_renamed(s, old, out); // and the takes their cameras and objects
    channel_sets_rename_object(s, old, out);
    for (int i = 0; i < s->curve_cap; i++) { // and curves their bevel and taper objects
        Curve* cu = &s->curves[i];
        if (!cu->used) continue;
        if (strcmp(cu->bevel_object, old) == 0) snprintf(cu->bevel_object, sizeof cu->bevel_object, "%s", out);
        if (strcmp(cu->taper_object, old) == 0) snprintf(cu->taper_object, sizeof cu->taper_object, "%s", out);
    }
    bone_shapes_object_renamed(s, old, out); // and so do custom bone shapes
    hair_objects_renamed(s, old, out);      // and hair their surface and instanced objects
    texpaint_object_renamed(s, old, out);   // and texturing projects their mesh
    destruction_object_renamed(s, old, out); // and destruction its source, pieces and debris
    simtree_object_renamed(s, old, out);    // and the simulation nodes their objects
    crowdtree_object_renamed(s, old, out);  // and the crowd nodes theirs (characters, ground, targets, repellers)
    foliage_object_renamed(s, old, out);     // and plants their object and trunk
    scene_retopo_object_renamed(&s->retopo, old, out); // and the Retopology workspace its target and retopo mesh
    pipeline_object_renamed(s, old, out); // and the pipeline its linked objects
    for (int i = 0; i < s->object_count; i++) // and cameras their focus object
        if (strcmp(s->objects[i].cam.focus_object, old) == 0)
            snprintf(s->objects[i].cam.focus_object, sizeof s->objects[i].cam.focus_object, "%s", out);
}

Object* scene_new_object(Scene* s, ObjectType type, const char* base_name, vec3 at) {
    if (!scene_reserve_objects(s, s->object_count + 1)) return NULL;
    Object* o = &s->objects[s->object_count];
    memset(o, 0, sizeof *o);
    if (base_name) unique_name(s, base_name, o->name, -1);
    o->type = type;
    o->loc = at;
    o->scale = v3(1, 1, 1);
    o->color[0] = o->color[1] = o->color[2] = 0.8f;
    o->visible = true;
    o->instance_collection = -1;
    o->mesh = -1;
    o->cam_lens_mm = 50.0f;
    camera_settings_default(&o->cam);
    o->light_power_w = 1000.0f;
    o->light_color[0] = o->light_color[1] = o->light_color[2] = 1.0f;
    o->light_radius = 0.1f;
    o->light_type = LIGHT_POINT;
    o->light_spot_size = TL_DEG2RAD(45.0f);
    o->light_spot_blend = 0.15f;
    o->light_angle = TL_DEG2RAD(0.526f);
    o->light_shape = AREA_SQUARE;
    o->light_size = o->light_size_y = 1.0f;
    for (int k = 0; k < TL_MAX_SLOTS; k++) o->mat_slots[k] = -1;
    o->parent = -1;
    o->parent_inv = mat4_identity();
    o->parent_mat = mat4_identity();
    o->armature = -1;
    o->curve = -1;
    o->hair = -1;
    o->deform_armature = -1;
    o->volume = -1;
    o->gpencil = -1;
    o->empty_size = 1.0f;
    snprintf(o->deform_name, sizeof o->deform_name, "Armature");
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) o->layer_action[l] = -1;
    o->anim_graph = -1;
    phys_field_defaults(&o->field, FIELD_NONE);
    phys_collision_defaults(&o->collision);
    light_settings_defaults(&o->lx);
    object_rain_default(&o->rain);
    keyplane_default(&o->keyplane);
    s->object_count++;
    scene_colls_object_added(s, s->object_count - 1); // into the active collection
    return o;
}

void render_settings_default(RenderSettings* r) {
    // Blender defaults, except the samples (64: Blender has 4096 with adaptive sampling).
    r->res_x = 1920;
    r->res_y = 1080;
    r->res_percent = 100;
    r->samples = 64;
    r->max_bounces = 4;
    // Light Paths (Blender defaults)
    r->diffuse_bounces = 4;
    r->glossy_bounces = 4;
    r->transmission_bounces = 12;
    r->volume_bounces = 0;
    r->transparent_bounces = 8;
    r->world_volume = -1;
    r->volume_step = 0.1f;
    r->volume_max_steps = 1024;
    r->exposure = 0.0f;
    r->view_transform = VIEW_AGX; // Blender 4.0+
    r->look = LOOK_NONE;
    r->gamma = 1.0f;
    r->world_color[0] = r->world_color[1] = r->world_color[2] = 0.0508f; // Blender's default World color
    r->world_strength = 1.0f;
    r->device = RENDER_GPU;
    r->denoise = 1;
    r->engine = RENDER_ENGINE_RT;
    r->x_min_samples = 16;
    r->x_threshold = 0.01f; // Redshift's Unified Sampling threshold
    r->light_tree = 1;      // Cycles' default
    r->adaptive = 0;        // the Ray Tracing's: off (bench-adaptive: at 64-1024 samples it saves nothing, the check costs)
    r->x_gi_cache = 1;
    r->x_cache_radius = 8.0f;
    r->x_cache_passes = 32;
    rt_settings_default(&r->rt);
    fog_settings_defaults(&r->fog);
    for (int e = 0; e < DLSS_ENGINES; e++) dlss_settings_default(&r->dlss[e]);
    output_settings_default(&r->out);
    // Motion blur: Blender's defaults (off, half a frame centered on it, a flat shutter; Cycles' 1 motion step)
    r->motion_blur = false;
    r->mb_shutter = 0.5f;
    r->mb_position = MB_POSITION_CENTER;
    r->mb_steps = 1;
    r->mb_rolling = MB_ROLLING_NONE;
    r->mb_rolling_duration = 0.1f;
    for (int i = 0; i < MB_CURVE_POINTS; i++) r->mb_curve[i] = 1.0f;
    r->pass_vector = false;
    r->filter_type = PIXEL_FILTER_BLACKMAN_HARRIS; // Cycles' defaults
    r->filter_width = 1.5f;
    r->denoise_prefilter = DENOISE_PREFILTER_ACCURATE;
    r->denoise_temporal = true;
}

void scene_init_empty(Scene* s) {
    memset(s, 0, sizeof *s);
    simtree_runtime_reset(s); // a scene at this address before: nothing of it was synced here
    s->active = -1;
    s->scene_anim_action = -1;
    s->use_compositing = true; // Blender's Post Processing > Compositing (runs once a tree exists)
    s->use_sequencer = true;   // ... > Sequencer (renders the edit once it has picture strips)
    render_settings_default(&s->render);
    s->frame_start = 1;
    s->frame_end = 250;
    s->frame_current = 1;
    s->fps = 24.0f;
    s->preview_start = 1;
    s->preview_end = 250;
    s->pivot_point = PIVOT_MEDIAN;
    s->auto_merge_dist = 0.001f;
    snap_settings_default(&s->snap);
    s->gravity = v3(0.0f, 0.0f, -9.81f); // Blender's scene.gravity
    s->use_gravity = true;
    rigid_world_defaults(&s->rigid);
    scene_retopo_defaults(&s->retopo);
    scene_lighting_defaults(&s->lighting);
    safe_areas_default(&s->safe_areas);
    lighting_gobo_register(); // generated gobos are images the render reads
    anim_layers_reset(s);
}

void prim_params_default(PrimitiveType type, PrimParams* p) {
    memset(p, 0, sizeof *p);
    p->size = 2.0f; // Blender's defaults (the values mesh_build_primitive always used)
    p->radius = 1.0f;
    p->depth = 2.0f;
    p->minor_radius = 0.25f;
    switch (type) {
    case PRIM_UV_SPHERE: p->segments = 32, p->rings = 16; break;
    case PRIM_ICO_SPHERE: p->subdivisions = 1; break; // Blender's "subdivisions 2": one split pass, 42 vertices
    case PRIM_CYLINDER:
    case PRIM_CONE: p->segments = 32; break;
    case PRIM_TORUS: p->segments = 48, p->rings = 12; break;
    default: break;
    }
}

void prim_params_clamp(PrimitiveType type, PrimParams* p) {
    float min = 1e-4f;
    if (!(p->size >= min)) p->size = min;
    if (!(p->radius >= min)) p->radius = min;
    if (!(p->depth >= min)) p->depth = min;
    if (!(p->minor_radius >= min)) p->minor_radius = min;
    int smin = type == PRIM_UV_SPHERE || type == PRIM_TORUS || type == PRIM_CYLINDER || type == PRIM_CONE ? 3 : 0;
    if (p->segments < smin) p->segments = smin;
    if (p->segments > 512) p->segments = 512;
    int rmin = type == PRIM_UV_SPHERE ? 2 : type == PRIM_TORUS ? 3 : 0;
    if (p->rings < rmin) p->rings = rmin;
    if (p->rings > 512) p->rings = 512;
    if (p->subdivisions < 0) p->subdivisions = 0;
    if (p->subdivisions > 6) p->subdivisions = 6;
}

void mesh_build_primitive_params(Mesh* m, PrimitiveType type, const PrimParams* params) {
    PrimParams p = *params;
    prim_params_clamp(type, &p);
    switch (type) {
    case PRIM_PLANE: build_plane(m, p.size * 0.5f); break;
    case PRIM_CUBE: build_cube(m, p.size * 0.5f); break;
    case PRIM_UV_SPHERE: build_uv_sphere(m, p.segments, p.rings, p.radius); break;
    case PRIM_ICO_SPHERE: build_ico_sphere(m, p.subdivisions, p.radius); break;
    case PRIM_CYLINDER: build_cylinder(m, p.segments, p.radius, p.depth); break;
    case PRIM_CONE: build_cone(m, p.segments, p.radius, p.depth); break;
    case PRIM_TORUS: build_torus(m, p.segments, p.rings, p.radius, p.minor_radius); break;
    default: build_cube(m, p.size * 0.5f); break;
    }
    assign_primitive_uvs(m, type < PRIM_COUNT ? type : PRIM_CUBE, &p);
    mesh_rebuild(m);
}

void mesh_build_primitive(Mesh* m, PrimitiveType type) {
    PrimParams p;
    prim_params_default(type < PRIM_COUNT ? type : PRIM_CUBE, &p);
    mesh_build_primitive_params(m, type, &p);
}

int scene_add_primitive(Scene* s, PrimitiveType type, vec3 at) {
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Mesh* m = &s->meshes[mi];
    mesh_build_primitive(m, type);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, primitive_name(type), at);
    o->mesh = mi;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

int scene_add_uv_sphere(Scene* s, int segments, int rings, float radius, vec3 at) {
    if (segments < 3 || rings < 2 || !scene_reserve_objects(s, s->object_count + 1)) return -1;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    build_uv_sphere(&s->meshes[mi], segments, rings, radius);
    uv_sphere_uvs(&s->meshes[mi], 0, segments, rings);
    mesh_rebuild(&s->meshes[mi]);
    s->meshes[mi].refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Sphere", at);
    o->mesh = mi;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

int scene_add_camera(Scene* s, vec3 at, vec3 rot) {
    Object* o = scene_new_object(s, OBJ_CAMERA, "Camera", at);
    if (!o) return -1;
    o->rot = rot;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

void scene_view_capture(SceneViewState* out, const Scene* s) {
    memset(out, 0, sizeof *out);
    memcpy(out->camera, s->camera, sizeof out->camera);
    out->view_transform = s->render.view_transform;
    out->look = s->render.look;
    out->render = s->render;
}

void scene_view_restore(Scene* s, const SceneViewState* st) {
    memcpy(s->camera, st->camera, sizeof s->camera);
    s->render.view_transform = st->view_transform;
    s->render.look = st->look;
#define KEEP(f) s->render.f = st->render.f
    KEEP(res_x), KEEP(res_y), KEEP(res_percent), KEEP(samples), KEEP(engine), KEEP(device);
    KEEP(max_bounces), KEEP(diffuse_bounces), KEEP(glossy_bounces), KEEP(transmission_bounces), KEEP(volume_bounces);
    KEEP(transparent_bounces), KEEP(volume_step), KEEP(volume_max_steps), KEEP(gamma);
    KEEP(denoise), KEEP(denoise_prefilter), KEEP(denoise_temporal), KEEP(adaptive), KEEP(x_min_samples), KEEP(x_threshold);
    KEEP(light_tree), KEEP(x_gi_cache), KEEP(x_cache_radius), KEEP(x_cache_passes), KEEP(filter_type), KEEP(filter_width);
    KEEP(motion_blur), KEEP(mb_shutter), KEEP(mb_position), KEEP(mb_steps);
#undef KEEP
}

int scene_camera_object(const Scene* s) {
    if (!s->camera[0]) return -1;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (strcmp(o->name, s->camera) == 0) return o->type == OBJ_CAMERA && !o->hide_render ? i : -1;
    }
    return -1;
}

void scene_set_camera(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) s->camera[0] = 0;
    else snprintf(s->camera, sizeof s->camera, "%s", s->objects[object].name);
}

int scene_add_light(Scene* s, vec3 at) {
    Object* o = scene_new_object(s, OBJ_LIGHT, "Light", at);
    if (!o) return -1;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

int scene_add_light_type(Scene* s, vec3 at, int type) {
    static const char* const names[4] = { "Light", "Sun", "Spot", "Area" };
    if (type < LIGHT_POINT || type > LIGHT_AREA) type = LIGHT_POINT;
    Object* o = scene_new_object(s, OBJ_LIGHT, names[type], at);
    if (!o) return -1;
    o->light_type = type;
    if (type == LIGHT_SUN) o->light_power_w = 1.0f;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

void scene_init_default(Scene* s) {
    scene_init_empty(s);
    scene_colls_default(s); // the Scene Collection and "Collection", where the startup objects go
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    scene_add_camera(s, v3(7.3589f, -6.9258f, 4.9583f), v3(TL_DEG2RAD(63.559f), 0.0f, TL_DEG2RAD(46.692f)));
    int light = scene_add_light(s, v3(4.0762f, 1.0055f, 5.9039f));
    if (light >= 0) s->objects[light].rot = v3(TL_DEG2RAD(37.261f), TL_DEG2RAD(3.1637f), TL_DEG2RAD(106.94f));
    int mat = scene_add_material(s, "Material"); // Blender's startup cube has a Principled material
    if (cube >= 0 && mat >= 0) object_set_material(&s->objects[cube], mat);
    scene_select_only(s, cube);
}

void scene_clear(Scene* s) {
    scene_embed_runtime_free(s); // what the embedded scenes showed (before the set: it points into parked scenes)
    free(s->embeds);              // plain data (scene_embed.h)
    s->embeds = NULL;
    scene_set_free(s->scenes);    // the file's other scenes (scene_set.h)
    s->scenes = NULL;
    scene_sequencer_free(s); // the sequencer (sounds and strips)
    tracking_free(s->tracking); // the movie clips and their tracking data
    s->tracking = NULL;
    free(s->view_layers); // plain data
    s->view_layers = NULL;
    free(s->shots); // plain data (shots.h)
    s->shots = NULL;
    free(s->takes); // plain data (takes.h)
    free(s->mocap_takes); // MC1: plain data (mocap_take.h)
    s->mocap_takes = NULL;
    drawover_free(s->drawover); // AN-D: the 2D drawings
    free(s->drawover);
    s->drawover = NULL;
    history_set_free(s->history); // MI29
    s->history = NULL;
    usd_link_free(s->usd_link); // P6
    s->usd_link = NULL;
    s->takes = NULL;
    scene_masks_free(s);     // the rotoscoping masks
    free(s->comp_tree); // the compositing tree (a plain NodeTree)
    s->comp_tree = NULL;
    free(s->sim_tree); // the simulation nodes (simnodes.h), and what was synced with them
    s->sim_tree = NULL;
    simtree_runtime_reset(s);
    free(s->crowd_tree); // the crowd nodes (crowd.h); their crowds are runtime (sim_scene_freed drops them)
    s->crowd_tree = NULL;
    geogroups_free(s); // the geometry node groups (geonodes.h)
    shgroups_free(s);  // the shader node groups (shgroup.h)
    texgraphs_free(s); // the texture graphs (texgraph.h)
    geonodes_runtime_free(s);
    for (int i = 0; i < s->material_count; i++) material_free(&s->materials[i]);
    for (int i = 0; i < s->mesh_cap; i++)
        if (s->meshes[i].used) mesh_free(&s->meshes[i]);
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) armature_free(&s->armatures[i]);
    for (int i = 0; i < s->curve_cap; i++)
        if (s->curves[i].used) curve_free(&s->curves[i]);
    free(s->curves);
    for (int i = 0; i < s->hair_cap; i++)
        if (s->hairs[i].used) hair_free(&s->hairs[i]);
    free(s->hairs);
    gpencil_scene_freed(s);
    free(s->objects);
    free(s->meshes);
    free(s->materials);
    free(s->armatures);
    for (int i = 0; i < s->action_cap; i++)
        if (s->actions[i].used) action_free(&s->actions[i]);
    free(s->actions);
    anim_layers_free(s);
    free(s->graphs);
    free(s->markers);
    channel_sets_free(s->chsets);
    nla_free(s->nla);
    imagelib_free_tiles(s->images, s->image_count);
    free(s->images);
    animgraph_runtime_free(s);
    rig_data_free(&s->rig);
    rig_runtime_free(s);
    scene_eval_free(s);
    modstack_free(&s->mods);
    particles_runtime_free(s);
    particle_data_free(&s->particles);
    sim_scene_freed(s);
    rain_scene_freed(s); // the rain's map of this scene (a scene made again at the same address starts without it)
    rigid_world_free(&s->rigid);
    colls_free(&s->colls);
    texpaint_data_free(s->tex);
    s->tex = NULL;
    scene_retopo_free(&s->retopo);
    free(s->eval_order);
    free(s->eval_mark);
    free(s->sculpt);
    world_free(&s->world);
    pipeline_free(s->pipe);
    scene_init_empty(s);
}

void scene_select_only(Scene* s, int index) {
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = (i == index);
    s->active = index;
}

void scene_deselect_all(Scene* s) {
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
}

void scene_select_all(Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].visible && !s->objects[i].coll_hide_select) s->objects[i].selected = true;
}

int scene_selected_count(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) n += s->objects[i].selected ? 1 : 0;
    return n;
}

int scene_delete_selected(Scene* s, int* freed_meshes, int max_freed) {
    int n = s->object_count, freed = 0, write = 0, new_active = -1;
    int* remap = malloc(sizeof *remap * (size_t)(n ? n : 1));
    if (!remap) return 0;
    scene_update_world(s);
    for (int i = 0; i < n; i++) remap[i] = s->objects[i].selected ? -1 : write++;
    for (int i = 0; i < n; i++) // bones drawing a removed object lose their custom shape, as in Blender
        if (s->objects[i].selected) {
            bone_shapes_object_removed(s, s->objects[i].name);
            for (int k = 0; k < n; k++) // a camera focusing on it falls back to the distance, as in Blender
                if (!s->objects[k].selected && strcmp(s->objects[k].cam.focus_object, s->objects[i].name) == 0)
                    s->objects[k].cam.focus_object[0] = 0;
        }
    // Children of removed objects stay where they are, without a parent (Blender clears the relation).
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        if (o->selected || o->parent < 0 || o->parent >= n || remap[o->parent] >= 0) continue;
        mat4 world = object_matrix(o);
        o->parent = -1;
        o->parent_type = PARENT_OBJECT;
        o->parent_inv = o->parent_mat = mat4_identity();
        object_set_world_matrix(o, world);
    }
    write = 0;
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        if (o->selected) {
            if (o->mesh >= 0) {
                Mesh* m = &s->meshes[o->mesh];
                if (--m->refcount <= 0 && freed < max_freed) freed_meshes[freed++] = o->mesh;
            }
            if (o->type == OBJ_ARMATURE && o->armature >= 0 && o->armature < s->armature_cap) {
                Armature* a = &s->armatures[o->armature];
                if (--a->refcount <= 0) armature_free(a);
            }
            if (o->type == OBJ_CURVE && o->curve >= 0 && o->curve < s->curve_cap) {
                Curve* cu = &s->curves[o->curve];
                if (--cu->refcount <= 0) curve_free(cu);
            }
            if (o->type == OBJ_HAIR && o->hair >= 0 && o->hair < s->hair_cap) {
                Hair* hr = &s->hairs[o->hair];
                if (--hr->refcount <= 0) hair_free(hr);
            }
            if (o->type == OBJ_VOLUME && o->volume >= 0 && o->volume < s->volume_cap) {
                VolumeData* vd = &s->volumes[o->volume];
                if (--vd->refcount <= 0) vd->used = false;
            }
            if (o->type == OBJ_GPENCIL && o->gpencil >= 0 && o->gpencil < s->gpencil_cap) {
                GpData* gp = &s->gpencils[o->gpencil];
                if (--gp->refcount <= 0) gp_data_free(gp);
            }
            continue;
        }
        if (i == s->active) new_active = write;
        if (write != i) s->objects[write] = *o;
        write++;
    }
    for (int i = 0; i < write; i++) {
        Object* o = &s->objects[i];
        if (o->parent >= 0) o->parent = o->parent < n ? remap[o->parent] : -1;
        if (o->deform_armature >= 0) o->deform_armature = o->deform_armature < n ? remap[o->deform_armature] : -1;
    }
    rig_objects_removed(s, remap, n);
    nla_objects_removed(s, remap, n);
    mods_objects_removed(s, remap, n);
    particles_objects_removed(s, remap, n);
    rigid_objects_remapped(s, remap, n);
    scene_colls_objects_removed(s, remap, n);
    free(remap);
    s->object_count = write;
    s->active = new_active;
    scene_update_world(s);
    animgraph_runtime_reset(s); // object indices moved
    return freed;
}

int scene_duplicate_selected(Scene* s) { return scene_duplicate_selected_ex(s, false); }

int scene_duplicate_selected_ex(Scene* s, bool linked) {
    int count = s->object_count, added = 0, new_active = -1;
    if (!scene_reserve_objects(s, count + scene_selected_count(s))) return 0;
    int* copy_of = malloc(sizeof *copy_of * (size_t)(count ? count : 1)); // original -> its copy, -1
    if (!copy_of) return 0;
    for (int i = 0; i < count; i++) {
        copy_of[i] = -1;
        if (!s->objects[i].selected) continue;
        int mesh = -1, arm = -1;
        if (linked) { // Alt+D: the copy uses the same data (mesh, armature, actions)
            mesh = s->objects[i].mesh;
            arm = s->objects[i].type == OBJ_ARMATURE ? s->objects[i].armature : -1;
            if (mesh >= 0) s->meshes[mesh].refcount++;
            if (arm >= 0) s->armatures[arm].refcount++;
        } else if (s->objects[i].mesh >= 0) {
            mesh = scene_alloc_mesh(s);
            if (mesh < 0) continue;
            mesh_copy(&s->meshes[mesh], &s->meshes[s->objects[i].mesh]);
            s->meshes[mesh].refcount = 1;
        }
        if (!linked && s->objects[i].type == OBJ_ARMATURE && s->objects[i].armature >= 0) {
            arm = scene_alloc_armature(s);
            if (arm < 0 || !armature_copy(&s->armatures[arm], &s->armatures[s->objects[i].armature])) continue;
            s->armatures[arm].refcount = 1;
        }
        int cv = -1;
        if (s->objects[i].type == OBJ_CURVE && s->objects[i].curve >= 0) { // Blender duplicates the curve data too
            cv = scene_alloc_curve(s);
            if (cv < 0) continue;
            curve_free(&s->curves[cv]);
            if (!curve_copy(&s->curves[cv], &s->curves[s->objects[i].curve])) continue;
            s->curves[cv].refcount = 1;
        }
        int hr = -1;
        if (s->objects[i].type == OBJ_HAIR && s->objects[i].hair >= 0 && linked) {
            hr = s->objects[i].hair;
            s->hairs[hr].refcount++;
        } else if (s->objects[i].type == OBJ_HAIR && s->objects[i].hair >= 0) { // the hair data too (Blender's Duplicate Data: Curves)
            hr = scene_alloc_hair(s);
            if (hr < 0) continue;
            hair_free(&s->hairs[hr]);
            if (!hair_copy(&s->hairs[hr], &s->hairs[s->objects[i].hair])) continue;
            s->hairs[hr].refcount = 1;
        }
        int vol = -1;
        if (s->objects[i].type == OBJ_VOLUME && s->objects[i].volume >= 0 && linked) {
            vol = s->objects[i].volume;
            s->volumes[vol].refcount++;
        } else if (s->objects[i].type == OBJ_VOLUME && s->objects[i].volume >= 0) { // the volume data too (its own caches)
            vol = scene_alloc_volume(s);
            if (vol < 0) continue;
            s->volumes[vol] = s->volumes[s->objects[i].volume];
            s->volumes[vol].uid = volume_new_uid();
            s->volumes[vol].refcount = 1;
        }
        int gp = -1;
        if (s->objects[i].type == OBJ_GPENCIL && s->objects[i].gpencil >= 0 && linked) {
            gp = s->objects[i].gpencil;
            s->gpencils[gp].refcount++;
        } else if (s->objects[i].type == OBJ_GPENCIL && s->objects[i].gpencil >= 0) { // the data too (drawings copied on write)
            gp = scene_alloc_gpencil(s);
            if (gp < 0) continue;
            gp_data_free(&s->gpencils[gp]);
            if (!gp_data_copy(&s->gpencils[gp], &s->gpencils[s->objects[i].gpencil])) continue;
            s->gpencils[gp].uid = gp_new_uid();
            s->gpencils[gp].refcount = 1;
        }
        Object copy = s->objects[i];
        Object* o = &s->objects[s->object_count];
        *o = copy;
        unique_name(s, copy.name, o->name, -1);
        o->mesh = mesh;
        if (copy.type == OBJ_ARMATURE) o->armature = arm;
        if (copy.type == OBJ_CURVE) {
            o->curve = cv;
            o->curve_key = 0;
        }
        if (copy.type == OBJ_HAIR) o->hair = hr;
        if (copy.type == OBJ_VOLUME) o->volume = vol;
        if (copy.type == OBJ_GPENCIL) o->gpencil = gp;
        for (int l = 0; l < s->layer_count && !linked; l++) // Blender duplicates the actions too (Duplicate Data: Action)
            if (scene_action(s, copy.layer_action[l])) o->layer_action[l] = scene_copy_action(s, copy.layer_action[l]);
        s->objects[i].selected = false;
        o->selected = true;
        if (i == s->active) new_active = s->object_count;
        copy_of[i] = s->object_count;
        s->object_count++;
        added++;
    }
    // Relations inside the duplicated set point to the copies (a duplicated rig keeps its hierarchy), as in Blender.
    for (int i = 0; i < count; i++) {
        if (copy_of[i] < 0) continue;
        Object* o = &s->objects[copy_of[i]];
        if (o->parent >= 0 && o->parent < count && copy_of[o->parent] >= 0) o->parent = copy_of[o->parent];
        if (o->deform_armature >= 0 && o->deform_armature < count && copy_of[o->deform_armature] >= 0)
            o->deform_armature = copy_of[o->deform_armature];
    }
    rig_objects_duplicated(s, copy_of, count);
    nla_objects_duplicated(s, copy_of, count);
    mods_objects_duplicated(s, copy_of, count);
    particles_objects_duplicated(s, copy_of, count);
    scene_colls_objects_duplicated(s, copy_of, count);
    rigid_objects_duplicated(s, copy_of, count);
    free(copy_of);
    if (added) s->active = new_active >= 0 ? new_active : s->object_count - 1;
    scene_update_world(s);
    return added;
}

mat4 object_local_matrix(const Object* o) {
    if (!object_has_pivots(o)) return mat4_trs(o->loc, o->rot, o->scale);
    // Maya's pivots (MI31, object_pivot.h): T(loc) T(rp + rpt) R T(-rp) T(sp + spt) S T(-sp)
    mat4 sm = mat4_mul(mat4_translate(v3_add(o->scale_pivot, o->scale_pivot_t)),
                       mat4_mul(mat4_scale(o->scale), mat4_translate(v3_scale(o->scale_pivot, -1.0f))));
    mat4 rm = mat4_mul(mat4_translate(v3_add(o->rot_pivot, o->rot_pivot_t)),
                       mat4_mul(mat4_euler_xyz(o->rot), mat4_translate(v3_scale(o->rot_pivot, -1.0f))));
    return mat4_mul(mat4_translate(o->loc), mat4_mul(rm, sm));
}

mat4 object_matrix(const Object* o) {
    mat4 local = object_local_matrix(o);
    return mat4_mul(o->parent_mat, local); // the identity for a root without object constraints
}

vec3 object_world_pos(const Object* o) {
    return mat4_mul_point(o->parent_mat, o->loc);
}

void object_set_world_matrix(Object* o, mat4 world) {
    mat4 local = world, inv;
    if (mat4_inverse(o->parent_mat, &inv)) local = mat4_mul(inv, world);
    mat4 rot;
    mat4_decompose(local, &o->loc, &rot, &o->scale);
    o->rot = mat4_to_euler_compat(rot, o->rot);
    if (object_has_pivots(o)) { // MI31: the pivots add a translation of their own; the location is what is left
        Object at = *o;
        at.loc = v3(0, 0, 0);
        mat4 k = object_local_matrix(&at);
        o->loc = v3_sub(o->loc, v3(k.m[12], k.m[13], k.m[14]));
    }
}

// Bounds of the bones (posed), in armature space.
static bool armature_bounds(const Armature* a, vec3* lo, vec3* hi) {
    if (!a || a->bone_count == 0) return false;
    *lo = v3(1e30f, 1e30f, 1e30f);
    *hi = v3(-1e30f, -1e30f, -1e30f);
    for (int b = 0; b < a->bone_count; b++) {
        vec3 h = bone_pose_head(&a->bones[b]), t = bone_pose_tail(&a->bones[b]);
        *lo = v3_min(*lo, v3_min(h, t));
        *hi = v3_max(*hi, v3_max(h, t));
    }
    return true;
}

void object_world_bounds(const Scene* s, const Object* o, vec3* bmin, vec3* bmax) {
    vec3 lo = v3(-0.5f, -0.5f, -0.5f), hi = v3(0.5f, 0.5f, 0.5f);
    if (object_has_mesh(o)) {
        const Mesh* m = object_eval_mesh(s, o);
        lo = m->bmin;
        hi = m->bmax;
        if (!m->vert_count) lo = hi = v3(0, 0, 0);
    } else if (o->type == OBJ_CAMERA) {
        lo = v3(-0.6f, -0.6f, -1.1f);
        hi = v3(0.6f, 0.6f, 0.1f);
    } else if (o->type == OBJ_ARMATURE) {
        if (!armature_bounds(object_armature_c(s, o), &lo, &hi)) lo = hi = v3(0, 0, 0);
    } else if (o->type == OBJ_EMPTY) {
        float r = o->empty_size > 0.0f ? o->empty_size : 1.0f;
        lo = v3(-r, -r, -r);
        hi = v3(r, r, r);
    } else if (o->type == OBJ_HAIR) {
        hair_object_bounds(s, o, &lo, &hi);
    } else if (o->type == OBJ_VOLUME) {
        if (!volume_object_bounds((Scene*)s, (int)(o - s->objects), &lo, &hi)) lo = hi = v3(0, 0, 0);
    } else if (o->type == OBJ_GPENCIL) {
        const GpData* gp = object_gpencil_c(s, o);
        if (!gp || !gp_data_bounds(gp, s->frame_current, &lo, &hi)) lo = hi = v3(0, 0, 0);
    }
    mat4 m = object_matrix(o);
    *bmin = v3(1e30f, 1e30f, 1e30f);
    *bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < 8; i++) {
        vec3 c = v3((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z);
        vec3 w = mat4_mul_point(m, c);
        *bmin = v3_min(*bmin, w);
        *bmax = v3_max(*bmax, w);
    }
}

SceneStats scene_stats(const Scene* s) {
    SceneStats st;
    memset(&st, 0, sizeof st);
    st.objects = s->object_count;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->selected) st.selected++;
        if (!object_has_mesh(o) || !o->visible) continue;
        const Mesh* m = &s->meshes[o->mesh];
        st.verts += m->vert_count;
        st.edges += m->edge_count;
        st.faces += m->face_count;
        st.tris += m->tri_count;
    }
    return st;
}

float object_ray_hit(const Scene* s, const Object* o, vec3 ray_o, vec3 ray_d, uint32_t* face) {
    if (!object_has_mesh(o)) return -1.0f;
    mat4 inv;
    if (!mat4_inverse(object_matrix(o), &inv)) return -1.0f;
    // The local direction is not renormalized, so the hit parameter stays a world distance.
    return mesh_ray_hit(object_eval_mesh(s, o), mat4_mul_point(inv, ray_o), mat4_mul_dir(inv, ray_d), face);
}

// ---------------------------------------------------------------------------
// Materials
// ---------------------------------------------------------------------------

// Unique name among the materials: base, base.001, base.002, ...
static void unique_material_name(const Scene* s, const char* base, char* name, size_t cap) {
    char stem[TL_MAT_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "Material");
    size_t len = strlen(stem); // a copy of "Material.001" is "Material.002", not "Material.001.001"
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(name, cap, "%s", stem);
    for (int n = 1; n <= s->material_count + 1; n++) { // one of these is always free
        bool taken = false;
        for (int i = 0; i < s->material_count && !taken; i++) taken = strcmp(s->materials[i].name, name) == 0;
        if (!taken) return;
        snprintf(name, cap, "%.55s.%03d", stem, n);
    }
}

int scene_add_material(Scene* s, const char* base_name) {
    if (!scene_reserve_materials(s, s->material_count + 1)) return -1;
    char name[TL_MAT_NAME_LEN];
    unique_material_name(s, base_name, name, sizeof name);
    if (!material_init(&s->materials[s->material_count], name)) return -1;
    return s->material_count++;
}

int scene_copy_material(Scene* s, int src) {
    if (src < 0 || src >= s->material_count || !scene_reserve_materials(s, s->material_count + 1)) return -1;
    Material* m = &s->materials[s->material_count];
    if (!material_copy(m, &s->materials[src])) return -1;
    unique_material_name(s, s->materials[src].name, m->name, sizeof m->name);
    return s->material_count++;
}

void object_set_material(Object* o, int material) {
    if (o->slot_count == 0) {
        o->slot_count = 1;
        o->active_slot = 0;
    }
    if (o->active_slot < 0 || o->active_slot >= o->slot_count) o->active_slot = 0;
    o->mat_slots[o->active_slot] = material;
}

int object_material(const Object* o, int slot) {
    if (o->slot_count <= 0) return -1;
    if (slot < 0 || slot >= o->slot_count) slot = o->slot_count - 1; // Blender clamps to the last slot
    return o->mat_slots[slot];
}

bool object_add_slot(Object* o) {
    if (o->slot_count >= TL_MAX_SLOTS) return false;
    o->mat_slots[o->slot_count] = -1;
    o->active_slot = o->slot_count++;
    return true;
}

void object_remove_slot(Object* o, Mesh* m) {
    if (o->slot_count <= 0) return;
    int a = o->active_slot < 0 || o->active_slot >= o->slot_count ? o->slot_count - 1 : o->active_slot;
    for (int k = a; k + 1 < o->slot_count; k++) o->mat_slots[k] = o->mat_slots[k + 1];
    o->mat_slots[--o->slot_count] = -1;
    if (m && m->face_mat) // faces of later slots move down one, like Blender
        for (uint32_t f = 0; f < m->face_count; f++)
            if (m->face_mat[f] > a) m->face_mat[f]--;
    if (o->active_slot >= o->slot_count) o->active_slot = o->slot_count > 0 ? o->slot_count - 1 : 0;
}

int object_active_material(const Scene* s, const Object* o) {
    if (!object_has_material_slots(o) || o->slot_count <= 0) return -1;
    int a = o->active_slot < 0 || o->active_slot >= o->slot_count ? 0 : o->active_slot;
    int m = o->mat_slots[a];
    return m >= 0 && m < s->material_count ? m : -1;
}

// ---------------------------------------------------------------------------
// Hierarchy and evaluation
// ---------------------------------------------------------------------------

const Armature* object_armature_c(const Scene* s, const Object* o) {
    if (o->type != OBJ_ARMATURE || o->armature < 0 || o->armature >= s->armature_cap) return NULL;
    const Armature* a = &s->armatures[o->armature];
    return a->used ? a : NULL;
}

Armature* object_armature(Scene* s, const Object* o) { return (Armature*)object_armature_c(s, o); }

int object_deform_armature(const Scene* s, const Object* o) {
    if (o->type != OBJ_MESH || !o->deform_modifier) return -1;
    int a = o->deform_armature;
    if (a < 0 || a >= s->object_count || s->objects[a].type != OBJ_ARMATURE) return -1;
    return object_armature_c(s, &s->objects[a]) ? a : -1;
}

static void deform_now(const Scene* s, Mesh* m);

const Mesh* object_eval_mesh(const Scene* s, const Object* o) {
    if (o->type == OBJ_CURVE && o->mesh >= 0) return &s->meshes[o->mesh]; // its evaluation (scene_update_curves)
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    Mesh* m = &s->meshes[o->mesh];
    if (m->mod_cache && o >= s->objects && o < s->objects + s->object_count) { // a linked duplicate's own stack result
        const Mesh* own = mods_object_result(m, (int)(o - s->objects));
        if (own) return own;
    }
    if (m->deform_on && m->deformed && m->deform_pending) deform_now(s, m); // a runtime cache, filled on demand
    return m->deform_on && m->deformed ? m->deformed : m;
}

bool object_deform_pending(const Scene* s, const Object* o) {
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    const Mesh* m = &s->meshes[o->mesh];
    return m->deform_on && m->deformed && m->deform_pending;
}

mat4 scene_parent_world(const Scene* s, const Object* c) {
    if (c->parent < 0 || c->parent >= s->object_count) return mat4_identity();
    const Object* p = &s->objects[c->parent];
    mat4 pw = object_matrix(p);
    if (c->parent_type == PARENT_BONE) {
        const Armature* a = object_armature_c(s, p);
        int b = a ? armature_find_bone(a, c->parent_bone) : -1;
        // Blender's bone parent: the bone's posed matrix moved to its tail; with Relative Parenting its deformation.
        if (b >= 0 && a->bones[b].relative_parent) pw = mat4_mul(pw, bone_deform_matrix(&a->bones[b]));
        else if (b >= 0) pw = mat4_mul(pw, mat4_mul(a->bones[b].pose, mat4_translate(v3(0, a->bones[b].length, 0))));
    }
    return pw;
}

void scene_update_world(Scene* s) {
    // The rig graph (rig_eval.c) orders objects, bones and drivers together: poses with their constraints, parent
    // matrices, object constraints and drivers, each evaluated only when what it reads changed.
    int n = s->object_count;
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        if (o->parent >= n || o->parent == i) o->parent = -1;
    }
    rig_evaluate(s);
}

static uint64_t fnv64(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// The deformed copy gets the mesh's topology; its GPU buffers stay (the renderer replaces them when it sees
// gpu_dirty) and it carries no vertex groups.
bool scene_deformed_topology(Mesh* m) {
    if (!m->deformed) {
        m->deformed = calloc(1, sizeof *m->deformed);
        if (!m->deformed) return false;
    }
    Mesh* d = m->deformed;
    if (d->used && m->deform_rev == m->revision && d->vert_count == m->vert_count) {
        if (d->uv_revision != m->uv_revision && d->loop_count == m->loop_count) { // UVs edited: same topology
            memcpy(d->uv, m->uv, sizeof *m->uv * m->loop_count);
            d->uv_revision = m->uv_revision;
        }
        return true;
    }
    GpuBuffer keep[5] = { d->vbo, d->ibo, d->ebo, d->tex_vbo, d->tex_ibo };
    mesh_free(d);
    mesh_copy(d, m);
    for (int g = 0; g < d->vgroup_count; g++) free(d->vgroups[g].w);
    free(d->vgroups);
    d->vgroups = NULL;
    d->vgroup_count = d->vgroup_cap = 0;
    skin_free(d->skl); // the layers stay with the original
    d->skl = NULL;
    shapekeys_free(d->sk); // nor shape keys
    d->sk = NULL;
    d->vbo = keep[0];
    d->ibo = keep[1];
    d->ebo = keep[2];
    d->tex_vbo = keep[3]; // tex_key is 0: rebuilt
    d->tex_ibo = keep[4];
    d->gpu_dirty = true;
    d->uv_revision = m->uv_revision;
    m->deform_rev = m->revision;
    return true;
}

// The deformed copy's vertices from the shape keys, then the armature and placement of the last scene_evaluate.
static void deform_now(const Scene* s, Mesh* m) {
    m->deform_pending = false;
    if (!m->deformed || m->deformed->vert_count != m->vert_count) return;
    int ai = m->deform_arm;
    const Armature* a = ai >= 0 && ai < s->object_count ? object_armature_c(s, &s->objects[ai]) : NULL;
    const vec3* in = m->co;
    if (m->deform_sk) {
        shapekeys_evaluate(m, m->deformed->co);
        in = m->deformed->co;
    }
    const float* dq_blend = m->deform_dq && m->deform_dq_group >= 0 && m->deform_dq_group < m->vgroup_count ? m->vgroups[m->deform_dq_group].w : NULL;
    if (a && dq_blend) armature_deform_from_dq(a, m->deform_rel, m, in, m->deformed->co, dq_blend);
    else if (a) armature_deform_from_ex(a, m->deform_rel, m, in, m->deformed->co, m->deform_dq);
    else if (!m->deform_sk) memcpy(m->deformed->co, m->co, sizeof *m->co * m->vert_count);
    if (a && m->deform_tissue) rigphys_tissue_apply(s, m->deform_tissue - 1, m, m->deformed->co); // Muscles & Fat
    mesh_update_positions(m->deformed);
}

// The deformations one evaluation has to compute (scene_eval.h): one per mesh, each on its own data once the rig ran.
typedef struct DeformJob {
    Mesh* m;
    int object;     // the object that asked (the profiler's node)
    double seconds;
} DeformJob;
typedef struct DeformJobs {
    const Scene* s;
    DeformJob* job;
    int* small;     // the jobs that go to the thread pool
} DeformJobs;
// A mesh above this splits its own vertices among the threads (armature.c, shapekey.c, mesh.c): it runs alone.
#define DEFORM_JOB_BIG 20000

static void deform_job_run(void* arg, int index) {
    DeformJobs* j = arg;
    DeformJob* d = &j->job[j->small ? j->small[index] : index];
    double t0 = tl_time_seconds();
    deform_now(j->s, d->m);
    d->seconds = tl_time_seconds() - t0;
}

// Runs the jobs: the small meshes on the thread pool (when the mode allows), the others one after the other.
static bool deform_jobs_run(Scene* s, DeformJob* job, int count) {
    DeformJobs all = { s, job, NULL };
    int mode = scene_eval_parallel_mode(s);
    int* small = count >= 2 && mode != SCENE_PARALLEL_OFF ? malloc(sizeof *small * (size_t)count) : NULL;
    int ns = 0;
    size_t verts = 0;
    for (int i = 0; small && i < count; i++) {
        const Mesh* m = job[i].m;
        if (m->vert_count > DEFORM_JOB_BIG || m->deform_tissue) continue;
        small[ns++] = i;
        verts += m->vert_count;
    }
    bool par = ns >= 2 && (mode == SCENE_PARALLEL_ON || verts >= SCENE_PARALLEL_MIN_VERTS) && tl_pool_threads() > 1;
    for (int i = 0; i < count; i++) job[i].seconds = -1.0;
    if (par) {
        DeformJobs sm = { s, job, small };
        tl_parallel_for(ns, deform_job_run, &sm);
    }
    for (int i = 0; i < count; i++)
        if (job[i].seconds < 0.0) deform_job_run(&all, i); // the large ones, or all of them
    free(small);
    for (int i = 0; i < count; i++) scene_eval_node(s, job[i].object, SCENE_NODE_DEFORM, job[i].seconds);
    return par;
}

void scene_evaluate(Scene* s, int skip_deform) {
    double t_all = tl_time_seconds(), t0 = t_all, t1;
#define STAGE_DONE(stage) (t1 = tl_time_seconds(), scene_eval_stage(s, stage, t1 - t0), t0 = t1)
    scene_eval_begin(s);
    scene_colls_update(s); // the objects' visibility from their collections
    scene_update_world(s);
    STAGE_DONE(SCENE_STAGE_RIG);
    scene_update_curves(s);
    STAGE_DONE(SCENE_STAGE_CURVES);
    sim_evaluate_stage(s, SIM_STAGE_TRANSFORMS); // rigid bodies and destruction move objects (they update the world)
    STAGE_DONE(SCENE_STAGE_SIM_MOVE);
    mods_sync(s); // the Armature / Cache fields and the stack agree
    scene_eval_mods_index(s); // each object's modifiers without scanning the stack per object (scene_eval.h)
    if (s->rig.interp_count) pose_interp_evaluate(s); // I22: the correctives' values from the pose the rig just made
    DeformJob* jobs = NULL; // the meshes to deform now, in object order
    int job_count = 0, job_cap = 0, deform_nodes = 0, deformed = 0, deferred = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        Mesh* m = &s->meshes[o->mesh];
        // A stack that makes geometry (Mirror, Bevel, Boolean...) is evaluated after this loop (mods_evaluate)
        bool edited = i == skip_deform || o->in_edit; // Edit Mode: its Edit Mode modifiers only, no deformation
        if (mods_object_uses_stack(s, i, edited)) continue;
        // Mesh Sequence Cache: the file's mesh at this frame (an Armature modifier on the same object waits)
        if (o->cache_modifier && o->cache_on && !edited && abc_cache_evaluate(s, i, m)) continue;
        // Shape keys first (Blender evaluates them before the modifiers), then the Armature modifier.
        bool sk = !edited && shapekeys_active(m);
        int ai = object_deform_armature(s, o);
        Armature* a = ai >= 0 ? object_armature(s, &s->objects[ai]) : NULL;
        mat4 inv;
        if (edited || !a || a->bone_count == 0 || m->vgroup_count == 0 || !mat4_inverse(object_matrix(o), &inv)) {
            a = NULL;
            ai = -1;
        }
        if (!a && !sk) {
            // a liquid's surface or a terrain's heights: the simulation keeps that copy (turning it off made it rebuild
            // the copy on every evaluation, and the Rendered viewport restart on every frame)
            if (!(m->deform_on && sim_owns_mesh(s, i))) m->deform_on = false;
            continue;
        }
        deform_nodes++;
        if (s->deform_frozen && m->deform_on && m->deformed && m->deform_rev == m->revision) continue; // keeps its shape
        uint64_t key = 1469598103934665603ull;
        mat4 rel = mat4_identity();
        if (a) {
            // Only what moves the vertices: the armature relative to the mesh object, the poses of the bones the
            // groups use and the data. Moving the rig with its mesh as a child (the usual setup), or a bone that
            // deforms nothing here (controls, mechanism bones), does not deform again.
            rel = mat4_mul(inv, object_matrix(&s->objects[ai]));
            const DeformLayout* l = armature_deform_layout(a, rel, m);
            if (!l) {
                a = NULL;
                ai = -1;
                if (!sk) {
                    m->deform_on = false;
                    continue;
                }
            } else {
                key = armature_deform_key(a, l);
                for (int k = 0; k < 16; k++) { // rounded: moving both by the same amount leaves only float noise in rel
                    int64_t q = (int64_t)llroundf(rel.m[k] * 1e5f);
                    key = fnv64(key, &q, sizeof q);
                }
                key = fnv64(key, &a->revision, sizeof a->revision);
            }
        }
        if (sk) {
            uint64_t h = shapekeys_eval_hash(m);
            key = fnv64(key, &h, sizeof h);
        }
        int tissue = a && rigphys_tissue_object(s, i) ? i + 1 : 0; // Muscles & Fat after the Armature (rigphys.h)
        if (tissue) {
            uint64_t h = rigphys_tissue_frame_key(s, i);
            key = fnv64(key, &h, sizeof h);
        }
        key = fnv64(key, &tissue, sizeof tissue);
        key = fnv64(key, &m->revision, sizeof m->revision);
        key = fnv64(key, &m->weight_revision, sizeof m->weight_revision);
        key = fnv64(key, &m->uv_revision, sizeof m->uv_revision);
        key = fnv64(key, &ai, sizeof ai);
        bool dq = a && o->deform_preserve_volume;
        key = fnv64(key, &dq, sizeof dq);
        int dq_group = dq && o->deform_dq_blend[0] ? mesh_vgroup_find(m, o->deform_dq_blend) : -1; // the mix per vertex (I20)
        key = fnv64(key, &dq_group, sizeof dq_group);
        if (m->deform_on && m->deformed && m->deform_key == key && m->deform_rev == m->revision) continue;
        if (!scene_deformed_topology(m)) {
            m->deform_on = false;
            continue;
        }
        m->deform_key = key;
        m->deform_on = true;
        m->deform_serial++;
        m->deform_sk = sk;
        m->deform_dq = dq;
        m->deform_dq_group = dq_group;
        m->deform_arm = ai;
        m->deform_rel = rel;
        m->deform_tissue = tissue;
        m->deform_pending = true;
        deformed++;
        if (s->gpu_skinning) {
            deferred++;
            continue;
        }
        // Collected and run after the loop (deform_jobs_run). A mesh two objects share is deformed once, with the
        // last one's inputs, as the loop left it before.
        int at = -1;
        for (int k = 0; k < job_count && at < 0; k++)
            if (jobs[k].m == m) at = k;
        if (at >= 0) {
            jobs[at].object = i;
            continue;
        }
        if (job_count == job_cap) {
            int cap = job_cap ? job_cap * 2 : 16;
            DeformJob* nj = realloc(jobs, sizeof *nj * (size_t)cap);
            if (!nj) { // without memory: right away, as before
                deform_now(s, m);
                continue;
            }
            jobs = nj;
            job_cap = cap;
        }
        jobs[job_count++] = (DeformJob){ m, i, 0.0 };
    }
    bool par = job_count ? deform_jobs_run(s, jobs, job_count) : false;
    free(jobs);
    scene_eval_deform_done(s, deform_nodes, deformed, deferred, par);
    STAGE_DONE(SCENE_STAGE_DEFORM);
    mods_evaluate(s, skip_deform);
    // The deformed copies get the attributes their mesh wrote since (mesh_attr.h; same topology only)
    for (int i = 0; i < s->mesh_cap; i++) {
        Mesh* m = &s->meshes[i];
        if (m->used && m->attrs && m->deform_on && m->deformed) mesh_attrs_sync(m->deformed, m);
    }
    STAGE_DONE(SCENE_STAGE_MODIFIERS);
    sim_evaluate_stage(s, SIM_STAGE_GEOMETRY); // cloth, soft bodies and ropes replace deformed meshes
    STAGE_DONE(SCENE_STAGE_SIM_GEOMETRY);
    scene_evaluate_hair(s);
    STAGE_DONE(SCENE_STAGE_HAIR);
    particles_evaluate(s); // particle systems at this frame (they read the evaluated emitters and colliders)
    STAGE_DONE(SCENE_STAGE_PARTICLES);
    sim_evaluate_stage(s, SIM_STAGE_FIELDS); // smoke, liquids and granular media read the evaluated meshes
    STAGE_DONE(SCENE_STAGE_FIELDS);
#undef STAGE_DONE
    scene_eval_end(s, tl_time_seconds() - t_all);
}

bool scene_is_ancestor(const Scene* s, int ancestor, int child) {
    if (ancestor < 0 || child < 0 || child >= s->object_count) return false;
    int j = s->objects[child].parent;
    for (int guard = 0; j >= 0 && j < s->object_count && guard <= s->object_count; guard++) {
        if (j == ancestor) return true;
        j = s->objects[j].parent;
    }
    return false;
}

bool scene_set_parent(Scene* s, int child, int parent, int type, const char* bone, int mode) {
    if (child < 0 || child >= s->object_count || parent < 0 || parent >= s->object_count || child == parent) return false;
    if (scene_is_ancestor(s, child, parent)) return false; // the parent is below the child
    Object* o = &s->objects[child];
    if (type == PARENT_BONE && (s->objects[parent].type != OBJ_ARMATURE || !bone || !bone[0])) return false;
    scene_update_world(s);
    if (mode == PARENT_SET_KEEP) scene_clear_parent(s, child, true);
    o->parent = parent;
    o->parent_type = type;
    snprintf(o->parent_bone, sizeof o->parent_bone, "%s", type == PARENT_BONE ? bone : "");
    mat4 pw = scene_parent_world(s, o), inv;
    // Blender's Ctrl+P keeps the local transform and stores the inverse of the parent: the child doesn't move.
    o->parent_inv = mode != PARENT_SET_NO_INVERSE && mat4_inverse(pw, &inv) ? inv : mat4_identity();
    o->parent_mat = mat4_mul(pw, o->parent_inv);
    scene_update_world(s);
    return true;
}

void scene_clear_parent(Scene* s, int child, bool keep_transform) {
    if (child < 0 || child >= s->object_count) return;
    Object* o = &s->objects[child];
    if (o->parent < 0) return;
    mat4 world = object_matrix(o);
    o->parent = -1;
    o->parent_type = PARENT_OBJECT;
    o->parent_bone[0] = '\0';
    o->parent_inv = o->parent_mat = mat4_identity();
    if (keep_transform) object_set_world_matrix(o, world);
    scene_update_world(s);
}

void scene_clear_parent_inverse(Scene* s, int child) {
    if (child < 0 || child >= s->object_count || s->objects[child].parent < 0) return;
    s->objects[child].parent_inv = mat4_identity();
    scene_update_world(s);
}

// ---------------------------------------------------------------------------
// Armatures and empties
// ---------------------------------------------------------------------------

bool scene_reserve_armatures(Scene* s, int count) {
    return grow_array((void**)&s->armatures, &s->armature_cap, count, sizeof *s->armatures);
}

int scene_alloc_armature(Scene* s) {
    for (int i = 0; i < s->armature_cap; i++)
        if (!s->armatures[i].used) {
            armature_init(&s->armatures[i]);
            return i;
        }
    int i = s->armature_cap;
    if (!scene_reserve_armatures(s, i + 1)) return -1;
    armature_init(&s->armatures[i]);
    return i;
}

int scene_add_armature(Scene* s, vec3 at) {
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int ai = scene_alloc_armature(s);
    if (ai < 0) return -1;
    Armature* a = &s->armatures[ai];
    if (armature_add_bone(a, "Bone", v3(0, 0, 0), v3(0, 0, 1)) < 0) {
        armature_free(a);
        return -1;
    }
    a->refcount = 1;
    a->active = 0;
    Object* o = scene_new_object(s, OBJ_ARMATURE, "Armature", at);
    o->armature = ai;
    armature_update(a);
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

int scene_add_empty(Scene* s, vec3 at) {
    Object* o = scene_new_object(s, OBJ_EMPTY, "Empty", at);
    if (!o) return -1;
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

// ---------------------------------------------------------------------------
// Curves
// ---------------------------------------------------------------------------

const char* curve_primitive_name(int prim) {
    static const char* names[CURVE_PRIM_COUNT] = { N_("Bézier"), N_("Círculo"), N_("Curva NURBS"), N_("Círculo NURBS"),
                                                   N_("Caminho") };
    return prim >= 0 && prim < CURVE_PRIM_COUNT ? names[prim] : "?";
}

// Object names of the primitives, as Blender's (its data takes the same name).
static const char* curve_primitive_object_name(int prim) {
    static const char* names[CURVE_PRIM_COUNT] = { "BézierCurve", "BézierCircle", "NurbsCurve", "NurbsCircle", "NurbsPath" };
    return prim >= 0 && prim < CURVE_PRIM_COUNT ? names[prim] : "Curve";
}

static CurvePoint* prim_point(CurveSpline* sp, float x, float y, float w) {
    CurvePoint* p = spline_add_point(sp);
    if (!p) return NULL;
    p->co = v3(x, y, 0.0f);
    p->w = w;
    p->sel = CURVE_SEL_ALL;
    return p;
}

void curve_build_primitive(Curve* cu, int prim) {
    // Blender's ED_curve_add_nurbs_primitive (grid 1)
    if (prim == CURVE_PRIM_BEZIER || prim == CURVE_PRIM_CIRCLE) {
        CurveSpline* sp = curve_add_spline(cu, CURVE_BEZIER);
        if (!sp) return;
        if (prim == CURVE_PRIM_BEZIER) {
            if (!prim_point(sp, -1.0f, 0.0f, 1.0f) || !prim_point(sp, 1.0f, 0.0f, 1.0f)) return;
            CurvePoint *a = &sp->pts[0], *b = &sp->pts[1];
            a->h1 = v3(-1.5f, -0.5f, 0.0f), a->h2 = v3(-0.5f, 0.5f, 0.0f);
            b->h1 = v3(0.0f, 0.0f, 0.0f), b->h2 = v3(2.0f, 0.0f, 0.0f);
            a->ht1 = a->ht2 = b->ht1 = b->ht2 = CV_HANDLE_ALIGNED;
        } else {
            static const float k[4][2] = { { -1, 0 }, { 0, 1 }, { 1, 0 }, { 0, -1 } };
            for (int i = 0; i < 4; i++) prim_point(sp, k[i][0], k[i][1], 1.0f);
            sp->cyclic = true;
        }
    } else if (prim == CURVE_PRIM_NURBS) {
        CurveSpline* sp = curve_add_spline(cu, CURVE_NURBS);
        if (!sp) return;
        static const float k[4][2] = { { -1.5f, 0 }, { -1, 1 }, { 1, 1 }, { 1.5f, 0 } };
        for (int i = 0; i < 4; i++) prim_point(sp, k[i][0], k[i][1], 1.0f);
        sp->order = 4;
    } else if (prim == CURVE_PRIM_NURBS_CIRCLE) {
        CurveSpline* sp = curve_add_spline(cu, CURVE_NURBS);
        if (!sp) return;
        static const float k[8][2] = { { 0, -1 }, { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 }, { 1, 0 }, { 1, -1 } };
        for (int i = 0; i < 8; i++) prim_point(sp, k[i][0], k[i][1], (i & 1) ? 0.70710678f : 1.0f);
        sp->order = 3;
        sp->cyclic = sp->bezier = sp->endpoint = true;
    } else if (prim == CURVE_PRIM_PATH) {
        CurveSpline* sp = curve_add_spline(cu, CURVE_NURBS);
        if (!sp) return;
        for (int i = 0; i < 5; i++) prim_point(sp, (float)(i - 2), 0.0f, 1.0f);
        sp->order = 5;
        sp->endpoint = true;
    }
    cu->active_spline = cu->spline_count - 1;
    curve_changed(cu);
}

bool scene_reserve_curves(Scene* s, int count) { return grow_array((void**)&s->curves, &s->curve_cap, count, sizeof *s->curves); }

int scene_alloc_curve(Scene* s) {
    for (int i = 0; i < s->curve_cap; i++)
        if (!s->curves[i].used) {
            curve_reset(&s->curves[i]);
            return i;
        }
    int i = s->curve_cap;
    if (!scene_reserve_curves(s, i + 1)) return -1;
    curve_reset(&s->curves[i]);
    return i;
}

Object* scene_new_curve_object(Scene* s, int curve, const char* base_name, vec3 at) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return NULL;
    Object* o = scene_new_object(s, OBJ_CURVE, base_name, at);
    if (!o) {
        mesh_free(&s->meshes[mi]);
        return NULL;
    }
    o->curve = curve;
    o->mesh = mi;
    s->meshes[mi].refcount = 1;
    if (curve >= 0 && curve < s->curve_cap) s->curves[curve].refcount++;
    return o;
}

int scene_add_curve(Scene* s, int prim, vec3 at) {
    int ci = scene_alloc_curve(s);
    if (ci < 0) return -1;
    curve_build_primitive(&s->curves[ci], prim);
    Object* o = scene_new_curve_object(s, ci, curve_primitive_object_name(prim), at);
    if (!o) {
        curve_free(&s->curves[ci]);
        return -1;
    }
    int index = (int)(o - s->objects);
    scene_select_only(s, index);
    scene_update_curves(s);
    return index;
}

const Curve* object_curve_c(const Scene* s, const Object* o) {
    if (!o || o->type != OBJ_CURVE || o->curve < 0 || o->curve >= s->curve_cap) return NULL;
    const Curve* cu = &s->curves[o->curve];
    return cu->used ? cu : NULL;
}

Curve* object_curve(Scene* s, const Object* o) { return (Curve*)object_curve_c(s, o); }

static int find_object_named(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// The evaluation's inputs besides the curve itself: its bevel and taper objects (curves found by name).
static uint64_t curve_links(const Scene* s, const Curve* cu, CurveEvalLinks* l) {
    memset(l, 0, sizeof *l);
    l->bevel_scale[0] = l->bevel_scale[1] = 1.0f;
    uint64_t key = 1469598103934665603ull;
    int bi = cu->bevel_mode == CURVE_BEVEL_OBJECT ? find_object_named(s, cu->bevel_object) : -1;
    const Curve* bc = bi >= 0 ? object_curve_c(s, &s->objects[bi]) : NULL;
    if (bc && bc != cu) {
        l->bevel = bc;
        l->bevel_scale[0] = s->objects[bi].scale.x;
        l->bevel_scale[1] = s->objects[bi].scale.y;
        key = fnv64(key, &bc->revision, sizeof bc->revision);
        key = fnv64(key, l->bevel_scale, sizeof l->bevel_scale);
        key = fnv64(key, &bi, sizeof bi);
    }
    int ti = find_object_named(s, cu->taper_object);
    const Curve* tc = ti >= 0 ? object_curve_c(s, &s->objects[ti]) : NULL;
    if (tc && tc != cu) {
        l->taper = tc;
        key = fnv64(key, &tc->revision, sizeof tc->revision);
        key = fnv64(key, &ti, sizeof ti);
    }
    return key;
}

// Replaces a mesh slot's geometry with the one in src (moved), keeping the slot's GPU buffers for the renderer.
static void mesh_replace_keep_gpu(Mesh* slot, Mesh* src) {
    Mesh old = *slot;
    *slot = *src;
    memset(src, 0, sizeof *src);
    slot->refcount = old.refcount;
    slot->vbo = old.vbo, slot->ibo = old.ibo, slot->ebo = old.ebo;
    slot->ov_pos = old.ov_pos, slot->ov_sel = old.ov_sel, slot->ov_eidx = old.ov_eidx, slot->ov_tri = old.ov_tri;
    slot->ov_seam = old.ov_seam, slot->ov_dot_pos = old.ov_dot_pos, slot->ov_dot_sel = old.ov_dot_sel;
    slot->ov_topo = slot->ov_tri_topo = 0; // the overlay is rebuilt for the new geometry (selection copies too)
    slot->ov_pos_stale = true;
    slot->wp_vbo = old.wp_vbo, slot->tex_vbo = old.tex_vbo, slot->tex_ibo = old.tex_ibo;
    slot->pick_ibo = old.pick_ibo, slot->proxy_ibo = old.proxy_ibo;
    slot->skin = old.skin;
    slot->gpu_dirty = true;
    slot->ebo_stale = true;
    slot->overlay_dirty = true;
    slot->tex_key = 0;
    slot->revision = old.revision + 1;
    slot->uv_revision = old.uv_revision + 1;
    slot->shade_revision = old.shade_revision + 1;
    old.skin = NULL;
    mesh_free(&old); // CPU arrays only: its GPU buffers live on in the slot
}

void scene_update_curves(Scene* s) {
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_CURVE) continue;
        const Curve* cu = object_curve_c(s, o);
        if (!cu) continue;
        if (o->mesh < 0) { // files and conversions: the evaluation's slot
            int mi = scene_alloc_mesh(s);
            if (mi < 0) continue;
            o = &s->objects[i];
            cu = object_curve_c(s, o);
            o->mesh = mi;
            s->meshes[mi].refcount = 1;
            o->curve_key = 0;
        }
        CurveEvalLinks links;
        uint64_t key = curve_links(s, cu, &links);
        key = fnv64(key, &cu->revision, sizeof cu->revision);
        key = fnv64(key, &o->curve, sizeof o->curve);
        key |= 1; // never 0
        if (o->curve_key == key) continue;
        // Through the curve's cache: only the splines that changed are evaluated again; moving points keeps the topology
        // and rewrites the vertices in place.
        Mesh m;
        memset(&m, 0, sizeof m);
        bool in_place = false;
        if (!curve_mesh_update((Curve*)cu, &links, &s->meshes[o->mesh], &m, &in_place)) {
            mesh_free(&m);
            continue;
        }
        if (!in_place) mesh_replace_keep_gpu(&s->meshes[o->mesh], &m);
        o->curve_key = key;
    }
}

int scene_convert_curves_to_mesh(Scene* s) {
    scene_update_curves(s);
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_CURVE || o->mesh < 0) continue;
        Curve* cu = object_curve(s, o);
        if (cu && --cu->refcount <= 0) curve_free(cu);
        o->type = OBJ_MESH; // the evaluated mesh becomes its own mesh
        o->curve = -1;
        o->curve_key = 0;
        n++;
    }
    return n;
}

int scene_convert_meshes_to_curve(Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_MESH || o->mesh < 0) continue;
        int ci = scene_alloc_curve(s);
        if (ci < 0) break;
        o = &s->objects[i];
        Curve* cu = &s->curves[ci];
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || curve_from_mesh(cu, m) == 0) { // nothing to take (a closed mesh): it stays a mesh, as in Blender
            curve_free(cu);
            continue;
        }
        Mesh* old = &s->meshes[o->mesh];
        if (old->refcount > 1) { // shared: the other users keep it, this object gets its own slot
            int mi = scene_alloc_mesh(s);
            if (mi < 0) {
                curve_free(&s->curves[ci]);
                break;
            }
            s->meshes[s->objects[i].mesh].refcount--;
            o = &s->objects[i];
            o->mesh = mi;
            s->meshes[mi].refcount = 1;
        }
        o->type = OBJ_CURVE;
        o->curve = ci;
        o->curve_key = 0;
        o->deform_modifier = false;
        o->cache_modifier = false;
        s->curves[ci].refcount = 1;
        n++;
    }
    if (n) scene_update_curves(s);
    return n;
}

bool object_volume_only(const Scene* s, const Object* o) {
    if (!object_has_material_slots(o) || o->slot_count <= 0) return false;
    for (int k = 0; k < o->slot_count; k++) {
        int m = o->mat_slots[k];
        if (m < 0 || m >= s->material_count || !material_volume_only(&s->materials[m])) return false;
    }
    return true;
}

int object_volume_material(const Scene* s, const Object* o) {
    for (int k = 0; object_has_material_slots(o) && k < o->slot_count; k++) {
        int m = o->mat_slots[k];
        if (m >= 0 && m < s->material_count && material_has_volume(&s->materials[m])) return m;
    }
    return -1;
}

float scene_camera_focus(const Scene* s, const Object* cam) {
    const CameraSettings* c = &cam->cam;
    if (c->focus_object[0]) {
        for (int i = 0; i < s->object_count; i++) {
            if (strcmp(s->objects[i].name, c->focus_object) != 0) continue;
            mat4 m = object_matrix(cam);
            vec3 view = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
            const Object* fo = &s->objects[i];
            vec3 at = object_world_pos(fo);
            if (c->focus_bone[0] && fo->type == OBJ_ARMATURE && fo->armature >= 0) { // the bone's posed head
                const Armature* a = &s->armatures[fo->armature];
                int b = armature_find_bone(a, c->focus_bone);
                if (b >= 0) at = mat4_mul_point(object_matrix(fo), bone_pose_head(&a->bones[b]));
            }
            return fabsf(v3_dot(view, v3_sub(object_world_pos(cam), at)));
        }
    }
    return c->focus_distance;
}

// --- Rotoscoping masks (mask.h) ----------------------------------------------------------------------------------------

#include "mask.h"

void scene_masks_free(Scene* s) {
    if (!s->masks) return;
    mask_set_free(s->masks);
    free(s->masks);
    s->masks = NULL;
}

struct MaskSet* scene_masks(Scene* s) {
    if (!s->masks) {
        s->masks = malloc(sizeof *s->masks);
        if (s->masks) mask_set_init(s->masks);
    }
    return s->masks;
}
