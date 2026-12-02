// Tension (plan item I44; the idea of Maya 2026.3's dgaTension, written from the description: squash and stretch of the
// surface against its rest shape, for wrinkle and wear maps). Per vertex: the mean, over its edges, of
// (rest length - length) / rest length, times the strength; optionally smoothed over the neighbors and weighted by a
// vertex group. Written as point attributes: "tension" (squash > 0, stretch < 0), "tension_squash" = max(t, 0) and
// "tension_stretch" = max(-t, 0), both clamped to 1. The materials read them with the Attribute node.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_attr.h"
#include "mod_mesh.h"
#include "mod_ops.h"

bool mod_tension(const Mesh* in, Mesh* out, const TensionSettings* ts, const Mesh* rest) {
    if (!rest || rest->vert_count != in->vert_count || !in->vert_count) return false;
    uint32_t nv = in->vert_count;
    float* t = calloc(nv, sizeof *t);
    float* tmp = calloc(nv, sizeof *tmp);
    uint32_t* cnt = calloc(nv, sizeof *cnt);
    if (!t || !tmp || !cnt) {
        free(t), free(tmp), free(cnt);
        return false;
    }
    for (uint32_t e = 0; e < in->edge_count; e++) {
        uint32_t a = in->edges[e][0], b = in->edges[e][1];
        if (a >= nv || b >= nv) continue;
        float l0 = v3_len(v3_sub(rest->co[a], rest->co[b]));
        if (l0 < 1e-12f) continue;
        float l = v3_len(v3_sub(in->co[a], in->co[b]));
        float r = (l0 - l) / l0;
        t[a] += r, t[b] += r;
        cnt[a]++, cnt[b]++;
    }
    for (uint32_t v = 0; v < nv; v++) t[v] = cnt[v] ? t[v] / (float)cnt[v] * ts->strength : 0.0f;
    for (int pass = 0; pass < ts->smooth && pass < 100; pass++) { // each vertex halfway to its neighbors' mean
        memset(tmp, 0, sizeof *tmp * nv);
        for (uint32_t e = 0; e < in->edge_count; e++) {
            uint32_t a = in->edges[e][0], b = in->edges[e][1];
            if (a >= nv || b >= nv) continue;
            tmp[a] += t[b], tmp[b] += t[a];
        }
        for (uint32_t v = 0; v < nv; v++)
            if (cnt[v]) t[v] = 0.5f * t[v] + 0.5f * tmp[v] / (float)cnt[v];
    }
    int g = ts->vgroup[0] ? mesh_vgroup_find(in, ts->vgroup) : -1;
    if (ts->vgroup[0])
        for (uint32_t v = 0; v < nv; v++) {
            float w = g >= 0 ? mesh_weight(in, g, v) : 0.0f;
            t[v] *= ts->invert_vgroup ? 1.0f - w : w;
        }
    mod_copy_mesh(out, in);
    float* at = mesh_attr_ensure(out, "tension", MESH_ATTR_POINT, 1, false);
    float* sq = mesh_attr_ensure(out, "tension_squash", MESH_ATTR_POINT, 1, false);
    float* st = mesh_attr_ensure(out, "tension_stretch", MESH_ATTR_POINT, 1, false);
    bool ok = at && sq && st;
    for (uint32_t v = 0; ok && v < nv; v++) {
        at[v] = t[v];
        sq[v] = fminf(fmaxf(t[v], 0.0f), 1.0f);
        st[v] = fminf(fmaxf(-t[v], 0.0f), 1.0f);
    }
    if (ok) {
        mesh_attr_changed(out, "tension");
        mesh_attr_changed(out, "tension_squash");
        mesh_attr_changed(out, "tension_stretch");
    }
    free(t), free(tmp), free(cnt);
    return ok;
}
