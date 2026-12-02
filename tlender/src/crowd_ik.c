// Crowds: the foot IK (crowd.h). The simulation finds the ground under each foot of an agent (its pose's ankles, in
// the world) and keeps how far above or below the agent's own ground it is; here the legs of the blended pose are
// solved on it: the hips go down to the lower foot (at most Hips max., and enough for both feet to reach), each leg is
// a two-bone IK from the hip to its ankle moved by its ground (the knee bending the way it bent), and a planted foot
// turns to the ground's slope. The result is a rigid move per leg segment (thigh, shin, foot; the body with the hips)
// that the vertices blend by their leg weights (CrowdPart.leg_seg / leg_w): the same in the viewport's shader
// (crowd.vert) and the render's meshes (crowd_part_apply_ik).
#include "crowd_internal.h"

#include <math.h>
#include <string.h>

void crowd_pose_joints(const CrowdTypeCache* c, const CrowdPose* p, float* out) {
    memset(out, 0, sizeof(float) * 24);
    if (!c->legs || !c->joints) return;
    if (!p || p->n <= 0) {
        memcpy(out, c->joints, sizeof(float) * 24);
        return;
    }
    for (int k = 0; k < p->n; k++) {
        int s0 = 0, s1 = 0;
        float t = 0.0f;
        if (p->clip[k] >= 0) crowd_clip_sample(c, p->clip[k], p->time[k], &s0, &s1, &t);
        float w0 = p->w[k] * (1.0f - t), w1 = p->w[k] * t;
        const float* a = c->joints + (size_t)s0 * 24;
        const float* b = c->joints + (size_t)s1 * 24;
        for (int i = 0; i < 24; i++) out[i] += a[i] * w0 + b[i] * w1;
    }
}

static vec3 jget(const float* J, int leg, int k) { return v3(J[leg * 12 + k * 3], J[leg * 12 + k * 3 + 1], J[leg * 12 + k * 3 + 2]); }

// Rotation (rows of a 3 x 3) into a quaternion x y z w.
static void mat3_quat(const float m[3][3], float q[4]) {
    float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * s;
        q[0] = (m[2][1] - m[1][2]) / s;
        q[1] = (m[0][2] - m[2][0]) / s;
        q[2] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        float s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q[3] = (m[2][1] - m[1][2]) / s;
        q[0] = 0.25f * s;
        q[1] = (m[0][1] + m[1][0]) / s;
        q[2] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        float s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q[3] = (m[0][2] - m[2][0]) / s;
        q[0] = (m[0][1] + m[1][0]) / s;
        q[1] = 0.25f * s;
        q[2] = (m[1][2] + m[2][1]) / s;
    } else {
        float s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q[3] = (m[1][0] - m[0][1]) / s;
        q[0] = (m[0][2] + m[2][0]) / s;
        q[1] = (m[1][2] + m[2][1]) / s;
        q[2] = 0.25f * s;
    }
    float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] /= l > 1e-12f ? l : 1.0f;
}

static vec3 qrot(const float q[4], vec3 v) {
    vec3 u = v3(q[0], q[1], q[2]);
    vec3 t = v3_scale(v3_cross(u, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q[3])), v3_cross(u, t));
}

// The rotation taking the frame (x, toward b) to (x2, toward b2): rows R = F2 * F^T.
static void frame_rotation(vec3 x, vec3 b, vec3 x2, vec3 b2, float q[4]) {
    vec3 f[2][3];
    vec3 xs[2] = { x, x2 }, bs[2] = { b, b2 };
    for (int k = 0; k < 2; k++) {
        vec3 X = v3_norm(xs[k]);
        vec3 Y = v3_sub(bs[k], v3_scale(X, v3_dot(bs[k], X)));
        if (v3_dot(Y, Y) < 1e-12f) Y = fabsf(X.z) < 0.9f ? v3_cross(v3(0, 0, 1), X) : v3_cross(v3(1, 0, 0), X);
        Y = v3_norm(Y);
        f[k][0] = X, f[k][1] = Y, f[k][2] = v3_cross(X, Y);
    }
    float m[3][3] = { { 0 } }; // sum over the axes of new (x) old: takes each old axis to its new one
    for (int k = 0; k < 3; k++) {
        const float n[3] = { f[1][k].x, f[1][k].y, f[1][k].z }, o[3] = { f[0][k].x, f[0][k].y, f[0][k].z };
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) m[i][j] += n[i] * o[j];
    }
    mat3_quat(m, q);
}

static void set_move(CrowdLegIK* ik, int seg, const float q[4], vec3 pivot, vec3 to) {
    memcpy(ik->q[seg], q, sizeof(float) * 4);
    vec3 t = v3_sub(to, qrot(q, pivot)); // p -> q (p - pivot) + to
    ik->t[seg][0] = t.x, ik->t[seg][1] = t.y, ik->t[seg][2] = t.z;
}

void crowd_leg_ik(const CrowdTypeCache* c, const CrowdDesc* d, const CrowdAgentFrame* a, float weight, CrowdLegIK* ik) {
    memset(ik, 0, sizeof *ik);
    for (int s = 0; s < CROWD_SEGS; s++) ik->q[s][3] = 1.0f;
    if (!c || !c->legs || !d || !d->has_ik || weight <= 0.0f || d->ik_weight <= 0.0f) return;
    float sc = a->scale > 1e-4f ? a->scale : 1.0f;
    float dl[2], nx[2], ny[2];
    bool flat = true;
    float ch = cosf(a->heading), sh = sinf(a->heading);
    for (int leg = 0; leg < 2; leg++) {
        dl[leg] = (float)a->foot[leg] / 1000.0f / sc;
        float wx = (float)a->foot_n[leg][0] / 10000.0f, wy = (float)a->foot_n[leg][1] / 10000.0f;
        nx[leg] = wx * ch + wy * sh; // the ground's normal in the agent's frame (forward, left)
        ny[leg] = -wx * sh + wy * ch;
        flat = flat && fabsf(dl[leg]) < 1e-3f && fabsf(nx[leg]) < 0.02f && fabsf(ny[leg]) < 0.02f;
    }
    if (flat) return;
    float J[24];
    crowd_pose_joints(c, &a->pose, J);
    float w = weight * d->ik_weight;
    float pel = d->ik_pelvis / sc, lift = d->ik_lift / sc;
    for (int leg = 0; leg < 2; leg++) dl[leg] = clampf(dl[leg], -pel - lift, lift);
    // the hips: down to the lower foot, and enough for each leg to reach its ground
    float drop = fminf(0.0f, fminf(dl[0], dl[1]));
    for (int leg = 0; leg < 2; leg++) {
        vec3 H = jget(J, leg, 0), K = jget(J, leg, 1), A = jget(J, leg, 2);
        float reach = (v3_len(v3_sub(K, H)) + v3_len(v3_sub(A, K))) * 0.995f;
        float hx = A.x - H.x, hy = A.y - H.y, hd2 = hx * hx + hy * hy;
        float v = sqrtf(fmaxf(reach * reach - hd2, 0.0f));
        drop = fminf(drop, A.z + dl[leg] + v - H.z);
    }
    drop = fmaxf(drop, -pel) * w;
    const float ident[4] = { 0, 0, 0, 1 };
    set_move(ik, CROWD_SEG_BODY, ident, v3(0, 0, 0), v3(0, 0, drop));
    for (int leg = 0; leg < 2; leg++) {
        vec3 H = jget(J, leg, 0), K = jget(J, leg, 1), A = jget(J, leg, 2);
        float l1 = v3_len(v3_sub(K, H)), l2 = v3_len(v3_sub(A, K));
        vec3 H2 = v3_add(H, v3(0, 0, drop));
        vec3 T = v3_add(A, v3(0, 0, dl[leg] * w));
        // the knee bends the way it bent: its side of the hip-ankle line (straight: forward)
        vec3 u = v3_norm(v3_sub(A, H));
        vec3 bend = v3_sub(v3_sub(K, H), v3_scale(u, v3_dot(v3_sub(K, H), u)));
        if (v3_dot(bend, bend) < 1e-8f) bend = v3(1, 0, 0);
        vec3 dv = v3_sub(T, H2);
        float dist = clampf(v3_len(dv), fabsf(l1 - l2) + 1e-4f, (l1 + l2) * 0.9999f);
        vec3 u2 = v3_len(dv) > 1e-6f ? v3_norm(dv) : u;
        vec3 b2 = v3_sub(bend, v3_scale(u2, v3_dot(bend, u2)));
        b2 = v3_dot(b2, b2) > 1e-10f ? v3_norm(b2) : v3_norm(bend);
        float along = (l1 * l1 - l2 * l2 + dist * dist) / (2.0f * dist), hgt = sqrtf(fmaxf(l1 * l1 - along * along, 0.0f));
        vec3 K2 = v3_add(H2, v3_add(v3_scale(u2, along), v3_scale(b2, hgt)));
        vec3 A2 = v3_add(H2, v3_scale(u2, dist));
        float q[4];
        frame_rotation(v3_sub(K, H), bend, v3_sub(K2, H2), b2, q);
        set_move(ik, 1 + leg * 3, q, H, H2);
        frame_rotation(v3_sub(A, K), bend, v3_sub(A2, K2), b2, q);
        set_move(ik, 2 + leg * 3, q, K, K2);
        // the foot keeps its own turn, a planted one tilted to the ground
        float plant = clampf(1.0f - (A.z - c->ankle_rest[leg]) / 0.1f, 0.0f, 1.0f) * d->ik_align * w;
        float gx = nx[leg] * plant, gy = ny[leg] * plant;
        vec3 n = v3(gx, gy, sqrtf(fmaxf(1.0f - gx * gx - gy * gy, 0.0f)));
        vec3 axis = v3_cross(v3(0, 0, 1), n);
        float s = v3_len(axis), cang = n.z;
        float fq[4] = { 0, 0, 0, 1 };
        if (s > 1e-6f) {
            float ang = atan2f(s, cang) * 0.5f;
            axis = v3_scale(axis, 1.0f / s);
            fq[0] = axis.x * sinf(ang), fq[1] = axis.y * sinf(ang), fq[2] = axis.z * sinf(ang), fq[3] = cosf(ang);
        }
        set_move(ik, 3 + leg * 3, fq, A, A2);
    }
    ik->on = true;
}

void crowd_part_apply_ik(const CrowdTypeCache* c, int part, const CrowdLegIK* ik, float* pos, float* nrm) {
    if (!ik || !ik->on) return;
    const CrowdPart* p = &c->parts[part];
    for (uint32_t l = 0; l < p->corners; l++) {
        vec3 x = v3(pos[l * 3], pos[l * 3 + 1], pos[l * 3 + 2]), n = v3(nrm[l * 3], nrm[l * 3 + 1], nrm[l * 3 + 2]);
        float wa = 0.0f, wb = 0.0f;
        int sa = 0, sb = 0;
        if (p->leg_seg) {
            sa = p->leg_seg[l * 2], sb = p->leg_seg[l * 2 + 1];
            wa = (float)p->leg_w[l * 2] / 255.0f, wb = (float)p->leg_w[l * 2 + 1] / 255.0f;
        }
        float w0 = 1.0f - wa - wb;
        int segs[3] = { CROWD_SEG_BODY, sa, sb };
        float ws[3] = { w0, wa, wb };
        vec3 px = v3(0, 0, 0), nx = v3(0, 0, 0);
        for (int k = 0; k < 3; k++) {
            if (ws[k] <= 0.0f) continue;
            const float* q = ik->q[segs[k]];
            vec3 r = v3_add(qrot(q, x), v3(ik->t[segs[k]][0], ik->t[segs[k]][1], ik->t[segs[k]][2]));
            px = v3_add(px, v3_scale(r, ws[k]));
            nx = v3_add(nx, v3_scale(qrot(q, n), ws[k]));
        }
        float nl = v3_len(nx);
        if (nl > 1e-12f) nx = v3_scale(nx, 1.0f / nl);
        pos[l * 3] = px.x, pos[l * 3 + 1] = px.y, pos[l * 3 + 2] = px.z;
        nrm[l * 3] = nx.x, nrm[l * 3 + 1] = nx.y, nrm[l * 3 + 2] = nx.z;
    }
}
