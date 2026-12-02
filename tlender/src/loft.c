// Loft (loft.h; plan item I28).
#include "loft.h"

#include "curve.h"
#include "scene.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void loft_defaults(LoftSettings* ls) {
    memset(ls, 0, sizeof *ls);
    ls->u_points = 32;
    ls->v_subdiv = 4;
    ls->smooth = true;
    ls->caps = true;
}

// `u` points evenly spaced along a section (a closed one: around it, the first not repeated)
static bool resample(const vec3* p, uint32_t n, bool cyclic, int u, vec3* out) {
    uint32_t segs = cyclic ? n : n - 1;
    float* len = malloc(sizeof *len * (segs + 1));
    if (!len) return false;
    len[0] = 0.0f;
    for (uint32_t i = 0; i < segs; i++) len[i + 1] = len[i] + v3_len(v3_sub(p[(i + 1) % n], p[i]));
    float total = len[segs];
    uint32_t seg = 0;
    for (int k = 0; k < u; k++) {
        float s = cyclic ? total * (float)k / (float)u : total * (float)k / (float)(u - 1);
        while (seg + 1 < segs && len[seg + 1] < s) seg++;
        float d = len[seg + 1] - len[seg], f = d > 1e-12f ? (s - len[seg]) / d : 0.0f;
        if (f > 1.0f) f = 1.0f;
        out[k] = v3_add(p[seg], v3_scale(v3_sub(p[(seg + 1) % n], p[seg]), f));
    }
    free(len);
    return true;
}

// Catmull-Rom through b and c (a before, d after), at t in 0..1
static vec3 catmull(vec3 a, vec3 b, vec3 c, vec3 d, float t) {
    float t2 = t * t, t3 = t2 * t;
    float wa = -0.5f * t3 + t2 - 0.5f * t, wb = 1.5f * t3 - 2.5f * t2 + 1.0f, wc = -1.5f * t3 + 2.0f * t2 + 0.5f * t, wd = 0.5f * t3 - 0.5f * t2;
    return v3_add(v3_add(v3_scale(a, wa), v3_scale(b, wb)), v3_add(v3_scale(c, wc), v3_scale(d, wd)));
}

bool loft_mesh(const vec3* const* sections, const uint32_t* counts, const bool* cyclic, int n, const LoftSettings* ls, Mesh* out) {
    memset(out, 0, sizeof *out);
    if (n < 2) return false;
    bool closed_u = true;
    for (int i = 0; i < n; i++) {
        if (!sections[i] || counts[i] < 2) return false;
        closed_u = closed_u && cyclic && cyclic[i] && counts[i] >= 3;
    }
    int u = ls->u_points < 3 ? 3 : ls->u_points > 1024 ? 1024 : ls->u_points;
    int sub = ls->v_subdiv < 0 ? 0 : ls->v_subdiv > 64 ? 64 : ls->v_subdiv;
    bool closed_v = ls->closed && n >= 3;
    vec3* sec = malloc(sizeof *sec * (size_t)n * (size_t)u);
    if (!sec) return false;
    for (int i = 0; i < n; i++)
        if (!resample(sections[i], counts[i], closed_u, u, sec + (size_t)i * (size_t)u)) {
            free(sec);
            return false;
        }
    int spans = closed_v ? n : n - 1;
    int rows = closed_v ? spans * (sub + 1) : spans * (sub + 1) + 1;
    out->used = true;
    // the rows: each section, and the ones in between
    for (int r = 0; r < rows; r++) {
        int span = r / (sub + 1), step = r % (sub + 1);
        if (!closed_v && span == spans) span = spans - 1, step = sub + 1;
        float t = (float)step / (float)(sub + 1);
        int i1 = span, i2 = closed_v ? (span + 1) % n : span + 1;
        int i0 = closed_v ? (span + n - 1) % n : (span > 0 ? span - 1 : span);
        int i3 = closed_v ? (span + 2) % n : (span + 2 < n ? span + 2 : i2);
        for (int k = 0; k < u; k++) {
            vec3 b = sec[(size_t)i1 * u + k], c = sec[(size_t)i2 * u + k];
            vec3 p;
            if (ls->smooth && n > 2) {
                // at the ends of an open loft the missing neighbour is the mirror of the inner one: the surface leaves straight
                vec3 a = i0 == i1 ? v3_sub(v3_scale(b, 2.0f), c) : sec[(size_t)i0 * u + k];
                vec3 d = i3 == i2 ? v3_sub(v3_scale(c, 2.0f), b) : sec[(size_t)i3 * u + k];
                p = catmull(a, b, c, d, t);
            } else {
                p = v3_add(b, v3_scale(v3_sub(c, b), t));
            }
            mesh_add_vert(out, p);
        }
    }
    int ucells = closed_u ? u : u - 1;
    int vcells = closed_v ? rows : rows - 1;
    for (int r = 0; r < vcells; r++)
        for (int k = 0; k < ucells; k++) {
            int r1 = (r + 1) % rows, k1 = (k + 1) % u;
            uint32_t q[4] = { (uint32_t)(r * u + k), (uint32_t)(r * u + k1), (uint32_t)(r1 * u + k1), (uint32_t)(r1 * u + k) };
            mesh_add_face(out, q, 4);
        }
    if (ls->caps && closed_u && !closed_v) { // the two ends, each one face
        uint32_t* f = malloc(sizeof *f * (size_t)u);
        if (f) {
            for (int k = 0; k < u; k++) f[k] = (uint32_t)(u - 1 - k);
            mesh_add_face(out, f, (uint32_t)u);
            for (int k = 0; k < u; k++) f[k] = (uint32_t)((rows - 1) * u + k);
            mesh_add_face(out, f, (uint32_t)u);
            free(f);
        }
    }
    free(sec);
    mesh_rebuild(out);
    return out->vert_count > 0 && out->face_count > 0;
}

// The scene level loft of the app (app_text3d.h), here so the tests link it without the app
int scene_loft_curves(Scene* s, const int* curves, int n, const LoftSettings* ls) {
    if (n < 2) return -1;
    const vec3** sec = calloc((size_t)n, sizeof *sec);
    uint32_t* cnt = calloc((size_t)n, sizeof *cnt);
    bool* cyc = calloc((size_t)n, sizeof *cyc);
    vec3** owned = calloc((size_t)n, sizeof *owned);
    bool ok = sec && cnt && cyc && owned;
    mat4 inv0 = mat4_identity();
    ok = ok && mat4_inverse(object_matrix(&s->objects[curves[0]]), &inv0);
    for (int i = 0; ok && i < n; i++) {
        const Object* o = &s->objects[curves[i]];
        const Curve* cu = object_curve_c(s, o);
        if (!cu || cu->spline_count < 1) {
            ok = false;
            break;
        }
        const CurveSpline* sp = &cu->splines[0]; // a section is the curve's first spline
        int np = spline_eval_points(sp, sp->resolu, NULL, 0, NULL);
        if (np < 2) {
            ok = false;
            break;
        }
        owned[i] = malloc(sizeof **owned * (size_t)np);
        bool c = false;
        if (!owned[i] || spline_eval_points(sp, sp->resolu, owned[i], np, &c) != np) {
            ok = false;
            break;
        }
        mat4 rel = mat4_mul(inv0, object_matrix(o)); // into the first section's object space
        for (int k = 0; k < np; k++) owned[i][k] = mat4_mul_point(rel, owned[i][k]);
        if (c && np > 2 && v3_len(v3_sub(owned[i][np - 1], owned[i][0])) < 1e-6f) np--; // the first point again at the end
        sec[i] = owned[i], cnt[i] = (uint32_t)np, cyc[i] = c;
    }
    int index = -1;
    if (ok && scene_reserve_objects(s, s->object_count + 1)) {
        int mi = scene_alloc_mesh(s);
        if (mi >= 0) {
            Mesh tmp;
            if (loft_mesh(sec, cnt, cyc, n, ls, &tmp)) {
                mesh_free(&s->meshes[mi]);
                s->meshes[mi] = tmp;
                s->meshes[mi].refcount = 1;
                Object* o = scene_new_object(s, OBJ_MESH, "Loft", v3(0, 0, 0));
                if (o) {
                    o->mesh = mi;
                    // the object sits where the first section's object is
                    const Object* first = &s->objects[curves[0]];
                    o->loc = first->loc, o->rot = first->rot, o->scale = first->scale;
                    index = s->object_count - 1;
                    scene_select_only(s, index);
                }
            } else s->meshes[mi].used = false;
        }
    }
    for (int i = 0; owned && i < n; i++) free(owned[i]);
    free(owned), free(sec), free(cnt), free(cyc);
    return index;
}
