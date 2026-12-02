// Mask modifier (Blender's MOD_mask.cc without Smooth): the vertices whose weight in the group (or the largest of the
// selected bones' groups) is above the threshold stay, inverted on request; a face stays when all its corners do, a
// loose edge when both its ends do. The color attributes follow through the stage's UV map (modifier_eval.c).
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"

bool mod_mask(const Mesh* in, Mesh* out, const MaskSettings* ms, const bool* group_mask, bool keep_groups) {
    memset(out, 0, sizeof *out);
    if (!in->vert_count) return false;
    int g = -1;
    if (ms->mode == MASK_VGROUP) {
        g = ms->vgroup[0] ? mesh_vgroup_find(in, ms->vgroup) : -1;
        if (g < 0) return false; // Blender: no group, the mesh passes as it is
    } else if (!group_mask) {
        return false;
    }
    bool* keep = malloc(in->vert_count);
    uint32_t* map = malloc(sizeof *map * in->vert_count);
    if (!keep || !map) {
        free(keep);
        free(map);
        return false;
    }
    uint32_t kept = 0;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = 0.0f;
        if (g >= 0) {
            w = in->vgroups[g].w ? in->vgroups[g].w[v] : 0.0f;
        } else {
            for (int k = 0; k < in->vgroup_count; k++)
                if (group_mask[k] && in->vgroups[k].w && in->vgroups[k].w[v] > w) w = in->vgroups[k].w[v];
        }
        keep[v] = (w > ms->threshold) != ms->invert;
        kept += keep[v];
    }
    if (kept == in->vert_count) { // nothing masked: the input as it is
        free(keep);
        free(map);
        return false;
    }
    MeshBuild b;
    mb_init(&b, in, keep_groups, kept, in->face_count, in->loop_count);
    for (uint32_t v = 0; v < in->vert_count; v++) {
        map[v] = UINT32_MAX;
        if (!keep[v]) continue;
        map[v] = mb_vert(&b, in->co[v]);
        if (keep_groups) mb_weights_copy(&b, map[v], in, v);
    }
    uint32_t tmp[256];
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        if (n > 256) continue;
        bool all = true;
        for (uint32_t k = 0; k < n && all; k++) all = keep[in->loops[s + k]];
        if (!all) continue;
        for (uint32_t k = 0; k < n; k++) tmp[k] = map[in->loops[s + k]];
        mb_face(&b, tmp, in->uv ? (const float(*)[2])in->uv + s : NULL, n, in->face_mat ? in->face_mat[f] : 0,
                in->fflag ? in->fflag[f] : 0);
    }
    for (uint32_t e = 0; e < in->loose_count; e++) {
        uint32_t a = in->loose[e][0], c = in->loose[e][1];
        if (a < in->vert_count && c < in->vert_count && keep[a] && keep[c]) mb_loose(&b, map[a], map[c]);
    }
    mb_edge_attrs_from(&b, in, map);
    free(keep);
    free(map);
    return mb_finish(&b, out);
}
