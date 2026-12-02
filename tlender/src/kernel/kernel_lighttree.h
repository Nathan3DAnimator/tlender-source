// Many-light sampling by a light tree (Cycles 3.5+, after Estevez & Kulla 2018 and Conty & Kulla 2018): the lights are
// the leaves of a binary tree whose nodes bound their children's emitters (box, orientation cone, energy). Picking a
// light walks down from the root, choosing each child by its importance seen from the shading point; the pick's pdf is
// the product of those choices, recomputed from the leaf up for MIS at an emitter hit. Lights far away, facing away or
// behind the surface are picked less, so scenes with many lights converge faster. Without a tree (KD_LTREE_OFFSET 0:
// one light, or Render > Light Tree off) the pick is by power (light_select). The same code on the CPU and the GPU.
#ifndef KERNEL_LIGHTTREE_H
#define KERNEL_LIGHTTREE_H

#include "kernel_globals.h"

// The node record (LTN_*) is in kernel_types.h.

KSTRUCT(LightPick)
struct LightPick {
    int li;    // -1: none (every light's importance is 0 here)
    float pdf; // the probability of having picked it
};

KFN int ltree_offset(KG_ARG) { return kd_int(kg, KD_LTREE_OFFSET); }

// Importance of a node seen from P with normal N (zero N: from a volume or a surface that also transmits, both sides
// count). An average of the bound with the closest and the farthest distance, as Cycles does.
KFN float ltree_importance(KG_ARG, int node, vec3 P, vec3 N) {
    int b = ltree_offset(kg) + LT_HEADER + node * LTN_SIZE;
    float energy = kfetch(kg, b + LTN_ENERGY);
    if (!(energy > 0.0f)) return 0.0f;
    if ((kfetch_int(kg, b + LTN_FLAGS) & LTNF_DISTANT) != 0) return energy;
    vec3 lo = kfetch3(kg, b + LTN_LO), hi = kfetch3(kg, b + LTN_HI);
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    vec3 ext = v3_scale(v3_sub(hi, lo), 0.5f);
    float r2 = v3_dot(ext, ext);
    vec3 v = v3_sub(c, P);
    float d2 = v3_dot(v, v);
    // the closest point of the box
    float qx = fmaxf(fmaxf(lo.x - P.x, P.x - hi.x), 0.0f), qy = fmaxf(fmaxf(lo.y - P.y, P.y - hi.y), 0.0f),
          qz = fmaxf(fmaxf(lo.z - P.z, P.z - hi.z), 0.0f);
    float dmin2 = fmaxf(qx * qx + qy * qy + qz * qz, 0.01f * r2 + 1e-8f);
    float dist = sqrtf(d2), r = sqrtf(r2);
    float dmax2 = (dist + r) * (dist + r) + 1e-8f;
    // angles: the box seen from P (theta_u), the receiver's normal, the emitters' cone
    bool inside = d2 <= r2 || dist <= 0.0f;
    float theta_u = inside ? K_PI : asinf(fminf(r / dist, 1.0f));
    vec3 w = inside ? v3(0.0f, 0.0f, 1.0f) : v3_scale(v, 1.0f / dist);
    float cos_i = 1.0f;
    if (!inside && v3_dot(N, N) > 0.0f) {
        float ti = ksafe_acos(v3_dot(N, w));
        cos_i = cosf(fminf(fmaxf(ti - theta_u, 0.0f), K_PI));
        if (cos_i <= 0.0f) return 0.0f; // the whole node is behind the surface
    }
    float cos_o = 1.0f;
    float theta_o = kfetch(kg, b + LTN_THETA_O), theta_e = kfetch(kg, b + LTN_THETA_E);
    if (!inside && theta_o < K_PI) {
        float t = ksafe_acos(-v3_dot(kfetch3(kg, b + LTN_AXIS), w));
        float tt = fmaxf(t - theta_o - theta_u, 0.0f);
        if (tt >= theta_e) return 0.0f; // no emitter of the node faces P
        cos_o = cosf(tt);
    }
    float f = energy * fmaxf(cos_i, 0.0f) * fmaxf(cos_o, 1e-4f);
    return 0.5f * (f / dmin2 + f / dmax2);
}

// The probability of going left at an internal node (both children seen from P). Each side keeps at least 1/1000 when
// it has any importance: a deep leaf stays reachable with the 24 bits of the random number.
KFN float ltree_left_prob(KG_ARG, int node, vec3 P, vec3 N) {
    int b = ltree_offset(kg) + LT_HEADER + node * LTN_SIZE;
    if ((kfetch_int(kg, b + LTN_FLAGS) & LTNF_BY_POWER) != 0) { // the suns and the World against the local lights
        float el = kfetch(kg, ltree_offset(kg) + LT_HEADER + kfetch_int(kg, b + LTN_LEFT) * LTN_SIZE + LTN_ENERGY);
        float er = kfetch(kg, ltree_offset(kg) + LT_HEADER + kfetch_int(kg, b + LTN_RIGHT) * LTN_SIZE + LTN_ENERGY);
        return el + er > 0.0f ? el / (el + er) : 0.5f;
    }
    float il = ltree_importance(kg, kfetch_int(kg, b + LTN_LEFT), P, N);
    float ir = ltree_importance(kg, kfetch_int(kg, b + LTN_RIGHT), P, N);
    float s = il + ir;
    if (!(s > 0.0f)) { // the node's bound let it in but neither child's does: by their energy (a pick never dies)
        il = kfetch(kg, ltree_offset(kg) + LT_HEADER + kfetch_int(kg, b + LTN_LEFT) * LTN_SIZE + LTN_ENERGY);
        ir = kfetch(kg, ltree_offset(kg) + LT_HEADER + kfetch_int(kg, b + LTN_RIGHT) * LTN_SIZE + LTN_ENERGY);
        s = il + ir;
        if (!(s > 0.0f)) return 0.5f;
    }
    float p = il / s;
    if (il > 0.0f && ir > 0.0f) p = fminf(fmaxf(p, 0.001f), 0.999f);
    return p;
}

// A light picked from P with normal N by the random number u.
KFN LightPick light_pick(KG_ARG, vec3 P, vec3 N, float u) {
    LightPick lp;
    lp.li = -1;
    lp.pdf = 0.0f;
    if (ltree_offset(kg) <= 0) {
        if (kd_int(kg, KD_NUM_LIGHTS) <= 0) return lp;
        lp.li = light_select(kg, u);
        lp.pdf = light_select_pdf(kg, lp.li);
        return lp;
    }
    int base = ltree_offset(kg) + LT_HEADER;
    int node = 0;
    float pdf = 1.0f;
    for (int k = 0; k < 64; k++) {
        int left = kfetch_int(kg, base + node * LTN_SIZE + LTN_LEFT);
        if (left < 0) {
            lp.li = -left - 1;
            lp.pdf = pdf;
            return lp;
        }
        float pl = ltree_left_prob(kg, node, P, N);
        if (pl < 0.0f) return lp;
        if (u < pl) {
            u = u / pl;
            pdf *= pl;
            node = left;
        } else {
            u = fminf((u - pl) / (1.0f - pl), 0.99999994f);
            pdf *= 1.0f - pl;
            node = kfetch_int(kg, base + node * LTN_SIZE + LTN_RIGHT);
        }
    }
    return lp;
}

// The probability that light_pick from P, N picks light li (the MIS weight of an emitter the BSDF ray found).
KFN float light_pick_pdf(KG_ARG, vec3 P, vec3 N, int li) {
    int off = ltree_offset(kg);
    if (off <= 0) return light_select_pdf(kg, li);
    int base = off + LT_HEADER;
    int nnodes = kfetch_int(kg, off);
    int node = kfetch_int(kg, base + nnodes * LTN_SIZE + li);
    float pdf = 1.0f;
    for (int k = 0; k < 64; k++) {
        int parent = kfetch_int(kg, base + node * LTN_SIZE + LTN_PARENT);
        if (parent < 0) break;
        float pl = ltree_left_prob(kg, parent, P, N);
        if (pl < 0.0f) return 0.0f;
        pdf *= kfetch_int(kg, base + parent * LTN_SIZE + LTN_LEFT) == node ? pl : 1.0f - pl;
        node = parent;
    }
    return pdf;
}

#endif
