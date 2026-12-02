// The face bench of the video mocap (MC7, mocap_face.h): a realistic head rendered by Tlender's path tracer with a
// known face motion, in four rigs:
//  - formas: the 52 ARKit shape keys plus 2 keys of its own (no face bones: the head bone only);
//  - ossos: real face bones (jaw, lips, corners, lids, eyes, brows, cheeks, nose), skinned, no face keys;
//  - misto: the face bones plus 5 shape keys (cheekPuff, mouthFunnel, mouthPucker, noseSneerLeft/Right);
//  - controles: the mixed rig moved by a faceboard: control bones whose movement turns and moves the face bones
//    (Transformation constraints) and drives the shape keys (drivers).
//
// The head: an ellipsoid shaped as a face (forehead, brow ridge, eye sockets, nose with its wings, cheekbones, lips,
// chin, a narrower jaw), hair, ears, a neck; eyeballs (sclera, iris, pupil) behind lids that are part of the skin: the
// skin around each eye lies on a sphere a little larger than the eyeball, except the opening between the lids, which
// is pulled inside the eyeball (hidden), so the lids' margins are where the skin leaves the eyeball. The lid bones
// turn about the eye's center, so a blink slides the lid over the eyeball. The mouth: the skin along the line between
// the lips pulled deep into the head, so the jaw opens a real mouth.
//
// The shape keys of the formas rig are the bones' deformation for each ARKit value alone (as face_bake_arkit makes
// them) plus sculpted offsets for what bones do poorly (cheekPuff, funnel, pucker, sneer, rolls); the misto rig's keys
// are the same sculpted offsets. The motion: a neutral segment (calibration), the range of motion (each expression in
// turn) and a performance (speech, blinks, saccades, smiles, brows...), the head turning.
#include "mocap_face.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "face_rig.h"
#include "material.h"
#include "mesh.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "render.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"
#include "videoout.h"
#include "world.h"

// --- Small helpers ----------------------------------------------------------------------------------------------------
static float hf_ss(float e0, float e1, float x) {
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}
static float hf_g(float a, float b) { return expf(-0.5f * (a * a + b * b)); }
static uint32_t hf_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static float hf_rand(uint32_t a, uint32_t b) { return (float)(hf_hash(a * 0x9E3779B9U ^ hf_hash(b + 0x632BE5ABU)) >> 8) / 16777216.0f; }
static float hf_clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

// --- The head's geometry (head local: the head's center at the origin, +X its left, -Y its front, Z up; m) ------------
#define HF_CZ 1.62f        // the head's center in the world (the armature at the origin)
#define HF_EYE_X 0.031f
#define HF_EYE_Z 0.004f
#define HF_EYE_R 0.0118f   // eyeball radius
#define HF_LID_R (HF_EYE_R + 0.0016f)
#define HF_MOUTH_Z (-0.0625f)
#define HF_JAW_Y 0.004f    // the jaw's hinge (y, z)
#define HF_JAW_Z (-0.016f)
#define HF_NECK_Z (-0.135f)

static float hf_table(const float (*t)[2], int n, float x) { // piecewise linear, t sorted by x descending
    if (x >= t[0][0]) return t[0][1];
    for (int i = 1; i < n; i++)
        if (x >= t[i][0]) {
            float a = (x - t[i][0]) / (t[i - 1][0] - t[i][0]);
            return t[i][1] + a * (t[i - 1][1] - t[i][1]);
        }
    return t[n - 1][1];
}

// The center line's depth without the nose and lips (y at x = 0).
static float hf_center_y(float z) {
    static const float t[][2] = { { 0.10f, -0.060f }, { 0.06f, -0.084f }, { 0.026f, -0.092f }, { 0.008f, -0.089f },
                                  { -0.020f, -0.090f }, { -0.045f, -0.090f }, { -0.062f, -0.089f }, { -0.082f, -0.085f },
                                  { -0.097f, -0.086f }, { -0.110f, -0.074f }, { -0.120f, -0.050f } };
    return hf_table(t, (int)(sizeof t / sizeof t[0]), z);
}
static float hf_nose(float z) {
    static const float t[][2] = { { 0.014f, 0.0f }, { 0.004f, 0.004f }, { -0.012f, 0.010f }, { -0.026f, 0.019f }, { -0.032f, 0.021f },
                                  { -0.038f, 0.016f }, { -0.043f, 0.006f }, { -0.047f, 0.0f } };
    return hf_table(t, (int)(sizeof t / sizeof t[0]), z);
}

// The ellipsoid's semi axes along a direction.
static vec3 hf_ellipsoid(vec3 d) {
    float ay = d.y < 0.0f ? 0.097f : 0.106f;
    float narrow = d.z < -0.15f ? 1.0f - 0.34f * hf_ss(-0.15f, -1.0f, d.z) : 1.0f; // the jaw and chin narrower
    return v3(0.077f * narrow * d.x, ay * d.y, 0.118f * d.z);
}

// The face's height field: the depth (y) of the front at (x, z), and how much a vertex is face (0..1).
static float hf_front_y(float x, float z, float ey) {
    float ax = fabsf(x);
    float lateral = hf_g(x / 0.036f, 0.0f);
    float vert = z > 0.0f ? hf_ss(0.115f, 0.07f, z) : hf_ss(0.135f, 0.105f, -z);
    float y = ey + (hf_center_y(z) - ey) * lateral * vert;
    // features (negative: toward the viewer)
    float w = 0.0065f + 0.0045f * hf_ss(0.0f, -0.03f, z);
    y -= hf_nose(z) * hf_g(x / w, 0.0f);
    y -= 0.0045f * hf_g(x / 0.008f, (z + 0.031f) / 0.007f);                // the tip's ball
    y -= 0.0060f * hf_g((ax - 0.0145f) / 0.0055f, (z + 0.037f) / 0.0055f); // the wings
    y -= 0.0030f * hf_g(x / 0.045f, (z - 0.026f) / 0.010f);                // brow ridge
    y += 0.0065f * hf_g((ax - HF_EYE_X) / 0.016f, (z - HF_EYE_Z) / 0.013f); // eye sockets
    y -= 0.0040f * hf_g((ax - 0.047f) / 0.014f, (z + 0.012f) / 0.013f);    // cheekbones
    y -= 0.0060f * hf_g(x / 0.032f, (z + 0.058f) / 0.022f);                // the muzzle
    y -= 0.0055f * hf_g(x / 0.021f, (z - HF_MOUTH_Z - 0.006f) / 0.0048f);  // upper lip
    y -= 0.0065f * hf_g(x / 0.019f, (z - HF_MOUTH_Z + 0.0065f) / 0.0050f); // lower lip
    y += 0.0015f * hf_g(x / 0.004f, (z + 0.051f) / 0.005f);                // philtrum
    y += 0.0030f * hf_g(x / 0.018f, (z + 0.081f) / 0.0045f);               // under the lip
    y -= 0.0070f * hf_g(x / 0.017f, (z + 0.095f) / 0.009f);                // chin
    return y;
}

// The eyeball's center of side s (+1 left, -1 right), head local.
static vec3 hf_eye_center(float s) {
    float ys = hf_front_y(s * HF_EYE_X, HF_EYE_Z, -0.097f * sqrtf(fmaxf(0.0f, 1.0f - (HF_EYE_X / 0.077f) * (HF_EYE_X / 0.077f))));
    return v3(s * HF_EYE_X, ys + HF_EYE_R - 0.0035f, HF_EYE_Z);
}

// The lid margins (angles above / below the eye's center, radians) at horizontal angle a.
#define HF_EYE_AMAX 1.02f
static float hf_margin(float a, bool upper) {
    float c = fabsf(a) < HF_EYE_AMAX ? cosf(a * 1.5707963f / HF_EYE_AMAX) : 0.0f;
    c = powf(fmaxf(c, 0.0f), 0.8f);
    return upper ? 0.43f * c + 0.02f : -0.36f * c - 0.02f;
}

// One vertex of the skin: its rest place from the sphere's direction d. *mouth gets how deep it was pulled into the
// mouth (m), *eye_open +1 / -1 when hidden behind the left / right eyeball (else 0), *lid the lid blend (0..1).
typedef struct HfVert {
    float mouth;
    int eye_open;
    float lid;
    float lid_beta; // the vertex's angle above the eye's center (radians), for the lids' weights
} HfVert;

static vec3 hf_skin(vec3 d, HfVert* info) {
    memset(info, 0, sizeof *info);
    vec3 p = hf_ellipsoid(d);
    float front = hf_ss(-0.12f, -0.55f, d.y);
    if (front > 0.0f) {
        float fy = hf_front_y(p.x, p.z, p.y);
        p.y = p.y + (fy - p.y) * front;
    }
    // the lids: the skin near each eye on the lid sphere, the opening inside the eyeball
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? 1.0f : -1.0f;
        vec3 e = hf_eye_center(s);
        float dx = p.x - e.x, dz = p.z - e.z;
        float rho = sqrtf((dx / 0.021f) * (dx / 0.021f) + (dz / 0.015f) * (dz / 0.015f));
        if (rho >= 1.0f || p.y > e.y) continue;
        vec3 n = v3_norm(v3_sub(p, e));
        float a = atan2f(s * n.x, -n.y), b = atan2f(n.z, -n.y);
        float blend = 1.0f - hf_ss(0.55f, 1.0f, rho);
        info->lid = blend;
        info->lid_beta = b;
        bool open = fabsf(a) < HF_EYE_AMAX && b < hf_margin(a, true) && b > hf_margin(a, false);
        if (open) {
            info->eye_open = si == 0 ? 1 : -1;
            p = v3_add(e, v3_scale(n, HF_EYE_R - 0.0035f));
        } else {
            vec3 sp = v3_add(e, v3_scale(n, HF_LID_R));
            p = v3_add(p, v3_scale(v3_sub(sp, p), blend));
        }
    }
    // the mouth: the line between the lips pulled deep in
    float mz = p.z - HF_MOUTH_Z, ax = fabsf(p.x);
    if (front > 0.5f && fabsf(mz) < 0.0045f && ax < 0.027f) {
        float across = 1.0f - hf_ss(0.019f, 0.026f, ax);
        float deep = 0.020f * across * (1.0f - hf_ss(0.0008f, 0.0016f, fabsf(mz)));
        float roll = 0.0045f * across * hf_g(mz / 0.0022f, 0.0f);
        float push = fmaxf(deep, roll);
        p.y += push;
        info->mouth = push;
    }
    return p;
}

// --- The face bones -------------------------------------------------------------------------------------------------
enum {
    HB_HEAD = 0, HB_JAW, HB_LIP_UP, HB_LIP_DN, HB_CORNER_L, HB_CORNER_R, HB_LID_UP_L, HB_LID_UP_R, HB_LID_DN_L, HB_LID_DN_R,
    HB_EYE_L, HB_EYE_R, HB_BROW_IN_L, HB_BROW_IN_R, HB_BROW_OUT_L, HB_BROW_OUT_R, HB_CHEEK_L, HB_CHEEK_R, HB_NOSE_L, HB_NOSE_R,
    HB_COUNT
};
static const char* const k_hb_name[HB_COUNT] = {
    "Cabeca", "Mandibula", "Labio_sup", "Labio_inf", "Canto.L", "Canto.R", "Palpebra_sup.L", "Palpebra_sup.R",
    "Palpebra_inf.L", "Palpebra_inf.R", "Olho.L", "Olho.R", "Sobrancelha_int.L", "Sobrancelha_int.R", "Sobrancelha_ext.L",
    "Sobrancelha_ext.R", "Bochecha.L", "Bochecha.R", "Nariz.L", "Nariz.R",
};
const char* mf_head_bone_name(int b) { return b >= 0 && b < HB_COUNT ? k_hb_name[b] : ""; }
static int hb_parent(int b) { return b == HB_HEAD ? -1 : (b == HB_LIP_DN ? HB_JAW : HB_HEAD); }
static bool hb_in_rig(int b, int rig) {
    if (rig == MF_RIG_SHAPES) return b == HB_HEAD;
    if (rig == MF_RIG_BONES) return true;
    return b != HB_NOSE_L && b != HB_NOSE_R; // mixed / controls: the nose by shape keys
}

// Rest head and tail (head local) of each bone.
static void hb_rest(int b, vec3* h, vec3* t) {
    float s = (b == HB_CORNER_R || b == HB_LID_UP_R || b == HB_LID_DN_R || b == HB_EYE_R || b == HB_BROW_IN_R || b == HB_BROW_OUT_R ||
               b == HB_CHEEK_R || b == HB_NOSE_R) ? -1.0f : 1.0f;
    vec3 e = hf_eye_center(s);
    switch (b) {
    case HB_HEAD: *h = v3(0, 0.01f, HF_NECK_Z), *t = v3(0, 0.01f, 0.12f); break;
    case HB_JAW: *h = v3(0, HF_JAW_Y, HF_JAW_Z), *t = v3(0, -0.075f, -0.100f); break;
    case HB_LIP_UP: *h = v3(0, hf_front_y(0, HF_MOUTH_Z + 0.005f, -0.09f), HF_MOUTH_Z + 0.005f), *t = v3_add(*h, v3(0, -0.015f, 0)); break;
    case HB_LIP_DN: *h = v3(0, hf_front_y(0, HF_MOUTH_Z - 0.006f, -0.09f), HF_MOUTH_Z - 0.006f), *t = v3_add(*h, v3(0, -0.015f, 0)); break;
    case HB_CORNER_L:
    case HB_CORNER_R: *h = v3(s * 0.025f, hf_front_y(s * 0.025f, HF_MOUTH_Z, -0.08f), HF_MOUTH_Z), *t = v3_add(*h, v3(s * 0.008f, -0.010f, 0)); break;
    case HB_LID_UP_L:
    case HB_LID_UP_R:
    case HB_LID_DN_L:
    case HB_LID_DN_R:
    case HB_EYE_L:
    case HB_EYE_R: *h = e, *t = v3_add(e, v3(0, -0.020f, 0)); break;
    case HB_BROW_IN_L:
    case HB_BROW_IN_R: *h = v3(s * 0.017f, hf_front_y(s * 0.017f, 0.027f, -0.09f), 0.027f), *t = v3_add(*h, v3(0, -0.012f, 0)); break;
    case HB_BROW_OUT_L:
    case HB_BROW_OUT_R: *h = v3(s * 0.043f, hf_front_y(s * 0.043f, 0.025f, -0.08f), 0.025f), *t = v3_add(*h, v3(0, -0.012f, 0)); break;
    case HB_CHEEK_L:
    case HB_CHEEK_R: *h = v3(s * 0.043f, hf_front_y(s * 0.043f, -0.022f, -0.08f), -0.022f), *t = v3_add(*h, v3(0, -0.012f, 0)); break;
    default: *h = v3(s * 0.0145f, hf_front_y(s * 0.0145f, -0.035f, -0.09f), -0.035f), *t = v3_add(*h, v3(0, -0.010f, 0)); break;
    }
}

// Each bone's weight at a skin vertex (head local rest place p, its HfVert); the head takes the rest.
static void hb_weights(vec3 p, const HfVert* vi, float* w) {
    for (int b = 0; b < HB_COUNT; b++) w[b] = 0.0f;
    float ax = fabsf(p.x), mz = p.z - HF_MOUTH_Z;
    float front = hf_ss(-0.02f, -0.06f, p.y);
    // the line between the lips: sharp inside the mouth, soft on the cheeks
    float inside = 1.0f - hf_ss(0.020f, 0.032f, ax);
    float sharp_below = 1.0f - hf_ss(-0.0009f, 0.0009f, mz), soft_below = 1.0f - hf_ss(-0.024f, 0.004f, mz);
    float below = inside * sharp_below + (1.0f - inside) * soft_below;
    float jaw = below * (1.0f - hf_ss(0.042f, 0.072f, ax)) * (1.0f - hf_ss(0.0f, 0.05f, p.y));
    float lip_dn = hf_g(p.x / 0.024f, (mz + 0.006f) / 0.0065f) * sharp_below * front * inside;
    float lip_up = hf_g(p.x / 0.024f, (mz - 0.006f) / 0.0065f) * (1.0f - sharp_below) * front * inside;
    w[HB_LIP_DN] = lip_dn;
    w[HB_JAW] = jaw * (1.0f - lip_dn);
    w[HB_LIP_UP] = lip_up;
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? 1.0f : -1.0f, sx = s * p.x;
        w[HB_CORNER_L + si] = hf_g((sx - 0.025f) / 0.0085f, mz / 0.0085f) * front;
        w[HB_BROW_IN_L + si] = hf_g((sx - 0.016f) / 0.009f, (p.z - 0.028f) / 0.009f) * front;
        w[HB_BROW_OUT_L + si] = hf_g((sx - 0.043f) / 0.010f, (p.z - 0.026f) / 0.009f) * front;
        w[HB_CHEEK_L + si] = hf_g((sx - 0.043f) / 0.014f, (p.z + 0.022f) / 0.014f) * front;
        w[HB_NOSE_L + si] = hf_g((sx - 0.0135f) / 0.0065f, (p.z + 0.034f) / 0.0075f) * front;
        // the lids: the skin on the lid sphere above / below the eye's center (the hidden opening split there too)
        vec3 e = hf_eye_center(s);
        if (sx > 0.0f && vi->lid > 0.0f) {
            float a = fmaxf(0.0f, vi->lid * 1.25f - 0.25f);
            if (vi->lid_beta > 0.0f) w[HB_LID_UP_L + si] = a;
            else w[HB_LID_DN_L + si] = a * 0.85f;
            if (vi->eye_open) w[vi->lid_beta > 0.0f ? HB_LID_UP_L + si : HB_LID_DN_L + si] = 1.0f;
            w[HB_BROW_IN_L + si] *= 1.0f - a, w[HB_BROW_OUT_L + si] *= 1.0f - a, w[HB_CHEEK_L + si] *= 1.0f - a;
        }
        (void)e;
    }
    float sum = 0.0f;
    for (int b = 1; b < HB_COUNT; b++) sum += w[b];
    if (sum > 1.0f)
        for (int b = 1; b < HB_COUNT; b++) w[b] /= sum;
    w[HB_HEAD] = fmaxf(0.0f, 1.0f - fminf(sum, 1.0f));
}

// --- The motion of the bones from the face values ---------------------------------------------------------------------
static mat4 hf_about(vec3 pivot, mat4 r, vec3 d) {
    return mat4_mul(mat4_translate(v3_add(pivot, d)), mat4_mul(r, mat4_translate(v3_scale(pivot, -1.0f))));
}

// The shapes that are sculpted (keys), not the bones' deformation, in the formas rig; the misto rig's keys.
static bool hf_sculpted(const char* n) {
    return strcmp(n, "cheekPuff") == 0 || strcmp(n, "mouthFunnel") == 0 || strcmp(n, "mouthPucker") == 0 ||
           strncmp(n, "noseSneer", 9) == 0 || strncmp(n, "mouthRoll", 9) == 0 || strcmp(n, "tongueOut") == 0;
}
static bool hf_mixed_key(const char* n) {
    return strcmp(n, "cheekPuff") == 0 || strcmp(n, "mouthFunnel") == 0 || strcmp(n, "mouthPucker") == 0 || strncmp(n, "noseSneer", 9) == 0;
}

// G[b]: each face bone's deformation (head local rest space -> posed, the head still) for the values v. rig: which
// values the bones take (MF_RIG_BONES: all; mixed: not the mixed keys'; shapes: not the sculpted ones).
static void hf_bone_motion(const float* v, int rig, mat4* G) {
#define FV(n) (face_arkit_find(n) >= 0 && use[face_arkit_find(n)] ? v[face_arkit_find(n)] : 0.0f)
    bool use[MF_ARKIT];
    for (int i = 0; i < MF_ARKIT; i++) {
        const char* n = face_arkit_name(i);
        use[i] = rig == MF_RIG_BONES || (rig == MF_RIG_SHAPES ? !hf_sculpted(n) : !hf_mixed_key(n));
    }
    vec3 h[HB_COUNT], t;
    for (int b = 0; b < HB_COUNT; b++) hb_rest(b, &h[b], &t), G[b] = mat4_identity();
    float side_shift = 0.008f * (FV("mouthLeft") - FV("mouthRight"));
    G[HB_JAW] = hf_about(h[HB_JAW], mat4_mul(mat4_rot_z(0.10f * (FV("jawLeft") - FV("jawRight"))), mat4_rot_x(0.32f * FV("jawOpen"))),
                         v3(0, -0.006f * FV("jawForward"), 0));
    float fp = FV("mouthFunnel"), pk = FV("mouthPucker");
    G[HB_LIP_DN] = mat4_mul(G[HB_JAW], mat4_translate(v3(side_shift, 0.004f * FV("mouthRollLower") - 0.004f * (fp + pk),
                                                         -0.004f * 0.5f * (FV("mouthLowerDownLeft") + FV("mouthLowerDownRight")) +
                                                             0.004f * FV("mouthShrugLower") + 0.0075f * FV("mouthClose") -
                                                             0.002f * FV("mouthRollLower") - 0.003f * fp)));
    G[HB_LIP_UP] = mat4_translate(v3(side_shift, 0.004f * FV("mouthRollUpper") - 0.004f * (fp + pk),
                                     0.0045f * 0.5f * (FV("mouthUpperUpLeft") + FV("mouthUpperUpRight")) + 0.003f * FV("mouthShrugUpper") -
                                         0.002f * FV("mouthClose") - 0.002f * FV("mouthRollUpper") + 0.002f * fp));
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? 1.0f : -1.0f;
        const char* L = si == 0 ? "Left" : "Right";
        char n[48];
#define FVS(base) (snprintf(n, sizeof n, "%s%s", base, L), FV(n))
        float smile = FVS("mouthSmile"), frown = FVS("mouthFrown"), stretch = FVS("mouthStretch"), dimple = FVS("mouthDimple");
        float press = FVS("mouthPress"), blink = FVS("eyeBlink"), wide = FVS("eyeWide"), squint = FVS("eyeSquint");
        float lin = FVS("eyeLookIn"), lout = FVS("eyeLookOut"), lup = FVS("eyeLookUp"), ldn = FVS("eyeLookDown");
        float bdown = FVS("browDown"), bout = FVS("browOuterUp"), csq = FVS("cheekSquint"), sneer = FVS("noseSneer");
#undef FVS
        vec3 corner = v3(s * (0.005f * smile + 0.006f * stretch + 0.003f * dimple - 0.006f * (fp + pk)) + side_shift,
                         -0.002f * smile + 0.002f * dimple - 0.003f * pk, 0.006f * smile - 0.006f * frown - 0.002f * stretch - 0.0015f * press);
        // the corner follows the jaw half way (the mouth opens at its corners too)
        vec3 jc = v3_sub(mat4_mul_point(G[HB_JAW], h[HB_CORNER_L + si]), h[HB_CORNER_L + si]);
        G[HB_CORNER_L + si] = mat4_translate(v3_add(corner, v3_scale(jc, 0.45f)));
        float up = 0.68f * blink - 0.16f * wide + 0.08f * squint + 0.12f * ldn - 0.06f * lup;
        float dn = -0.12f * blink - 0.15f * squint - 0.06f * csq + 0.04f * wide - 0.05f * ldn;
        G[HB_LID_UP_L + si] = hf_about(h[HB_LID_UP_L + si], mat4_rot_x(up), v3(0, 0, 0));
        G[HB_LID_DN_L + si] = hf_about(h[HB_LID_DN_L + si], mat4_rot_x(dn), v3(0, 0, 0));
        float yaw = s * 0.40f * (lout - lin), pitch = -0.30f * lup + 0.35f * ldn;
        G[HB_EYE_L + si] = hf_about(h[HB_EYE_L + si], mat4_mul(mat4_rot_z(yaw), mat4_rot_x(pitch)), v3(0, 0, 0));
        float inner = 0.006f * FV("browInnerUp") - 0.005f * bdown;
        G[HB_BROW_IN_L + si] = mat4_translate(v3(-s * 0.002f * bdown, 0, inner));
        G[HB_BROW_OUT_L + si] = mat4_translate(v3(0, 0, 0.0065f * bout - 0.004f * bdown + 0.002f * FV("browInnerUp")));
        float puff = FV("cheekPuff");
        G[HB_CHEEK_L + si] = mat4_translate(v3(s * 0.004f * puff, -0.004f * puff - 0.0015f * smile, 0.004f * csq + 0.002f * smile));
        G[HB_NOSE_L + si] = mat4_translate(v3(s * 0.0015f * sneer, 0, 0.004f * sneer));
    }
#undef FV
}

// The sculpted offsets of one key at a rest skin vertex p (head local).
static vec3 hf_sculpt(const char* n, vec3 p) {
    float front = hf_ss(-0.02f, -0.06f, p.y), mz = p.z - HF_MOUTH_Z, ax = fabsf(p.x);
    float side = p.x >= 0.0f ? 1.0f : -1.0f;
    float lips = hf_g(p.x / 0.028f, mz / 0.014f) * front;
    float upper = hf_ss(-0.0009f, 0.0009f, mz);
    if (strcmp(n, "cheekPuff") == 0) {
        float w = hf_g((ax - 0.045f) / 0.020f, (p.z + 0.035f) / 0.020f) * front;
        return v3(side * 0.006f * w, -0.008f * w, 0);
    }
    if (strcmp(n, "mouthFunnel") == 0) return v3(-p.x * 0.25f * lips, -0.008f * lips, mz * 0.45f * lips);
    if (strcmp(n, "mouthPucker") == 0) return v3(-p.x * 0.40f * lips, -0.011f * lips, -mz * 0.25f * lips);
    if (strncmp(n, "noseSneer", 9) == 0) {
        float s = strstr(n, "Left") ? 1.0f : -1.0f;
        float w = hf_g((p.x - s * 0.0145f) / 0.008f, (p.z + 0.034f) / 0.010f) * front;
        return v3(s * 0.0015f * w, 0, 0.0045f * w);
    }
    if (strcmp(n, "mouthRollLower") == 0) {
        float w = lips * (1.0f - upper);
        return v3(0, 0.005f * w, 0.0025f * w);
    }
    if (strcmp(n, "mouthRollUpper") == 0) {
        float w = lips * upper;
        return v3(0, 0.005f * w, -0.0025f * w);
    }
    if (strcmp(n, "Narinas_abertas") == 0) {
        float w = hf_g((ax - 0.0145f) / 0.006f, (p.z + 0.037f) / 0.007f) * front;
        return v3(side * 0.0035f * w, -0.001f * w, 0);
    }
    if (strcmp(n, "Bochecha_sugada") == 0) {
        float w = hf_g((ax - 0.046f) / 0.016f, (p.z + 0.032f) / 0.016f) * front;
        return v3(-side * 0.003f * w, 0.006f * w, 0);
    }
    return v3(0, 0, 0);
}

static const char* const k_extra[MF_EXTRA_KEYS] = { "Narinas_abertas", "Bochecha_sugada" };
const char* mf_extra_key_name(int i) { return i >= 0 && i < MF_EXTRA_KEYS ? k_extra[i] : ""; }
const char* mf_rig_name(int rig) {
    static const char* const n[MF_RIG_COUNT] = { "formas", "ossos", "misto", "controles" };
    return rig >= 0 && rig < MF_RIG_COUNT ? n[rig] : "?";
}

// --- The known motion ---------------------------------------------------------------------------------------------
// The range of motion: each pose a set of values at 1 (or the weight given).
typedef struct HfRomPose { const char* key[6]; float w[6]; } HfRomPose;
static const HfRomPose k_rom[] = {
    { { "jawOpen" }, { 1 } },
    { { "eyeBlinkLeft", "eyeBlinkRight" }, { 1, 1 } },
    { { "eyeWideLeft", "eyeWideRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight" }, { 1, 1, 1, 1, 1 } },
    { { "mouthSmileLeft", "mouthSmileRight", "cheekSquintLeft", "cheekSquintRight" }, { 1, 1, 1, 1 } },
    { { "mouthFrownLeft", "mouthFrownRight", "browDownLeft", "browDownRight" }, { 1, 1, 1, 1 } },
    { { "eyeLookOutLeft", "eyeLookInRight" }, { 1, 1 } },
    { { "eyeLookInLeft", "eyeLookOutRight" }, { 1, 1 } },
    { { "eyeLookUpLeft", "eyeLookUpRight" }, { 1, 1 } },
    { { "eyeLookDownLeft", "eyeLookDownRight" }, { 1, 1 } },
    { { "mouthPucker" }, { 1 } },
    { { "mouthFunnel", "jawOpen" }, { 1, 0.25f } },
    { { "cheekPuff" }, { 1 } },
    { { "noseSneerLeft", "noseSneerRight", "mouthUpperUpLeft", "mouthUpperUpRight" }, { 1, 1, 1, 1 } },
    { { "mouthStretchLeft", "mouthStretchRight", "mouthLowerDownLeft", "mouthLowerDownRight" }, { 1, 1, 1, 1 } },
    { { "eyeSquintLeft", "eyeSquintRight" }, { 1, 1 } },
    { { "mouthLeft", "jawLeft" }, { 1, 1 } },
    { { "mouthRight", "jawRight" }, { 1, 1 } },
    { { "jawForward", "mouthShrugLower", "mouthShrugUpper" }, { 1, 1, 1 } },
    { { "mouthRollLower", "mouthRollUpper" }, { 1, 1 } },
    { { "mouthPressLeft", "mouthPressRight", "mouthDimpleLeft", "mouthDimpleRight" }, { 1, 1, 1, 1 } },
    { { "mouthClose", "jawOpen" }, { 1, 0.4f } },
    { { "Narinas_abertas" }, { 1 } },
    { { "Bochecha_sugada" }, { 1 } },
};
#define HF_ROM_COUNT ((int)(sizeof k_rom / sizeof k_rom[0]))

double mf_motion_duration(const MfMotion* m) { return m->neutral_s + m->rom_s + m->perf_s; }
int mf_motion_segment(const MfMotion* m, double t) { return t < m->neutral_s ? 0 : (t < m->neutral_s + m->rom_s ? 1 : 2); }

static void hf_set(float* arkit, float* extra, const char* n, float v) {
    int i = face_arkit_find(n);
    if (i >= 0) arkit[i] = hf_clamp01(arkit[i] + v);
    for (int e = 0; e < MF_EXTRA_KEYS; e++)
        if (strcmp(n, k_extra[e]) == 0) extra[e] = hf_clamp01(extra[e] + v);
}

// A smooth bump: 0 outside [a, a + len], 1 in its middle, ramps of `ramp` seconds.
static float hf_bump(double t, double a, double len, double ramp) {
    if (t <= a || t >= a + len) return 0.0f;
    double u = fmin(t - a, a + len - t) / ramp;
    return u >= 1.0 ? 1.0f : (float)(u * u * (3.0 - 2.0 * u));
}

void mf_motion_at(const MfMotion* m, double t, float* arkit, float* extra, float head_rot[3], float head_pos[3]) {
    for (int i = 0; i < MF_ARKIT; i++) arkit[i] = 0.0f;
    for (int i = 0; i < MF_EXTRA_KEYS; i++) extra[i] = 0.0f;
    float tf = (float)t;
    // the head turns all along (smaller in the neutral and ROM segments)
    int seg = mf_motion_segment(m, t);
    float amp = seg == 2 ? 1.0f : 0.35f;
    head_rot[0] = amp * (0.32f * sinf(0.55f * tf) + 0.06f * sinf(1.7f * tf + 1.0f));          // yaw
    head_rot[1] = amp * (0.11f * sinf(0.83f * tf + 0.6f) + 0.03f * sinf(2.3f * tf));          // pitch
    head_rot[2] = amp * 0.06f * sinf(0.61f * tf + 2.0f);                                       // roll
    head_pos[0] = amp * 0.012f * sinf(0.37f * tf), head_pos[1] = amp * 0.010f * sinf(0.29f * tf + 1.0f);
    head_pos[2] = amp * 0.006f * sinf(0.47f * tf + 0.3f);
    if (seg == 0) return;
    if (seg == 1) {
        double u = (t - m->neutral_s) / m->rom_s * HF_ROM_COUNT;
        int k = (int)floor(u);
        if (k < 0 || k >= HF_ROM_COUNT) return;
        float w = hf_bump(u - k, 0.04, 0.92, 0.25);
        for (int j = 0; j < 6 && k_rom[k].key[j]; j++) hf_set(arkit, extra, k_rom[k].key[j], w * k_rom[k].w[j]);
        return;
    }
    // the performance
    double tp = t - m->neutral_s - m->rom_s;
    uint32_t sd = m->seed;
    // speech: bursts of syllables (jaw, lips) with pauses
    double cycle = fmod(tp, 3.2);
    if (cycle < 2.2) {
        float syl = 0.5f + 0.5f * sinf((float)(tp * 2.0 * 3.14159265 * 3.6));
        float env = hf_bump(cycle, 0.0, 2.2, 0.15);
        int s = (int)floor(tp * 3.6);
        float vowel = hf_rand(sd, (uint32_t)s * 7u);
        hf_set(arkit, extra, "jawOpen", env * syl * (0.25f + 0.45f * vowel));
        if (vowel > 0.70f) hf_set(arkit, extra, "mouthFunnel", env * syl * 0.7f);
        else if (vowel < 0.18f) hf_set(arkit, extra, "mouthPucker", env * syl * 0.8f);
        else if (vowel < 0.35f) hf_set(arkit, extra, "mouthStretchLeft", env * syl * 0.5f), hf_set(arkit, extra, "mouthStretchRight", env * syl * 0.5f);
        hf_set(arkit, extra, "mouthLowerDownLeft", env * syl * 0.3f * vowel), hf_set(arkit, extra, "mouthLowerDownRight", env * syl * 0.3f * vowel);
        hf_set(arkit, extra, "mouthUpperUpLeft", env * (1.0f - syl) * 0.25f), hf_set(arkit, extra, "mouthUpperUpRight", env * (1.0f - syl) * 0.25f);
        if (fmod(tp, 6.4) > 4.0) hf_set(arkit, extra, "mouthClose", env * (1.0f - syl) * 0.5f);
    }
    // smiles and frowns, brows
    float smile = hf_bump(tp, 1.2, 2.8, 0.4) * 0.8f + hf_bump(tp, 6.0, 1.5, 0.3) * 0.5f;
    hf_set(arkit, extra, "mouthSmileLeft", smile), hf_set(arkit, extra, "mouthSmileRight", smile * 0.85f);
    hf_set(arkit, extra, "cheekSquintLeft", smile * 0.6f), hf_set(arkit, extra, "cheekSquintRight", smile * 0.5f);
    float frown = hf_bump(tp, 4.3, 1.2, 0.3) * 0.7f;
    hf_set(arkit, extra, "mouthFrownLeft", frown), hf_set(arkit, extra, "mouthFrownRight", frown);
    hf_set(arkit, extra, "browDownLeft", frown * 0.8f), hf_set(arkit, extra, "browDownRight", frown * 0.8f);
    float brows = hf_bump(tp, 0.4, 1.0, 0.25) + hf_bump(tp, 3.0, 0.8, 0.2) * 0.6f + hf_bump(tp, 7.0, 0.7, 0.2);
    hf_set(arkit, extra, "browInnerUp", brows * 0.8f);
    hf_set(arkit, extra, "browOuterUpLeft", brows * 0.7f), hf_set(arkit, extra, "browOuterUpRight", brows * 0.6f);
    hf_set(arkit, extra, "eyeWideLeft", brows * 0.4f), hf_set(arkit, extra, "eyeWideRight", brows * 0.4f);
    // a pout, a puff, a sneer, the mouth to a side, the jaw
    hf_set(arkit, extra, "cheekPuff", hf_bump(tp, 5.0, 0.9, 0.2) * 0.9f);
    float sneer = hf_bump(tp, 2.4, 0.7, 0.15) * 0.8f;
    hf_set(arkit, extra, "noseSneerLeft", sneer), hf_set(arkit, extra, "noseSneerRight", sneer * 0.7f);
    hf_set(arkit, extra, "mouthLeft", hf_bump(tp, 3.6, 0.6, 0.15) * 0.7f);
    hf_set(arkit, extra, "mouthRight", hf_bump(tp, 7.6, 0.6, 0.15) * 0.6f);
    hf_set(arkit, extra, "jawLeft", hf_bump(tp, 6.6, 0.5, 0.15) * 0.5f);
    hf_set(arkit, extra, "mouthRollLower", hf_bump(tp, 5.6, 0.4, 0.1) * 0.6f);
    hf_set(arkit, extra, "eyeSquintLeft", hf_bump(tp, 4.6, 1.0, 0.2) * 0.5f), hf_set(arkit, extra, "eyeSquintRight", hf_bump(tp, 4.6, 1.0, 0.2) * 0.4f);
    // the character's own keys
    hf_set(arkit, extra, "Narinas_abertas", hf_bump(tp, 1.8, 0.9, 0.2) * 0.9f + hf_bump(tp, 6.9, 0.5, 0.1) * 0.6f);
    hf_set(arkit, extra, "Bochecha_sugada", hf_bump(tp, 3.9, 0.8, 0.2) * 0.8f);
    // blinks (both eyes, now and then one) every 1.6 to 3.2 s
    for (int b = 0; b < 8; b++) {
        double bt = 0.7 + 2.3 * b + 0.9 * hf_rand(sd, 100u + (uint32_t)b);
        float w = hf_bump(tp, bt, 0.16, 0.06);
        if (w <= 0.0f) continue;
        bool wink = b == 3;
        hf_set(arkit, extra, "eyeBlinkLeft", w);
        if (!wink) hf_set(arkit, extra, "eyeBlinkRight", w);
    }
    // saccades: the gaze jumps (40 ms) to a new place every 0.5 to 1.4 s and holds it
    double ts = 0.0;
    float gx = 0.0f, gy = 0.0f, px = 0.0f, py = 0.0f;
    for (int k = 0; k < 64 && ts <= tp; k++) {
        px = gx, py = gy;
        gx = 1.6f * (hf_rand(sd, 200u + (uint32_t)k) - 0.5f);
        gy = 1.4f * (hf_rand(sd, 300u + (uint32_t)k) - 0.5f);
        double next = ts + 0.5 + 0.9 * hf_rand(sd, 400u + (uint32_t)k);
        if (tp < next) {
            float a = hf_ss(0.0f, 0.04f, (float)(tp - ts));
            gx = px + (gx - px) * a, gy = py + (gy - py) * a;
            break;
        }
        ts = next;
    }
    // gx: + to the actor's left; gy: + up
    if (gx > 0.0f) hf_set(arkit, extra, "eyeLookOutLeft", gx), hf_set(arkit, extra, "eyeLookInRight", gx);
    else hf_set(arkit, extra, "eyeLookInLeft", -gx), hf_set(arkit, extra, "eyeLookOutRight", -gx);
    if (gy > 0.0f) hf_set(arkit, extra, "eyeLookUpLeft", gy), hf_set(arkit, extra, "eyeLookUpRight", gy);
    else hf_set(arkit, extra, "eyeLookDownLeft", -gy), hf_set(arkit, extra, "eyeLookDownRight", -gy);
    // a blink wins over the wide eyes
    for (int s = 0; s < 2; s++) {
        int bl = face_arkit_find(s == 0 ? "eyeBlinkLeft" : "eyeBlinkRight"), wd = face_arkit_find(s == 0 ? "eyeWideLeft" : "eyeWideRight");
        arkit[wd] *= 1.0f - arkit[bl];
    }
}

// --- Building the scene -----------------------------------------------------------------------------------------------
static vec3 hf_look_euler(vec3 pos, vec3 target) {
    vec3 f = v3_norm(v3_sub(target, pos));
    vec3 up = fabsf(f.z) > 0.999f ? v3(0, 1, 0) : v3(0, 0, 1);
    vec3 r = v3_norm(v3_cross(f, up));
    vec3 u = v3_cross(r, f);
    mat4 m = mat4_identity();
    m.m[0] = r.x, m.m[1] = r.y, m.m[2] = r.z;
    m.m[4] = u.x, m.m[5] = u.y, m.m[6] = u.z;
    m.m[8] = -f.x, m.m[9] = -f.y, m.m[10] = -f.z;
    return mat4_to_euler_xyz(m);
}

static int hf_material(Scene* s, const char* name, float r, float g, float b, float rough) {
    int m = scene_add_material(s, name);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    int pn = nodetree_surface_principled(t);
    const NodeDef* pd = node_def(NODE_BSDF_PRINCIPLED);
    for (int k = 0; pn >= 0 && pd && k < pd->nin; k++) {
        if (strcmp(pd->in[k].name, "Base Color") == 0)
            t->nodes[pn].in[k][0] = r, t->nodes[pn].in[k][1] = g, t->nodes[pn].in[k][2] = b, t->nodes[pn].in[k][3] = 1.0f;
        else if (strcmp(pd->in[k].name, "Roughness") == 0)
            t->nodes[pn].in[k][0] = rough;
    }
    return m;
}

enum { HM_SKIN = 0, HM_LIPS, HM_MOUTH, HM_BROW, HM_HAIR, HM_LASH, HM_SCLERA, HM_IRIS, HM_PUPIL, HM_COUNT };

static void hf_slots(Object* o, const int* mats, int count) {
    for (int k = 0; k < count; k++)
        if (o->slot_count <= k && !object_add_slot(o)) break;
    for (int k = 0; k < count && k < o->slot_count; k++) o->mat_slots[k] = mats[k];
}

// The paint of a skin face by its center at rest (head local) and how deep it was pulled in.
static int hf_paint(vec3 c, float mouth, float lid, float beta, int eye_open, float lid_a) {
    float ax = fabsf(c.x), mz = c.z - HF_MOUTH_Z;
    if (mouth > 0.003f) return HM_MOUTH;
    if (eye_open) return HM_LASH;
    // the lash line: the lid's skin just past the margin
    if (lid > 0.75f) {
        float m = hf_margin(lid_a, beta > 0.0f);
        if (beta > 0.0f ? (beta > m && beta < m + 0.16f) : (beta < m && beta > m - 0.07f)) return HM_LASH;
    }
    // hair: above the hairline in front, on the top, sides and back
    float hairline = 0.064f + 0.012f * (ax / 0.05f) * (ax / 0.05f);
    if (c.y < -0.04f ? c.z > hairline : (c.z > 0.035f - 0.6f * fmaxf(0.0f, c.y + 0.02f) || (c.y > 0.03f && c.z > -0.07f) || (ax > 0.07f && c.z > 0.02f)))
        return HM_HAIR;
    // brows
    if (c.y < -0.05f && ax > 0.010f && ax < 0.053f) {
        float u = (ax - 0.031f) / 0.023f;
        float zb = 0.025f + 0.006f * (1.0f - u * u);
        float th = 0.0030f - 0.0012f * hf_ss(0.0f, 1.0f, (ax - 0.012f) / 0.04f);
        if (fabsf(c.z - zb) < th) return HM_BROW;
    }
    // lips
    if (c.y < -0.06f && ax < 0.026f) {
        float hu = 0.0075f * sqrtf(fmaxf(0.0f, 1.0f - (c.x / 0.026f) * (c.x / 0.026f)));
        float hl = 0.0095f * sqrtf(fmaxf(0.0f, 1.0f - (c.x / 0.024f) * (c.x / 0.024f)));
        if (mz >= 0.0f && mz < hu) return HM_LIPS;
        if (mz < 0.0f && -mz < hl) return HM_LIPS;
    }
    return HM_SKIN;
}

static int hf_add_sphere(Scene* s, int seg, int rings) {
    int o = scene_add_uv_sphere(s, seg, rings, 1.0f, v3(0, 0, 0));
    return o;
}

// The armature modifier on a mesh object (the mesh in armature space: object and armature at the origin).
static void hf_skin_to(Scene* s, int o, int arm) {
    scene_set_parent(s, o, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s->objects[o].deform_modifier = true;
    s->objects[o].deform_armature = arm;
}

static void hf_key(Mesh* m, const char* name, const vec3* d) {
    if (!m->sk || m->sk->count == 0) shapekey_add(m, "Basis", false);
    int k = shapekey_add(m, name, false);
    if (k >= 0) shapekey_set_offsets(m, k, d);
}

// The bones' local axis (index, sign) closest to a head axis.
static void hf_local_axis(const Bone* b, vec3 axis, int* k, float* sign) {
    float best = -1.0f;
    for (int i = 0; i < 3; i++) {
        vec3 c = v3(b->rest.m[i * 4], b->rest.m[i * 4 + 1], b->rest.m[i * 4 + 2]);
        float d = v3_dot(c, axis);
        if (fabsf(d) > best) best = fabsf(d), *k = i, *sign = d >= 0.0f ? 1.0f : -1.0f;
    }
}

// A Transformation constraint: the control's location axis `from` (local) over [lo, hi] (m) mapped onto the owner's
// location (to 0: a head-space vector at each end) or rotation (to 1: about a head axis, radians at each end).
static void hf_xform(Armature* a, int owner, const char* ctrl, int from, float lo, float hi, int to, vec3 v_lo, vec3 v_hi) {
    Bone* b = &a->bones[owner];
    int c = bone_constraint_add(b, CON_TRANSFORMATION);
    if (c < 0) return;
    BoneConstraint* k = &b->cons[c];
    snprintf(k->target, sizeof k->target, "%s", ctrl);
    k->owner_space = k->target_space = CON_SPACE_LOCAL;
    k->xform.from = 0;
    k->xform.to = (uint8_t)to;
    k->xform.mix = MIX_ADD;
    for (int i = 0; i < 3; i++) k->xform.from_min[i] = k->xform.from_max[i] = 0.0f, k->xform.map[i] = (uint8_t)from;
    k->xform.from_min[from] = lo, k->xform.from_max[from] = hi;
    // the owner's local axes: R_rest^T applied to the head-space vectors (rotations: about one local axis)
    for (int i = 0; i < 3; i++) k->xform.to_min[i] = k->xform.to_max[i] = 0.0f;
    if (to == 0) {
        for (int i = 0; i < 3; i++) {
            vec3 c3 = v3(b->rest.m[i * 4], b->rest.m[i * 4 + 1], b->rest.m[i * 4 + 2]);
            k->xform.to_min[i] = v3_dot(c3, v_lo), k->xform.to_max[i] = v3_dot(c3, v_hi);
        }
    } else {
        // v_lo / v_hi: (axis * angle) about a head axis
        float lo_a = v3_len(v_lo), hi_a = v3_len(v_hi);
        vec3 ax = lo_a > hi_a ? v3_scale(v_lo, 1.0f / lo_a) : v3_scale(v_hi, 1.0f / fmaxf(hi_a, 1e-9f));
        int li = 0;
        float sg = 1.0f;
        hf_local_axis(b, ax, &li, &sg);
        k->xform.to_min[li] = sg * v3_dot(v_lo, ax), k->xform.to_max[li] = sg * v3_dot(v_hi, ax);
    }
}

static void hf_key_driver(Scene* s, int mesh_obj, const char* key, int arm, const char* ctrl, int transform, float range) {
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    int d = rig_driver_add(s, mesh_obj, "", CH_PROP, path);
    if (d < 0) return;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "clamp(v / %.6f, 0, 1)", range);
    dr->var_count = 1;
    DriverVar* v = &dr->vars[0];
    memset(v, 0, sizeof *v);
    snprintf(v->name, sizeof v->name, "v");
    v->type = DVAR_TRANSFORM;
    v->t[0].object = arm;
    snprintf(v->t[0].bone, sizeof v->t[0].bone, "%s", ctrl);
    v->t[0].transform = transform;
    v->t[0].space = DSPACE_TRANSFORM;
    v->t[1].object = -1;
    rig_touch(s);
}

// The controls of the faceboard rig: name, place on the face (head local), and the knob's meaning.
enum { HC_JAW = 0, HC_CORNER_L, HC_CORNER_R, HC_LID_L, HC_LID_R, HC_EYES, HC_BROW_L, HC_BROW_R, HC_CHEEK, HC_MOUTH, HC_NOSE, HC_COUNT };
static const struct { const char* name; float x, z; } k_hc[HC_COUNT] = {
    { "CTRL_Mandibula", 0.0f, -0.105f }, { "CTRL_Canto.L", 0.045f, -0.065f }, { "CTRL_Canto.R", -0.045f, -0.065f },
    { "CTRL_Palpebra.L", 0.050f, 0.004f }, { "CTRL_Palpebra.R", -0.050f, 0.004f }, { "CTRL_Olhos", 0.0f, 0.004f },
    { "CTRL_Sobrancelha.L", 0.035f, 0.045f }, { "CTRL_Sobrancelha.R", -0.035f, 0.045f }, { "CTRL_Bochecha", 0.065f, -0.030f },
    { "CTRL_Boca", 0.0f, -0.082f }, { "CTRL_Nariz", 0.0f, -0.030f },
};
#define HC_RANGE 0.01f // the knob's edge moves the control bone 1 cm

// The knobs (x, y per control, -1..1) for the face values: the faceboard rig's truth.
static void hf_controls_from(const float* v, float* c) {
#define FV(n) v[face_arkit_find(n)]
    for (int i = 0; i < HC_COUNT * 2; i++) c[i] = 0.0f;
    c[HC_JAW * 2] = 0.6f * (FV("jawLeft") - FV("jawRight")), c[HC_JAW * 2 + 1] = -FV("jawOpen");
    c[HC_CORNER_L * 2] = 0.8f * FV("mouthStretchLeft"), c[HC_CORNER_L * 2 + 1] = FV("mouthSmileLeft") - FV("mouthFrownLeft");
    c[HC_CORNER_R * 2] = -0.8f * FV("mouthStretchRight"), c[HC_CORNER_R * 2 + 1] = FV("mouthSmileRight") - FV("mouthFrownRight");
    c[HC_LID_L * 2 + 1] = 0.5f * FV("eyeWideLeft") - FV("eyeBlinkLeft");
    c[HC_LID_R * 2 + 1] = 0.5f * FV("eyeWideRight") - FV("eyeBlinkRight");
    c[HC_EYES * 2] = 0.5f * (FV("eyeLookOutLeft") - FV("eyeLookInLeft") + FV("eyeLookInRight") - FV("eyeLookOutRight"));
    c[HC_EYES * 2 + 1] = 0.5f * (FV("eyeLookUpLeft") + FV("eyeLookUpRight") - FV("eyeLookDownLeft") - FV("eyeLookDownRight"));
    c[HC_BROW_L * 2 + 1] = 0.5f * (FV("browInnerUp") + FV("browOuterUpLeft")) - FV("browDownLeft");
    c[HC_BROW_R * 2 + 1] = 0.5f * (FV("browInnerUp") + FV("browOuterUpRight")) - FV("browDownRight");
    c[HC_CHEEK * 2 + 1] = FV("cheekPuff");
    c[HC_MOUTH * 2] = FV("mouthFunnel"), c[HC_MOUTH * 2 + 1] = FV("mouthPucker");
    c[HC_NOSE * 2 + 1] = 0.5f * (FV("noseSneerLeft") + FV("noseSneerRight"));
    for (int i = 0; i < HC_COUNT * 2; i++) c[i] = fmaxf(-1.0f, fminf(1.0f, c[i]));
#undef FV
}

static void hf_controls_rig(Scene* s, MfHead* h, Armature* a) {
    vec3 C = h->center;
    int head = h->bone[HB_HEAD];
    for (int i = 0; i < HC_COUNT; i++) {
        vec3 p = v3_add(C, v3(k_hc[i].x, -0.16f, k_hc[i].z));
        int b = armature_add_bone(a, k_hc[i].name, p, v3_add(p, v3(0, 0.01f, 0)));
        h->ctrl_bone[i] = b;
        if (b < 0) continue;
        a->bones[b].deform = false;
        armature_set_bone_parent(a, b, head, false);
        a->bones[b].lock_loc[1] = true;
        for (int k = 0; k < 3; k++) a->bones[b].lock_rot[k] = a->bones[b].lock_scale[k] = true;
        if (a->face_board_count < TL_FACE_BOARD_MAX) {
            FaceBoardItem* it = &a->face_board[a->face_board_count++];
            memset(it, 0, sizeof *it);
            snprintf(it->bone, sizeof it->bone, "%s", k_hc[i].name);
            snprintf(it->label, sizeof it->label, "%s", k_hc[i].name + 5);
            it->w = 0.15f, it->h = 0.09f;
            it->range = HC_RANGE;
            it->mode = FGM_MOVE;
        }
    }
    h->ctrl_count = HC_COUNT * 2;
    armature_update(a);
    face_board_layout(a);
    const float R = HC_RANGE;
#define B(i) h->bone[i]
#define CN(i) k_hc[i].name
    // jaw: knob y down opens (about head X), x turns it sideways (about head Z)
    hf_xform(a, B(HB_JAW), CN(HC_JAW), 2, -R, 0.0f, 1, v3(0.32f, 0, 0), v3(0, 0, 0));
    hf_xform(a, B(HB_JAW), CN(HC_JAW), 0, -R, R, 1, v3(0, 0, -0.10f / 0.6f), v3(0, 0, 0.10f / 0.6f));
    // corners: x out (stretch), y up (smile) / down (frown)
    for (int si = 0; si < 2; si++) {
        float s = si == 0 ? 1.0f : -1.0f;
        int cb = B(HB_CORNER_L + si);
        const char* cc = CN(HC_CORNER_L + si);
        hf_xform(a, cb, cc, 0, -R, R, 0, v3(-0.0075f, 0, 0.0025f * s), v3(0.0075f, 0, -0.0025f * s));
        hf_xform(a, cb, cc, 2, -R, R, 0, v3(0, 0.002f, -0.006f), v3(0, -0.002f, 0.006f));
        int lu = B(HB_LID_UP_L + si), ld = B(HB_LID_DN_L + si);
        const char* lc = CN(HC_LID_L + si);
        hf_xform(a, lu, lc, 2, -R, 0.0f, 1, v3(0.68f, 0, 0), v3(0, 0, 0));
        hf_xform(a, lu, lc, 2, 0.0f, R, 1, v3(0, 0, 0), v3(-0.32f, 0, 0));
        hf_xform(a, ld, lc, 2, -R, 0.0f, 1, v3(-0.12f, 0, 0), v3(0, 0, 0));
        int eb = B(HB_EYE_L + si);
        hf_xform(a, eb, CN(HC_EYES), 0, -R, R, 1, v3(0, 0, -0.40f), v3(0, 0, 0.40f));
        hf_xform(a, eb, CN(HC_EYES), 2, -R, R, 1, v3(0.33f, 0, 0), v3(-0.33f, 0, 0));
        const char* bc = CN(HC_BROW_L + si);
        hf_xform(a, B(HB_BROW_IN_L + si), bc, 2, -R, R, 0, v3(0, 0, -0.0055f), v3(0, 0, 0.0055f));
        hf_xform(a, B(HB_BROW_OUT_L + si), bc, 2, -R, R, 0, v3(0, 0, -0.005f), v3(0, 0, 0.005f));
    }
#undef B
#undef CN
    // shape keys by drivers
    int mo = h->mesh[0];
    hf_key_driver(s, mo, "cheekPuff", h->arm, k_hc[HC_CHEEK].name, DT_LOC_Z, R);
    hf_key_driver(s, mo, "mouthFunnel", h->arm, k_hc[HC_MOUTH].name, DT_LOC_X, R);
    hf_key_driver(s, mo, "mouthPucker", h->arm, k_hc[HC_MOUTH].name, DT_LOC_Z, R);
    hf_key_driver(s, mo, "noseSneerLeft", h->arm, k_hc[HC_NOSE].name, DT_LOC_Z, R);
    hf_key_driver(s, mo, "noseSneerRight", h->arm, k_hc[HC_NOSE].name, DT_LOC_Z, R);
}

bool mf_head_build(Scene* s, int rig, MfHead* h, char* err, size_t cap) {
    memset(h, 0, sizeof *h);
    h->s = s;
    h->rig = rig;
    for (int b = 0; b < MF_MAX_BONES; b++) h->bone[b] = -1;
    for (int b = 0; b < MF_MAX_CTRL; b++) h->ctrl_bone[b] = -1;
    scene_init_empty(s);
    s->render.world_color[0] = 0.55f, s->render.world_color[1] = 0.58f, s->render.world_color[2] = 0.65f;
    s->render.world_strength = 0.8f;
    world_set_color(&s->world, &s->render, s->render.world_color, 0.8f);
    int mats[HM_COUNT] = {
        hf_material(s, "Pele", 0.78f, 0.56f, 0.46f, 0.45f), hf_material(s, "Labios", 0.62f, 0.28f, 0.28f, 0.35f),
        hf_material(s, "Boca", 0.18f, 0.03f, 0.03f, 0.8f), hf_material(s, "Sobrancelha", 0.09f, 0.06f, 0.045f, 0.9f),
        hf_material(s, "Cabelo", 0.12f, 0.08f, 0.05f, 0.6f), hf_material(s, "Cilios", 0.05f, 0.035f, 0.03f, 0.8f),
        hf_material(s, "Esclera", 0.86f, 0.83f, 0.80f, 0.15f), hf_material(s, "Iris", 0.28f, 0.16f, 0.08f, 0.2f),
        hf_material(s, "Pupila", 0.01f, 0.01f, 0.01f, 0.1f),
    };
    int fundo_m = hf_material(s, "Fundo", 0.42f, 0.45f, 0.50f, 0.9f), camisa_m = hf_material(s, "Camisa", 0.20f, 0.30f, 0.45f, 0.7f);
    h->center = v3(0, 0, HF_CZ);
    int back = scene_add_primitive(s, PRIM_PLANE, v3(0, 1.2f, HF_CZ));
    if (back >= 0) {
        s->objects[back].scale = v3(2, 2, 1);
        s->objects[back].rot = v3(TL_DEG2RAD(90.0f), 0, 0);
        int bm = fundo_m;
        Object* o = &s->objects[back];
        if (o->slot_count < 1) object_add_slot(o);
        if (o->slot_count > 0) o->mat_slots[0] = bm;
    }
    h->cam = scene_add_camera(s, v3(0, -0.5f, HF_CZ), v3(0, 0, 0));
    if (h->cam < 0) return snprintf(err, cap, "sem memória (câmera)"), false;
    // lights: a key light from the front left, a fill
    h->sun = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN);
    if (h->sun < 0) return snprintf(err, cap, "sem memória (luz)"), false;
    s->objects[h->sun].rot = hf_look_euler(v3(0.6f, -1.0f, 0.7f), v3(0, 0, 0));
    s->objects[h->sun].light_power_w = 3.2f;
    s->objects[h->sun].light_angle = TL_DEG2RAD(6.0f);
    int fill = scene_add_light_type(s, v3(0, 0, 10), LIGHT_SUN);
    if (fill >= 0) {
        s->objects[fill].rot = hf_look_euler(v3(-0.8f, -1.0f, 0.2f), v3(0, 0, 0));
        s->objects[fill].light_power_w = 1.2f;
        s->objects[fill].light_angle = TL_DEG2RAD(20.0f);
    }
    // the armature
    h->arm = scene_add_armature(s, v3(0, 0, 0));
    if (h->arm < 0) return snprintf(err, cap, "sem memória (armature)"), false;
    scene_rename_object(s, h->arm, "Rig_rosto");
    Armature* a = object_armature(s, &s->objects[h->arm]);
    if (!a) return snprintf(err, cap, "sem memória (armature)"), false;
    a->bone_count = 0;
    a->revision++;
    for (int b = 0; b < HB_COUNT; b++) {
        if (!hb_in_rig(b, rig)) continue;
        vec3 hh, tt;
        hb_rest(b, &hh, &tt);
        int bi = armature_add_bone(a, k_hb_name[b], v3_add(h->center, hh), v3_add(h->center, tt));
        if (bi < 0) return snprintf(err, cap, "sem memória (ossos)"), false;
        h->bone[b] = bi;
    }
    for (int b = 1; b < HB_COUNT; b++)
        if (h->bone[b] >= 0) {
            int p = hb_parent(b);
            armature_set_bone_parent(a, h->bone[b], h->bone[p] >= 0 ? h->bone[p] : h->bone[HB_HEAD], false);
        }
    // locks (the solver reads them): translation bones keep their rotation, the lids and eyes their place
    for (int b = 1; b < HB_COUNT; b++) {
        if (h->bone[b] < 0) continue;
        Bone* bn = &a->bones[h->bone[b]];
        bool rot_only = b == HB_LID_UP_L || b == HB_LID_UP_R || b == HB_LID_DN_L || b == HB_LID_DN_R || b == HB_EYE_L || b == HB_EYE_R;
        bool loc_only = !rot_only && b != HB_JAW;
        for (int k = 0; k < 3; k++) {
            bn->lock_loc[k] = rot_only;
            bn->lock_rot[k] = loc_only;
        }
        if (b == HB_EYE_L || b == HB_EYE_R) bn->lock_rot[1] = true; // no twist
        if (b == HB_LID_UP_L || b == HB_LID_UP_R || b == HB_LID_DN_L || b == HB_LID_DN_R) bn->lock_rot[1] = bn->lock_rot[2] = true;
    }
    h->bone_count = HB_COUNT;
    armature_update(a);
    // the lids turn about their local X only: limits for the solver (a Limit Rotation on the lids, as rigs do)
    for (int b = HB_LID_UP_L; b <= HB_LID_DN_R; b++) {
        if (h->bone[b] < 0) continue;
        Bone* bn = &a->bones[h->bone[b]];
        int c = bone_constraint_add(bn, CON_LIMIT_ROTATION);
        if (c < 0) continue;
        BoneConstraint* k = &bn->cons[c];
        k->axis[0] = true;
        bool up = b <= HB_LID_UP_R;
        int li = 0;
        float sg = 1.0f;
        hf_local_axis(bn, v3(1, 0, 0), &li, &sg);
        float lo = up ? -0.40f : -0.40f, hi = up ? 0.90f : 0.20f;
        k->min[0] = sg > 0.0f ? lo : -hi, k->max[0] = sg > 0.0f ? hi : -lo;
    }
    // the skin
    int ho = hf_add_sphere(s, 320, 240);
    if (ho < 0) return snprintf(err, cap, "sem memória (cabeça)"), false;
    scene_rename_object(s, ho, "Cabeca");
    h->mesh[0] = ho;
    Mesh* m = &s->meshes[s->objects[ho].mesh];
    HfVert* vi = calloc(m->vert_count, sizeof(HfVert));
    vec3* rest = malloc((size_t)m->vert_count * sizeof(vec3));
    if (!vi || !rest) {
        free(vi), free(rest);
        return snprintf(err, cap, "sem memória"), false;
    }
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = hf_skin(v3_norm(m->co[i]), &vi[i]);
        rest[i] = p;
        m->co[i] = v3_add(h->center, p);
    }
    mesh_rebuild(m);
    mesh_set_smooth(m, true);
    hf_slots(&s->objects[ho], mats, HM_COUNT);
    if (m->face_mat)
        for (uint32_t f = 0; f < m->face_count; f++) {
            vec3 c = v3(0, 0, 0);
            float mouth = 0.0f, lid = 0.0f, beta = 0.0f, la = 0.0f;
            int open = 0;
            uint32_t n = m->face_size[f];
            for (uint32_t l = 0; l < n; l++) {
                uint32_t v = m->loops[m->face_start[f] + l];
                c = v3_add(c, rest[v]);
                mouth += vi[v].mouth, lid += vi[v].lid, beta += vi[v].lid_beta;
                open |= vi[v].eye_open != 0;
            }
            float inv = 1.0f / (float)(n ? n : 1);
            c = v3_scale(c, inv);
            if (lid > 0.0f) {
                float s2 = c.x >= 0.0f ? 1.0f : -1.0f;
                vec3 nn = v3_norm(v3_sub(c, hf_eye_center(s2)));
                la = atan2f(s2 * nn.x, -nn.y);
            }
            m->face_mat[f] = (uint16_t)hf_paint(c, mouth * inv, lid * inv, beta * inv, open, la);
        }
    // every material must be used (a scene with a material no face uses renders the later ones black: see mc7.md)
    if (m->face_mat) {
        uint32_t used[HM_COUNT] = { 0 };
        for (uint32_t f = 0; f < m->face_count; f++) used[m->face_mat[f] < HM_COUNT ? m->face_mat[f] : 0]++;
        for (int k = 0; k < HM_SCLERA; k++)
            if (!used[k]) {
                free(vi), free(rest);
                return snprintf(err, cap, "a pintura da cabeça não usa o material %d", k), false;
            }
    }
    // weights (all rigs: the shapes rig's face is all on the head bone)
    float w[HB_COUNT];
    int grp[HB_COUNT];
    for (int b = 0; b < HB_COUNT; b++) grp[b] = h->bone[b] >= 0 ? mesh_vgroup_add(m, k_hb_name[b]) : -1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        hb_weights(rest[v], &vi[v], w);
        float head_w = w[HB_HEAD];
        for (int b = 1; b < HB_COUNT; b++)
            if (grp[b] < 0) head_w += w[b];
        for (int b = 0; b < HB_COUNT; b++) {
            float x = b == HB_HEAD ? head_w : w[b];
            if (grp[b] >= 0 && x > 1e-4f) mesh_set_weight(m, grp[b], v, x);
        }
    }
    mesh_weights_changed(m);
    hf_skin_to(s, ho, h->arm);
    // the eyeballs
    for (int si = 0; si < 2; si++) {
        float sd = si == 0 ? 1.0f : -1.0f;
        int eo = hf_add_sphere(s, 64, 40);
        if (eo < 0) break;
        scene_rename_object(s, eo, si == 0 ? "Olho.L" : "Olho.R");
        h->mesh[1 + si] = eo;
        Mesh* em = &s->meshes[s->objects[eo].mesh];
        vec3 e = hf_eye_center(sd);
        for (uint32_t i = 0; i < em->vert_count; i++) em->co[i] = v3_add(v3_add(h->center, e), v3_scale(v3_norm(em->co[i]), HF_EYE_R));
        mesh_rebuild(em);
        mesh_set_smooth(em, true);
        int emats[3] = { mats[HM_SCLERA], mats[HM_IRIS], mats[HM_PUPIL] };
        hf_slots(&s->objects[eo], emats, 3);
        if (em->face_mat)
            for (uint32_t f = 0; f < em->face_count; f++) {
                vec3 c = v3(0, 0, 0);
                uint32_t n = em->face_size[f];
                for (uint32_t l = 0; l < n; l++) c = v3_add(c, em->co[em->loops[em->face_start[f] + l]]);
                c = v3_sub(v3_scale(c, 1.0f / (float)(n ? n : 1)), v3_add(h->center, e));
                float ang = acosf(fmaxf(-1.0f, fminf(1.0f, -c.y / fmaxf(v3_len(c), 1e-9f))));
                em->face_mat[f] = (uint16_t)(ang < 0.20f ? 2 : (ang < 0.52f ? 1 : 0));
            }
        int eb = h->bone[HB_EYE_L + si] >= 0 ? HB_EYE_L + si : HB_HEAD;
        int g = mesh_vgroup_add(em, k_hb_name[eb]);
        for (uint32_t v = 0; v < em->vert_count; v++) mesh_set_weight(em, g, v, 1.0f);
        mesh_weights_changed(em);
        hf_skin_to(s, eo, h->arm);
        h->mesh_count = 2 + si;
    }
    h->mesh_count = 3;
    // the shape keys
    vec3* d = malloc((size_t)m->vert_count * sizeof(vec3));
    if (!d) {
        free(vi), free(rest);
        return snprintf(err, cap, "sem memória"), false;
    }
    if (rig == MF_RIG_SHAPES) {
        // each ARKit value alone: the bones' deformation (skinning by the weights) plus the sculpted offsets
        mat4 G[HB_COUNT];
        float v52[MF_ARKIT];
        for (int k = 0; k < MF_ARKIT; k++) {
            const char* n = face_arkit_name(k);
            memset(v52, 0, sizeof v52);
            v52[k] = 1.0f;
            hf_bone_motion(v52, MF_RIG_SHAPES, G);
            for (uint32_t v = 0; v < m->vert_count; v++) {
                hb_weights(rest[v], &vi[v], w);
                vec3 q = v3(0, 0, 0);
                for (int b = 0; b < HB_COUNT; b++)
                    if (w[b] > 0.0f) q = v3_add(q, v3_scale(mat4_mul_point(G[b], rest[v]), w[b]));
                d[v] = v3_add(v3_sub(q, rest[v]), hf_sculpted(n) ? hf_sculpt(n, rest[v]) : v3(0, 0, 0));
            }
            hf_key(m, n, d);
            // the eyeballs turn by keys too
            for (int si = 0; si < 2; si++) {
                Mesh* em = &s->meshes[s->objects[h->mesh[1 + si]].mesh];
                if (strncmp(n, "eyeLook", 7) != 0 || !strstr(n, si == 0 ? "Left" : "Right")) continue;
                vec3* de = malloc((size_t)em->vert_count * sizeof(vec3));
                if (!de) continue;
                for (uint32_t v = 0; v < em->vert_count; v++)
                    de[v] = v3_sub(mat4_mul_point(G[HB_EYE_L + si], v3_sub(em->co[v], h->center)), v3_sub(em->co[v], h->center));
                hf_key(em, n, de);
                free(de);
            }
        }
        for (int e = 0; e < MF_EXTRA_KEYS; e++) {
            for (uint32_t v = 0; v < m->vert_count; v++) d[v] = hf_sculpt(k_extra[e], rest[v]);
            hf_key(m, k_extra[e], d);
        }
    } else {
        for (int k = 0; k < MF_ARKIT; k++) {
            const char* n = face_arkit_name(k);
            if (rig == MF_RIG_BONES || !hf_mixed_key(n)) continue;
            for (uint32_t v = 0; v < m->vert_count; v++) d[v] = hf_sculpt(n, rest[v]);
            hf_key(m, n, d);
        }
    }
    free(d);
    free(vi);
    free(rest);
    // ears and a neck (the ears on the head bone)
    for (int si = 0; si < 2; si++) {
        float sd = si == 0 ? 1.0f : -1.0f;
        int eo = hf_add_sphere(s, 24, 16);
        if (eo < 0) break;
        scene_rename_object(s, eo, si == 0 ? "Orelha.L" : "Orelha.R");
        Mesh* em = &s->meshes[s->objects[eo].mesh];
        for (uint32_t i = 0; i < em->vert_count; i++) {
            vec3 p = em->co[i];
            em->co[i] = v3_add(h->center, v3(sd * (0.080f + 0.008f * p.x * sd), 0.010f + 0.017f * p.y, -0.006f + 0.031f * p.z));
        }
        mesh_rebuild(em);
        mesh_set_smooth(em, true);
        Object* o = &s->objects[eo];
        if (o->slot_count < 1) object_add_slot(o);
        if (o->slot_count > 0) o->mat_slots[0] = mats[HM_SKIN];
        int g = mesh_vgroup_add(em, k_hb_name[HB_HEAD]);
        for (uint32_t v = 0; v < em->vert_count; v++) mesh_set_weight(em, g, v, 1.0f);
        mesh_weights_changed(em);
        hf_skin_to(s, eo, h->arm);
    }
    int neck = hf_add_sphere(s, 32, 16);
    if (neck >= 0) {
        Mesh* nm = &s->meshes[s->objects[neck].mesh];
        for (uint32_t i = 0; i < nm->vert_count; i++) {
            vec3 p = nm->co[i];
            nm->co[i] = v3_add(h->center, v3(0.052f * p.x, 0.012f + 0.050f * p.y, -0.20f + 0.085f * p.z));
        }
        mesh_rebuild(nm);
        mesh_set_smooth(nm, true);
        Object* o = &s->objects[neck];
        if (o->slot_count < 1) object_add_slot(o);
        if (o->slot_count > 0) o->mat_slots[0] = mats[HM_SKIN];
        int sh = hf_add_sphere(s, 40, 20);
        if (sh >= 0) {
            Mesh* sm = &s->meshes[s->objects[sh].mesh];
            for (uint32_t i = 0; i < sm->vert_count; i++) {
                vec3 p = sm->co[i];
                sm->co[i] = v3_add(h->center, v3(0.20f * p.x, 0.03f + 0.11f * p.y, -0.33f + 0.09f * p.z));
            }
            mesh_rebuild(sm);
            mesh_set_smooth(sm, true);
            Object* so = &s->objects[sh];
            if (so->slot_count < 1) object_add_slot(so);
            if (so->slot_count > 0) so->mat_slots[0] = camisa_m;
        }
    }
    if (rig == MF_RIG_CONTROLS) hf_controls_rig(s, h, a);
    armature_update(a);
    // the outer eye corners' distance at rest (the actor's scale), the camera
    h->eye_span = 2.0f * (HF_EYE_X + HF_EYE_R * sinf(HF_EYE_AMAX) * 0.95f);
    scene_evaluate(s, 0);
    return true;
}

// The head's pose (its bone's deformation) for a turn and a shift.
static mat4 hf_head_motion(const MfHead* h, const float rot[3], const float pos[3]) {
    vec3 neck = v3_add(h->center, v3(0, 0.01f, HF_NECK_Z));
    mat4 r = mat4_mul(mat4_rot_z(rot[0]), mat4_mul(mat4_rot_x(-rot[1]), mat4_rot_y(rot[2])));
    return hf_about(neck, r, v3(pos[0], pos[1], pos[2]));
}

void mf_head_pose(MfHead* h, const MfMotion* mo, double t, float* truth_bones, float* truth_ctrl) {
    Scene* s = h->s;
    Armature* a = object_armature(s, &s->objects[h->arm]);
    float v[MF_ARKIT], extra[MF_EXTRA_KEYS], hr[3], hp[3];
    mf_motion_at(mo, t, v, extra, hr, hp);
    mat4 M = hf_head_motion(h, hr, hp);
    // relative to the armature: rest heads are world (the armature at the origin), G in head local -> about the center
    mat4 G[HB_COUNT];
    hf_bone_motion(v, h->rig, G);
    mat4 toW = mat4_translate(h->center), toL = mat4_translate(v3_scale(h->center, -1.0f));
    if (a) {
        if (h->rig == MF_RIG_CONTROLS) {
            for (int b = 0; b < a->bone_count; b++) a->bones[b].loc = v3(0, 0, 0), quat_identity(a->bones[b].quat);
            armature_set_pose_matrix(a, h->bone[HB_HEAD], mat4_mul(M, a->bones[h->bone[HB_HEAD]].rest));
            float c[HC_COUNT * 2];
            hf_controls_from(v, c);
            for (int i = 0; i < HC_COUNT; i++) {
                int b = h->ctrl_bone[i];
                if (b < 0) continue;
                a->bones[b].loc = v3(0, 0, 0);
                // the control's local axes are the armature's (bones along +Y): x -> X, y -> Z
                a->bones[b].loc = v3(c[i * 2] * HC_RANGE, 0, c[i * 2 + 1] * HC_RANGE);
            }
            if (truth_ctrl) memcpy(truth_ctrl, c, sizeof c);
        } else {
            for (int b = 0; b < HB_COUNT; b++) {
                if (h->bone[b] < 0) continue;
                mat4 Gw = b == HB_HEAD ? mat4_identity() : mat4_mul(toW, mat4_mul(G[b], toL));
                armature_set_pose_matrix(a, h->bone[b], mat4_mul(M, mat4_mul(Gw, a->bones[h->bone[b]].rest)));
                armature_update(a);
            }
        }
    }
    // keys
    for (int mi = 0; mi < h->mesh_count; mi++) {
        if (h->mesh[mi] < 0) continue;
        Mesh* m = &s->meshes[s->objects[h->mesh[mi]].mesh];
        if (!m->sk) continue;
        for (int k = 1; k < m->sk->count; k++) {
            const char* n = m->sk->keys[k].name;
            int ai = face_arkit_find(n);
            float x = ai >= 0 ? v[ai] : 0.0f;
            for (int e = 0; e < MF_EXTRA_KEYS; e++)
                if (strcmp(n, k_extra[e]) == 0) x = extra[e];
            if (h->rig != MF_RIG_CONTROLS) shapekey_set_value(m, k, x);
        }
    }
    scene_update_world(s);
    scene_evaluate(s, 0);
    if (truth_bones && a) {
        int n = 0;
        for (int b = 0; b < HB_COUNT; b++) {
            if (h->bone[b] < 0) continue;
            mat4 P = a->bones[h->bone[b]].pose;
            float* o = &truth_bones[n++ * MB_FBONE_FLOATS];
            o[0] = P.m[12], o[1] = P.m[13], o[2] = P.m[14];
            P.m[12] = P.m[13] = P.m[14] = 0.0f;
            quat_from_mat4(P, &o[3]);
            quat_normalize(&o[3]);
        }
    }
}

void mf_head_rest(MfHead* h) {
    Scene* s = h->s;
    Armature* a = object_armature(s, &s->objects[h->arm]);
    for (int b = 0; a && b < a->bone_count; b++) a->bones[b].loc = v3(0, 0, 0), quat_identity(a->bones[b].quat);
    for (int mi = 0; mi < h->mesh_count; mi++)
        if (h->mesh[mi] >= 0) shapekeys_clear_values(&s->meshes[s->objects[h->mesh[mi]].mesh]);
    scene_update_world(s);
    scene_evaluate(s, 0);
}

void mf_head_camera(MfHead* h, double t, bool wide, int w, int h_px, RenderCamera* out) {
    (void)t;
    Scene* s = h->s;
    Object* c = &s->objects[h->cam];
    vec3 target = v3_add(h->center, v3(0, -0.06f, -0.018f)), pos;
    if (wide) pos = v3_add(target, v3(0.28f, -1.55f, -0.12f)), c->cam_lens_mm = 35.0f;
    else pos = v3_add(target, v3(0.015f, -0.40f, 0.012f)), c->cam_lens_mm = 50.0f;
    c->loc = pos;
    c->rot = hf_look_euler(pos, target);
    scene_update_world(s);
    render_camera_from_scene(s, h->cam, w, h_px, out);
}

void mf_synth_defaults(MfSynthSettings* o, int rig, bool small) {
    memset(o, 0, sizeof *o);
    o->rig = rig;
    o->motion.neutral_s = small ? 0.7 : 1.2;
    o->motion.rom_s = small ? 0.32 * HF_ROM_COUNT : 0.42 * HF_ROM_COUNT;
    o->motion.perf_s = small ? 4.5 : 8.5;
    o->motion.seed = 7u;
    o->fps = 30.0;
    o->size = 320;
    o->wide_w = 640, o->wide_h = 360;
    o->samples = small ? 8 : 16;
    o->bounces = 3;
    o->sync_offset = 0.377;
    o->sync_scale = 1.0002;
}

void mf_truth_free(MfTruth* t) {
    free(t->arkit), free(t->extra), free(t->bones), free(t->ctrl), free(t->cam), free(t->rgba), free(t->keys);
    memset(t, 0, sizeof *t);
}

Scene* mf_scene_new(void) { return calloc(1, sizeof(Scene)); }
void mf_scene_free(Scene* s) {
    if (!s) return;
    scene_clear(s);
    free(s);
}
size_t mf_scene_size(void) { return sizeof(Scene); }

bool mf_render_cpu(const Scene* s, const RenderCamera* rc, uint8_t* rgba, char* err, size_t err_cap) {
    RenderJob* job = render_start_ex(s, rc, s->render.samples, 0, err, err_cap);
    if (!job) return false;
    RenderStatus st;
    for (;;) {
        render_get_status(job, &st);
        if (st.finished) break;
        double t0 = tl_time_seconds();
        while (tl_time_seconds() - t0 < 0.002) tl_yield();
    }
    ColorView cv = render_color_view(&s->render);
    render_resolve(job, &cv, rgba);
    render_free(job);
    return true;
}

bool mf_synth_generate(const MfSynthSettings* o, MfTruth* tr, const char* video_path,
                       void (*progress)(void* user, int done, int total), void* user, char* err, size_t cap) {
    memset(tr, 0, sizeof *tr);
    Scene* s = calloc(1, sizeof(Scene));
    if (!s) return snprintf(err, cap, "sem memória"), false;
    MfHead h;
    if (!mf_head_build(s, o->rig, &h, err, cap)) {
        scene_clear(s);
        free(s);
        return false;
    }
    s->render.samples = o->samples;
    s->render.max_bounces = o->bounces;
    int w = o->wide ? o->wide_w : o->size, hh = o->wide ? o->wide_h : o->size;
    double dur = mf_motion_duration(&o->motion);
    int n = (int)floor((dur - o->sync_offset) / o->sync_scale * o->fps + 1e-9) + 1;
    if (n < 1) n = 1;
    tr->rig = o->rig, tr->frames = n, tr->fps = o->fps, tr->sync_offset = o->sync_offset, tr->sync_scale = o->sync_scale;
    tr->width = w, tr->height = hh, tr->eye_span = h.eye_span;
    Armature* a = object_armature(s, &s->objects[h.arm]);
    for (int b = 0; b < HB_COUNT; b++)
        if (h.bone[b] >= 0) snprintf(tr->bone_name[tr->bone_count++], MB_NAME_LEN, "%s", k_hb_name[b]);
    tr->ctrl_count = o->rig == MF_RIG_CONTROLS ? HC_COUNT * 2 : 0;
    for (int i = 0; i < tr->ctrl_count; i++) snprintf(tr->ctrl_name[i], MB_NAME_LEN, "%s.%c", k_hc[i / 2].name, i % 2 ? 'y' : 'x');
    tr->arkit = malloc((size_t)n * MF_ARKIT * sizeof(float));
    tr->extra = malloc((size_t)n * MF_EXTRA_KEYS * sizeof(float));
    tr->bones = malloc((size_t)n * (tr->bone_count ? tr->bone_count : 1) * MB_FBONE_FLOATS * sizeof(float));
    tr->ctrl = malloc((size_t)n * (tr->ctrl_count ? tr->ctrl_count : 1) * sizeof(float));
    tr->cam = malloc((size_t)n * MB_CAM_FLOATS * sizeof(float));
    Mesh* hm = &s->meshes[s->objects[h.mesh[0]].mesh];
    tr->key_count = hm->sk ? hm->sk->count - 1 : 0;
    if (tr->key_count > MF_MAX_KEYS) tr->key_count = MF_MAX_KEYS;
    for (int k = 0; k < tr->key_count; k++) snprintf(tr->key_name[k], sizeof tr->key_name[k], "%s", hm->sk->keys[k + 1].name);
    tr->keys = malloc((size_t)n * (tr->key_count ? tr->key_count : 1) * sizeof(float));
    tr->rgba = malloc((size_t)n * w * hh * 4);
    bool ok = tr->arkit && tr->extra && tr->bones && tr->ctrl && tr->cam && tr->rgba && tr->keys && a;
    if (!ok) snprintf(err, cap, "sem memória");
    VideoWriter* vw = NULL;
    char verr[256] = "";
    if (ok && video_path && video_path[0]) {
        OutputSettings os;
        output_settings_default(&os);
        os.video_quality = VQ_HIGH;
        os.video_gop = 30;
        const char* why = NULL;
        if (video_backend(os.video_container, os.video_codec, &why) == VBACK_NONE) os.video_container = VID_AVI, os.video_codec = VCODEC_MJPEG;
        vw = video_open_av(video_path, &os, w, hh, o->fps, NULL, verr, sizeof verr);
    }
    for (int f = 0; ok && f < n; f++) {
        double t = o->sync_offset + o->sync_scale * (f / o->fps);
        float hr[3], hp[3];
        mf_motion_at(&o->motion, t, &tr->arkit[(size_t)f * MF_ARKIT], &tr->extra[(size_t)f * MF_EXTRA_KEYS], hr, hp);
        mf_head_pose(&h, &o->motion, t, &tr->bones[(size_t)f * tr->bone_count * MB_FBONE_FLOATS],
                     tr->ctrl_count ? &tr->ctrl[(size_t)f * tr->ctrl_count] : NULL);
        for (int k = 0; k < tr->key_count; k++) tr->keys[(size_t)f * tr->key_count + k] = hm->sk->keys[k + 1].value;
        RenderCamera rc;
        mf_head_camera(&h, t, o->wide, w, hh, &rc);
        float* cr = &tr->cam[(size_t)f * MB_CAM_FLOATS];
        cr[0] = rc.pos.x, cr[1] = rc.pos.y, cr[2] = rc.pos.z, cr[3] = rc.fwd.x, cr[4] = rc.fwd.y, cr[5] = rc.fwd.z;
        cr[6] = rc.right.x, cr[7] = rc.right.y, cr[8] = rc.right.z, cr[9] = rc.up.x, cr[10] = rc.up.y, cr[11] = rc.up.z;
        cr[12] = rc.half_w, cr[13] = rc.half_h;
        uint8_t* px = &tr->rgba[(size_t)f * w * hh * 4];
        if (!(o->render ? o->render(o->render_user, s, &rc, px, err, cap) : mf_render_cpu(s, &rc, px, err, cap))) {
            ok = false;
            break;
        }
        if (vw && !video_write_frame(vw, px, verr, sizeof verr)) video_close(vw, verr, sizeof verr), vw = NULL;
        if (progress) progress(user, f + 1, n);
    }
    if (vw) video_close(vw, verr, sizeof verr);
    scene_clear(s);
    free(s);
    if (!ok) mf_truth_free(tr);
    return ok;
}

// --- The head's points as the face network names them (the tests without the networks) ------------------------------
// The points the tracker reads by index sit where MediaPipe puts them on a face (eye corners, lids, irises, the
// forehead, the chin, the mouth, the nose's bridge, the face's outline above the mouth); the others spread over the
// face. World, at rest (bind them to the surface: mf_char_bind_points).
static vec3 hf_front_point(float x, float z) {
    float e = 1.0f - (x / 0.077f) * (x / 0.077f) - (z / 0.118f) * (z / 0.118f);
    float ey = -0.097f * sqrtf(fmaxf(e, 0.0f));
    return v3(x, hf_front_y(x, z, ey), z);
}
static vec3 hf_eye_dir_point(float s, float a, float b, float r) {
    vec3 e = hf_eye_center(s);
    vec3 d = v3_norm(v3(s * sinf(a) * cosf(b), -cosf(a) * cosf(b), sinf(b)));
    return v3_add(e, v3_scale(d, r));
}

int mf_head_landmarks(const MfHead* h, vec3* out, bool* use) {
    for (int i = 0; i < MF_LM; i++) use[i] = false;
    // the outline above the mouth: the subject's left (+X) then the right, from the forehead down
    static const int oval_l[] = { 338, 299, 332, 333, 251, 389, 264, 454, 323 };
    static const int oval_r[] = { 109, 69, 103, 104, 21, 162, 34, 234, 93 };
    static const float oval[][2] = { { 0.020f, 0.074f }, { 0.035f, 0.069f }, { 0.047f, 0.061f }, { 0.057f, 0.050f }, { 0.064f, 0.036f },
                                     { 0.068f, 0.020f }, { 0.070f, 0.003f }, { 0.070f, -0.014f }, { 0.068f, -0.032f } };
    for (int k = 0; k < 9; k++) {
        out[oval_l[k]] = hf_front_point(oval[k][0], oval[k][1]), use[oval_l[k]] = true;
        out[oval_r[k]] = hf_front_point(-oval[k][0], oval[k][1]), use[oval_r[k]] = true;
    }
    static const struct { int i; float x, z; } fixed[] = {
        { 10, 0, 0.077f }, { 151, 0, 0.062f }, { 108, -0.02f, 0.063f }, { 337, 0.02f, 0.063f }, { 168, 0, 0.012f }, { 6, 0, 0.002f },
        { 197, 0, -0.008f }, { 195, 0, -0.016f }, { 5, 0, -0.024f }, { 4, 0, -0.030f }, { 1, 0, -0.033f }, { 152, 0, -0.107f },
        { 0, 0, HF_MOUTH_Z + 0.0065f }, { 17, 0, HF_MOUTH_Z - 0.0085f }, { 13, 0, HF_MOUTH_Z + 0.0019f }, { 14, 0, HF_MOUTH_Z - 0.0019f },
        { 61, -0.025f, HF_MOUTH_Z }, { 291, 0.025f, HF_MOUTH_Z }, { 78, -0.019f, HF_MOUTH_Z }, { 308, 0.019f, HF_MOUTH_Z },
        // the stable points inside the face (mocap_face.c): forehead, nose sides, cheekbones under the eyes, temples
        { 67, -0.022f, 0.072f }, { 297, 0.022f, 0.072f }, { 54, -0.045f, 0.060f }, { 284, 0.045f, 0.060f },
        { 129, -0.012f, -0.026f }, { 358, 0.012f, -0.026f }, { 198, -0.009f, -0.014f }, { 420, 0.009f, -0.014f },
        { 117, -0.040f, -0.008f }, { 346, 0.040f, -0.008f }, { 119, -0.032f, -0.010f }, { 348, 0.032f, -0.010f },
        { 121, -0.022f, -0.008f }, { 350, 0.022f, -0.008f }, { 143, -0.050f, -0.001f }, { 372, 0.050f, -0.001f },
        { 127, -0.066f, 0.004f }, { 356, 0.066f, 0.004f },
    };
    for (size_t k = 0; k < sizeof fixed / sizeof fixed[0]; k++) out[fixed[k].i] = hf_front_point(fixed[k].x, fixed[k].z), use[fixed[k].i] = true;
    // the eyes (0: the subject's right, at -X): corners on the lid, the lids just past their margins, the irises
    static const int corner_out[2] = { 33, 263 }, corner_in[2] = { 133, 362 };
    static const int lid_up[2][3] = { { 160, 159, 158 }, { 387, 386, 385 } }, lid_dn[2][3] = { { 144, 145, 153 }, { 373, 374, 380 } };
    for (int e = 0; e < 2; e++) {
        float s = e == 0 ? -1.0f : 1.0f;
        out[corner_out[e]] = hf_eye_dir_point(s, HF_EYE_AMAX * 1.06f, 0.0f, HF_LID_R), use[corner_out[e]] = true;
        out[corner_in[e]] = hf_eye_dir_point(s, -HF_EYE_AMAX * 1.06f, 0.0f, HF_LID_R), use[corner_in[e]] = true;
        for (int k = 0; k < 3; k++) {
            float a = (k - 1) * 0.45f * HF_EYE_AMAX;
            out[lid_up[e][k]] = hf_eye_dir_point(s, a, hf_margin(a, true) + 0.05f, HF_LID_R), use[lid_up[e][k]] = true;
            out[lid_dn[e][k]] = hf_eye_dir_point(s, a, hf_margin(a, false) - 0.05f, HF_LID_R), use[lid_dn[e][k]] = true;
        }
        int ic = e == 0 ? 468 : 473;
        out[ic] = hf_eye_dir_point(s, 0.0f, 0.0f, HF_EYE_R), use[ic] = true;
        for (int k = 0; k < 4; k++) {
            float a = k == 0 ? 0.42f : (k == 2 ? -0.42f : 0.0f), b = k == 1 ? 0.42f : (k == 3 ? -0.42f : 0.0f);
            out[ic + 1 + k] = hf_eye_dir_point(s, a, b, HF_EYE_R), use[ic + 1 + k] = true;
        }
    }
    // the rest over the face (Halton points inside the face's oval, not in the openings)
    int n = 0;
    for (int i = 0, k = 1; i < MF_LM && k < 20000; i++) {
        if (use[i]) continue;
        for (; k < 20000; k++) {
            float hx = 0.0f, hz = 0.0f, f = 0.5f;
            for (int q = k; q; q /= 2, f *= 0.5f) hx += f * (q % 2);
            f = 1.0f / 3.0f;
            for (int q = k; q; q /= 3, f /= 3.0f) hz += f * (q % 3);
            float x = -0.066f + 0.132f * hx, z = -0.105f + 0.180f * hz;
            if ((x / 0.068f) * (x / 0.068f) + ((z + 0.015f) / 0.092f) * ((z + 0.015f) / 0.092f) > 1.0f) continue;
            if (fabsf(z - HF_MOUTH_Z) < 0.003f && fabsf(x) < 0.026f) continue;
            if (fabsf(fabsf(x) - HF_EYE_X) < 0.013f && fabsf(z - HF_EYE_Z) < 0.007f) continue;
            out[i] = hf_front_point(x, z), use[i] = true, n++;
            k++;
            break;
        }
    }
    for (int i = 0; i < MF_LM; i++)
        if (use[i]) out[i] = v3_add(out[i], h->center);
    int count = 0;
    for (int i = 0; i < MF_LM; i++) count += use[i];
    (void)n;
    return count;
}
