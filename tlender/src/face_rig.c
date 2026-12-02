// Facial rigging tools (face_rig.h).
#include "face_rig.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autorig.h"
#include "i18n.h"
#include "retopo.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

static bool face_type(int t) { return t >= RMOD_JAW && t <= RMOD_TONGUE; }

static vec3 mirror_x(vec3 p) { return v3(-p.x, p.y, p.z); }

// The end of a bone's connected chain (its last tail).
static int chain_end(const Armature* a, int b) {
    for (int guard = 0; b >= 0 && guard < a->bone_count; guard++) {
        int next = -1, count = 0;
        for (int c = 0; c < a->bone_count; c++)
            if (a->bones[c].parent == b && a->bones[c].connected) {
                next = c;
                count++;
            }
        if (count != 1) break;
        b = next;
    }
    return b;
}

static bool bone_head(const Armature* a, const char* name, vec3* out) {
    int b = armature_find_bone(a, name);
    if (b < 0) return false;
    *out = a->bones[b].head;
    return true;
}

static bool chain_tail(const Armature* a, const char* name, vec3* out) {
    int b = armature_find_bone(a, name);
    if (b < 0) return false;
    *out = a->bones[chain_end(a, b)].tail;
    return true;
}

// ---------------------------------------------------------------------------
// Landmarks
// ---------------------------------------------------------------------------

const char* face_landmark_name(int i) {
    static const char* n[FL_COUNT] = { N_("Queixo"),           N_("Articulação da mandíbula"), N_("Lábio de cima"),
                                       N_("Lábio de baixo"),   N_("Canto da boca"),           N_("Ponta do nariz"),
                                       N_("Ponte do nariz"),   N_("Centro do olho"),          N_("Canto interno do olho"),
                                       N_("Canto externo do olho"), N_("Início da sobrancelha"), N_("Fim da sobrancelha"),
                                       N_("Bochecha") };
    return i >= 0 && i < FL_COUNT ? n[i] : "";
}

const char* face_landmark_hint(int i) {
    static const char* h[FL_COUNT] = {
        N_("a frente do queixo, no meio"),
        N_("o pivô da mandíbula: logo abaixo da orelha, no meio (a profundidade vem do clique)"),
        N_("o meio do lábio de cima, na borda"),
        N_("o meio do lábio de baixo, na borda"),
        N_("o canto esquerdo da boca (o direito é espelhado)"),
        N_("a ponta do nariz"),
        N_("a ponte do nariz, entre os olhos"),
        N_("a pálpebra sobre a pupila do olho esquerdo"),
        N_("o canto interno do olho esquerdo"),
        N_("o canto externo do olho esquerdo"),
        N_("o começo da sobrancelha esquerda, perto do nariz"),
        N_("o fim da sobrancelha esquerda"),
        N_("o ponto mais alto da maçã do rosto esquerda"),
    };
    return i >= 0 && i < FL_COUNT ? h[i] : "";
}

bool face_landmark_center(int i) {
    return i == FL_CHIN || i == FL_JAW_HINGE || i == FL_LIP_TOP || i == FL_LIP_BOTTOM || i == FL_NOSE_TIP ||
           i == FL_NOSE_BRIDGE;
}

bool face_landmarks_from_guides(const Armature* a, vec3 lm[FL_COUNT]) {
    bool ok = true;
    vec3 jh, jt;
    int jaw = armature_find_bone(a, "jaw");
    if (jaw >= 0) {
        jh = a->bones[jaw].head;
        jt = a->bones[jaw].tail;
    } else {
        ok = false;
        jh = jt = v3(0, 0, 0);
    }
    lm[FL_CHIN] = jt;
    lm[FL_JAW_HINGE] = jh;
    ok &= bone_head(a, "lip.T.L", &lm[FL_LIP_TOP]);
    ok &= bone_head(a, "lip.B.L", &lm[FL_LIP_BOTTOM]);
    ok &= chain_tail(a, "lip.T.L", &lm[FL_MOUTH_CORNER]);
    ok &= chain_tail(a, "nose", &lm[FL_NOSE_TIP]);
    ok &= bone_head(a, "nose", &lm[FL_NOSE_BRIDGE]);
    ok &= bone_head(a, "eye.L", &lm[FL_EYE_CENTER]);
    ok &= bone_head(a, "lid.T.L", &lm[FL_EYE_INNER]);
    ok &= chain_tail(a, "lid.T.L", &lm[FL_EYE_OUTER]);
    ok &= bone_head(a, "brow.L", &lm[FL_BROW_INNER]);
    ok &= chain_tail(a, "brow.L", &lm[FL_BROW_OUTER]);
    ok &= bone_head(a, "cheek.L", &lm[FL_CHEEK]);
    lm[FL_LIP_TOP].x = lm[FL_LIP_BOTTOM].x = 0.0f;
    return ok;
}

vec3 face_eye_center_from_surface(vec3 surface, vec3 view, vec3 inner, vec3 outer) {
    float r = 0.5f * v3_len(v3_sub(outer, inner)) * 0.95f;
    vec3 d = v3_len(view) > 1e-9f ? v3_norm(view) : v3(0, 1, 0);
    return v3_add(surface, v3_scale(d, r));
}

// The face guide bones: every bone of a face module (its chain and the extra chains) and the lids' eyes.
static int face_bones(const Armature* a, uint8_t* mark) {
    int n = 0;
    memset(mark, 0, (size_t)a->bone_count);
    for (int b = 0; b < a->bone_count; b++) {
        const RigModule* m = &a->bones[b].rigmod;
        if (!face_type(m->type)) continue;
        int ch[64];
        int c = autorig_module_chain(a, b, ch, 64);
        c += autorig_module_extra(a, b, ch + c, 64 - c);
        for (int k = 0; k < c; k++) mark[ch[k]] = 1;
        if (m->type == RMOD_EYELID) {
            int e = armature_find_bone(a, m->target);
            if (e >= 0) mark[e] = 1;
        }
    }
    for (int b = 0; b < a->bone_count; b++) n += mark[b];
    return n;
}

// Solves the n x n system A x = b in place (Gaussian elimination, partial pivoting). False when singular.
static bool solve(double* A, double* b, int n) {
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(A[r * n + c]) > fabs(A[p * n + c])) p = r;
        if (fabs(A[p * n + c]) < 1e-14) return false;
        if (p != c) {
            for (int k = 0; k < n; k++) {
                double t = A[c * n + k];
                A[c * n + k] = A[p * n + k];
                A[p * n + k] = t;
            }
            double t = b[c];
            b[c] = b[p];
            b[p] = t;
        }
        for (int r = c + 1; r < n; r++) {
            double f = A[r * n + c] / A[c * n + c];
            for (int k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int c = n - 1; c >= 0; c--) {
        double s = b[c];
        for (int k = c + 1; k < n; k++) s -= A[c * n + k] * b[k];
        b[c] = s / A[c * n + c];
    }
    return true;
}

#define WARP_MAX (FL_COUNT * 2)
typedef struct Warp {
    double A[3][4];          // the affine part
    vec3 src[WARP_MAX];
    double w[WARP_MAX][3];   // the RBF weights
    int n;
    double sigma;
} Warp;

static double kernel(const Warp* W, double d) { return exp(-(d * d) / (W->sigma * W->sigma)); }

static vec3 warp_point(const Warp* W, vec3 p) {
    double x[4] = { p.x, p.y, p.z, 1.0 }, o[3];
    for (int c = 0; c < 3; c++) o[c] = W->A[c][0] * x[0] + W->A[c][1] * x[1] + W->A[c][2] * x[2] + W->A[c][3];
    for (int i = 0; i < W->n; i++) {
        double k = kernel(W, v3_len(v3_sub(p, W->src[i])));
        for (int c = 0; c < 3; c++) o[c] += W->w[i][c] * k;
    }
    return v3((float)o[0], (float)o[1], (float)o[2]);
}

static bool warp_build(Warp* W, const vec3* src, const vec3* dst, int n) {
    memset(W, 0, sizeof *W);
    double M[16] = { 0 }, B[3][4] = { { 0 } };
    for (int i = 0; i < n; i++) {
        double t[4] = { src[i].x, src[i].y, src[i].z, 1.0 }, u[3] = { dst[i].x, dst[i].y, dst[i].z };
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) M[r * 4 + c] += t[r] * t[c];
            for (int c = 0; c < 3; c++) B[c][r] += t[r] * u[c];
        }
    }
    for (int r = 0; r < 4; r++) M[r * 4 + r] += 1e-12; // a flat set of markers stays solvable
    for (int c = 0; c < 3; c++) {
        double Mc[16], bc[4];
        memcpy(Mc, M, sizeof Mc);
        memcpy(bc, B[c], sizeof bc);
        if (!solve(Mc, bc, 4)) return false;
        for (int k = 0; k < 4; k++) W->A[c][k] = bc[k];
    }
    double size = 0.0;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) size = fmax(size, v3_len(v3_sub(src[i], src[j])));
    W->sigma = size > 1e-6 ? 0.35 * size : 1.0;
    W->n = n;
    memcpy(W->src, src, sizeof *src * (size_t)n);
    // RBF: the residuals of the affine fit, exact at the markers
    double* K = malloc(sizeof *K * (size_t)(n * n));
    double* r = malloc(sizeof *r * (size_t)n);
    if (!K || !r) {
        free(K);
        free(r);
        return true; // the affine part alone
    }
    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < n; i++) {
            W->w[i][c] = 0.0;
            for (int j = 0; j < n; j++) K[i * n + j] = kernel(W, v3_len(v3_sub(src[i], src[j]))) + (i == j ? 1e-9 : 0.0);
            double t[4] = { src[i].x, src[i].y, src[i].z, 1.0 };
            double a = W->A[c][0] * t[0] + W->A[c][1] * t[1] + W->A[c][2] * t[2] + W->A[c][3];
            r[i] = (c == 0 ? dst[i].x : c == 1 ? dst[i].y : dst[i].z) - a;
        }
        if (solve(K, r, n))
            for (int i = 0; i < n; i++) W->w[i][c] = r[i];
    }
    free(K);
    free(r);
    return true;
}

static bool name_center(const char* name) {
    size_t l = strlen(name);
    return !(l > 2 && (name[l - 2] == '.' || name[l - 2] == '_') && (name[l - 1] == 'L' || name[l - 1] == 'R'));
}

static bool name_right(const char* name) {
    size_t l = strlen(name);
    return l > 2 && (name[l - 2] == '.' || name[l - 2] == '_') && name[l - 1] == 'R';
}

// The right face bones become the mirror of the left ones; connected heads follow their parents' tails.
static void mirror_face_bones(Armature* a, const uint8_t* mark) {
    for (int b = 0; b < a->bone_count; b++) {
        if (!mark[b] || !name_right(a->bones[b].name)) continue;
        char ln[TL_BONE_NAME_LEN];
        bone_mirror_name(a->bones[b].name, ln, sizeof ln);
        int l = armature_find_bone(a, ln);
        if (l < 0) continue;
        a->bones[b].head = mirror_x(a->bones[l].head);
        a->bones[b].tail = mirror_x(a->bones[l].tail);
        a->bones[b].roll = -a->bones[l].roll;
    }
    for (int b = 0; b < a->bone_count; b++)
        if (mark[b] && a->bones[b].connected && a->bones[b].parent >= 0) a->bones[b].head = a->bones[a->bones[b].parent].tail;
}

int face_fit_guides(Armature* a, const vec3 lm[FL_COUNT]) {
    vec3 tpl[FL_COUNT];
    if (!face_landmarks_from_guides(a, tpl)) return 0;
    vec3 src[WARP_MAX], dst[WARP_MAX];
    int n = 0;
    for (int i = 0; i < FL_COUNT; i++) {
        vec3 s = tpl[i], d = lm[i];
        if (face_landmark_center(i)) { // on the middle line
            s.x = d.x = 0.0f;
            src[n] = s;
            dst[n++] = d;
        } else {
            src[n] = s;
            dst[n++] = d;
            src[n] = mirror_x(s);
            dst[n++] = mirror_x(d);
        }
    }
    Warp W;
    if (!warp_build(&W, src, dst, n)) return 0;
    uint8_t* mark = malloc((size_t)a->bone_count + 1);
    if (!mark) return 0;
    face_bones(a, mark);
    // the eye's place before (lids are put back on its sphere)
    int eye = armature_find_bone(a, "eye.L");
    vec3 e0 = eye >= 0 ? a->bones[eye].head : tpl[FL_EYE_CENTER];
    float r0 = v3_len(v3_sub(tpl[FL_EYE_INNER], e0)), r1 = v3_len(v3_sub(lm[FL_EYE_INNER], lm[FL_EYE_CENTER]));
    int moved = 0;
    for (int b = 0; b < a->bone_count; b++) {
        if (!mark[b] || name_right(a->bones[b].name)) continue;
        Bone* x = &a->bones[b];
        vec3 dir = v3_sub(x->tail, x->head);
        float len = v3_len(dir);
        bool is_eye = strncmp(x->name, "eye.", 4) == 0;
        vec3 h = warp_point(&W, x->head), t = is_eye ? h : warp_point(&W, x->tail);
        if (is_eye) { // the eye keeps its forward direction, scaled with the face
            float s = r0 > 1e-9f ? r1 / r0 : 1.0f;
            t = v3_add(h, v3_scale(dir, s));
            (void)len;
        }
        bool lid = strncmp(x->name, "lid.", 4) == 0;
        if (lid && r0 > 1e-9f) { // back on the eye's sphere, the radius scaled by the corners
            float rr = v3_len(v3_sub(x->head, e0)) / r0 * r1;
            vec3 dh = v3_sub(h, lm[FL_EYE_CENTER]), dt = v3_sub(t, lm[FL_EYE_CENTER]);
            float rt = v3_len(v3_sub(x->tail, e0)) / r0 * r1;
            if (v3_len(dh) > 1e-9f) h = v3_add(lm[FL_EYE_CENTER], v3_scale(v3_norm(dh), rr));
            if (v3_len(dt) > 1e-9f) t = v3_add(lm[FL_EYE_CENTER], v3_scale(v3_norm(dt), rt));
        }
        if (name_center(x->name)) h.x = t.x = 0.0f;
        if (v3_len(v3_sub(t, h)) < 1e-6f) t = v3_add(h, v3(0, -1e-3f, 0));
        x->head = h;
        x->tail = t;
        moved++;
    }
    mirror_face_bones(a, mark);
    for (int b = 0; b < a->bone_count; b++) // the left ones too (connected heads)
        if (mark[b] && a->bones[b].connected && a->bones[b].parent >= 0) a->bones[b].head = a->bones[a->bones[b].parent].tail;
    mirror_face_bones(a, mark);
    free(mark);
    a->revision++;
    armature_update(a);
    return moved;
}

int face_snap_guides(Armature* a, mat4 meta_world, const Mesh* mesh, mat4 mesh_world, float max_dist) {
    if (!mesh || mesh->vert_count == 0) return 0;
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    if (!retopo_surface_build(&surf, mesh, mesh_world)) return 0;
    mat4 inv;
    if (!mat4_inverse(meta_world, &inv)) inv = mat4_identity();
    uint8_t* mark = malloc((size_t)a->bone_count + 1);
    if (!mark) {
        retopo_surface_free(&surf);
        return 0;
    }
    face_bones(a, mark);
    int moved = 0;
    static const char* skin[] = { "lip.", "brow", "cheek", "nose" };
    for (int b = 0; b < a->bone_count; b++) {
        Bone* x = &a->bones[b];
        if (!mark[b] || name_right(x->name)) continue;
        bool ok = false;
        for (int k = 0; k < 4 && !ok; k++) ok = strncmp(x->name, skin[k], strlen(skin[k])) == 0;
        if (!ok) continue;
        for (int end = 0; end < 2; end++) {
            if (end == 0 && x->connected) continue; // the parent's tail moves it
            vec3 p = end == 0 ? x->head : x->tail, hit, nrm;
            uint32_t tri;
            if (!retopo_surface_nearest(&surf, mat4_mul_point(meta_world, p), max_dist, &hit, &nrm, &tri)) continue;
            vec3 q = mat4_mul_point(inv, hit);
            if (name_center(x->name)) q.x = 0.0f;
            if (end == 0) x->head = q;
            else x->tail = q;
            moved++;
        }
    }
    for (int b = 0; b < a->bone_count; b++)
        if (mark[b] && a->bones[b].connected && a->bones[b].parent >= 0) a->bones[b].head = a->bones[a->bones[b].parent].tail;
    mirror_face_bones(a, mark);
    free(mark);
    retopo_surface_free(&surf);
    a->revision++;
    armature_update(a);
    return moved;
}

// ---------------------------------------------------------------------------
// ARKit poses
// ---------------------------------------------------------------------------

static const char* const k_arkit[FACE_ARKIT_COUNT] = {
    "eyeBlinkLeft",      "eyeLookDownLeft",   "eyeLookInLeft",       "eyeLookOutLeft",      "eyeLookUpLeft",
    "eyeSquintLeft",     "eyeWideLeft",       "eyeBlinkRight",       "eyeLookDownRight",    "eyeLookInRight",
    "eyeLookOutRight",   "eyeLookUpRight",    "eyeSquintRight",      "eyeWideRight",        "jawForward",
    "jawLeft",           "jawRight",          "jawOpen",             "mouthClose",          "mouthFunnel",
    "mouthPucker",       "mouthLeft",         "mouthRight",          "mouthSmileLeft",      "mouthSmileRight",
    "mouthFrownLeft",    "mouthFrownRight",   "mouthDimpleLeft",     "mouthDimpleRight",    "mouthStretchLeft",
    "mouthStretchRight", "mouthRollLower",    "mouthRollUpper",      "mouthShrugLower",     "mouthShrugUpper",
    "mouthPressLeft",    "mouthPressRight",   "mouthLowerDownLeft",  "mouthLowerDownRight", "mouthUpperUpLeft",
    "mouthUpperUpRight", "browDownLeft",      "browDownRight",       "browInnerUp",         "browOuterUpLeft",
    "browOuterUpRight",  "cheekPuff",         "cheekSquintLeft",     "cheekSquintRight",    "noseSneerLeft",
    "noseSneerRight",    "tongueOut",
};

const char* face_arkit_name(int i) { return i >= 0 && i < FACE_ARKIT_COUNT ? k_arkit[i] : ""; }

int face_arkit_find(const char* name) {
    for (int i = 0; name && i < FACE_ARKIT_COUNT; i++)
        if (strcmp(k_arkit[i], name) == 0) return i;
    return -1;
}

typedef enum PoseOpKind { PO_MOVE = 0, PO_ROT, PO_PROP } PoseOpKind;
typedef struct PoseOp {
    const char* bone;
    uint8_t kind;
    float v[4];       // MOVE: armature-space offset in face units; ROT: armature-space axis and the angle (radians)
    const char* prop; // PROP: its name (v[0] the value)
} PoseOp;
typedef struct PoseDef {
    const char* name; // the left / center pose (Right ones are mirrored from Left)
    PoseOp ops[6];
    int count;
} PoseDef;

#define MV(b, x, y, z) { b, PO_MOVE, { x, y, z, 0 }, NULL }
#define RT(b, x, y, z, a) { b, PO_ROT, { x, y, z, a }, NULL }
#define PR(b, p, val) { b, PO_PROP, { val, 0, 0, 0 }, p }

// The poses, on the generated face controls (autorig_face.inc), in face units (~ the distance between the eyes); +X is
// the character's left, -Y the front, +Z up.
static const PoseDef k_poses[] = {
    { "eyeBlinkLeft", { PR("lid.T.L", "Blink", 1.0f) }, 1 },
    { "eyeLookDownLeft", { MV("eye_target.L", 0, 0, -2.4f) }, 1 },
    { "eyeLookInLeft", { MV("eye_target.L", -2.4f, 0, 0) }, 1 },
    { "eyeLookOutLeft", { MV("eye_target.L", 2.4f, 0, 0) }, 1 },
    { "eyeLookUpLeft", { MV("eye_target.L", 0, 0, 2.4f) }, 1 },
    { "eyeSquintLeft", { MV("lid.B.L", 0, 0, 0.10f), MV("cheek_master.L", 0, 0, 0.06f) }, 2 },
    { "eyeWideLeft", { MV("lid.T.L", 0, 0, 0.12f), MV("lid.B.L", 0, 0, -0.04f) }, 2 },
    { "jawForward", { MV("jaw", 0, -0.15f, 0) }, 1 },
    { "jawLeft", { RT("jaw", 0, 0, 1, 0.14f) }, 1 },
    { "jawOpen", { RT("jaw", 1, 0, 0, 0.35f) }, 1 },
    { "mouthClose", { RT("jaw", 1, 0, 0, 0.20f), PR("lips", "Sticky", 1.0f) }, 2 },
    { "mouthFunnel", { MV("lip_corner.L", -0.12f, -0.04f, 0), MV("lip_corner.R", 0.12f, -0.04f, 0), MV("lip.T", 0, -0.06f, 0.04f),
                       MV("lip.B", 0, -0.06f, -0.04f) }, 4 },
    { "mouthPucker", { MV("lip_corner.L", -0.2f, -0.05f, 0), MV("lip_corner.R", 0.2f, -0.05f, 0), MV("lip.T", 0, -0.09f, 0),
                       MV("lip.B", 0, -0.09f, 0) }, 4 },
    { "mouthLeft", { MV("lips", 0.15f, 0, 0) }, 1 },
    { "mouthSmileLeft", { MV("lip_corner.L", 0.08f, 0.02f, 0.10f), MV("cheek_master.L", 0, 0, 0.05f) }, 2 },
    { "mouthFrownLeft", { MV("lip_corner.L", 0, 0, -0.10f) }, 1 },
    { "mouthDimpleLeft", { MV("lip_corner.L", 0.05f, 0.05f, 0) }, 1 },
    { "mouthStretchLeft", { MV("lip_corner.L", 0.12f, 0, -0.04f) }, 1 },
    { "mouthRollLower", { MV("lip.B", 0, 0.05f, 0.03f) }, 1 },
    { "mouthRollUpper", { MV("lip.T", 0, 0.05f, -0.03f) }, 1 },
    { "mouthShrugLower", { MV("lip.B", 0, 0, 0.06f) }, 1 },
    { "mouthShrugUpper", { MV("lip.T", 0, 0, 0.05f) }, 1 },
    { "mouthPressLeft", { MV("lip.T.001.L", 0, 0, -0.03f), MV("lip.B.001.L", 0, 0, 0.03f) }, 2 },
    { "mouthLowerDownLeft", { MV("lip.B.001.L", 0, 0, -0.08f) }, 1 },
    { "mouthUpperUpLeft", { MV("lip.T.001.L", 0, 0, 0.08f) }, 1 },
    { "browDownLeft", { MV("brow_master.L", 0, 0, -0.10f), MV("brow.L", -0.02f, 0, -0.03f) }, 2 },
    { "browInnerUp", { MV("brow.L", 0, 0, 0.12f), MV("brow.R", 0, 0, 0.12f) }, 2 },
    { "browOuterUpLeft", { MV("brow_end.002.L", 0, 0, 0.12f), MV("brow.002.L", 0, 0, 0.06f) }, 2 },
    { "cheekPuff", { MV("cheek_master.L", 0.08f, -0.06f, 0), MV("cheek_master.R", -0.08f, -0.06f, 0) }, 2 },
    { "cheekSquintLeft", { MV("cheek_master.L", 0, 0, 0.08f), MV("lid.B.L", 0, 0, 0.05f) }, 2 },
    { "noseSneerLeft", { MV("nose.001", 0.02f, 0, 0.03f), MV("cheek.L", 0, 0, 0.06f) }, 2 },
    { "tongueOut", { MV("tongue", 0, -0.30f, 0) }, 1 },
};
#define POSE_COUNT ((int)(sizeof k_poses / sizeof k_poses[0]))

static mat4 rest_rot(const Bone* b) {
    mat4 r = b->rest;
    r.m[12] = r.m[13] = r.m[14] = 0.0f;
    return r;
}

static mat4 mat4_transpose3(mat4 m) {
    mat4 t = m;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t.m[i * 4 + j] = m.m[j * 4 + i];
    t.m[12] = t.m[13] = t.m[14] = 0.0f;
    return t;
}

// The bone's local location for an armature-space offset (its parents at rest).
static vec3 local_offset(const Bone* b, vec3 d) { return mat4_mul_dir(mat4_transpose3(rest_rot(b)), d); }

// Composes an armature-space rotation onto the bone's pose channel.
static void rotate_world(Bone* b, vec3 axis, float angle) {
    float q[4], ql[4], out[4];
    quat_from_axis_angle(v3_norm(axis), angle, q);
    mat4 R = rest_rot(b);
    mat4 l = mat4_mul(mat4_transpose3(R), mat4_mul(mat4_from_quat(q), R));
    quat_from_mat4(l, ql);
    quat_mul(ql, b->quat, out);
    quat_normalize(out);
    memcpy(b->quat, out, sizeof out);
}

float face_rig_unit(const Armature* rig) {
    int a = armature_find_bone(rig, "lid_in.L"), b = armature_find_bone(rig, "lid_in.R");
    if (a >= 0 && b >= 0) {
        float d = v3_len(v3_sub(rig->bones[a].head, rig->bones[b].head));
        if (d > 1e-5f) return 2.0f * d;
    }
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < rig->bone_count; i++) {
        lo = fminf(lo, fminf(rig->bones[i].head.z, rig->bones[i].tail.z));
        hi = fmaxf(hi, fmaxf(rig->bones[i].head.z, rig->bones[i].tail.z));
    }
    return hi > lo ? 0.035f * (hi - lo) : 0.06f;
}

static bool apply_op(Scene* s, int rig_obj, Armature* rig, const PoseOp* op, bool mirror, float u) {
    char name[TL_BONE_NAME_LEN];
    if (mirror) bone_mirror_name(op->bone, name, sizeof name);
    else snprintf(name, sizeof name, "%s", op->bone);
    int b = armature_find_bone(rig, name);
    if (b < 0) return false;
    Bone* x = &rig->bones[b];
    float sx = mirror ? -1.0f : 1.0f;
    switch (op->kind) {
    case PO_MOVE: x->loc = v3_add(x->loc, local_offset(x, v3(sx * op->v[0] * u, op->v[1] * u, op->v[2] * u))); break;
    case PO_ROT: // mirrored: about the mirrored axis by the opposite angle
        rotate_world(x, v3(sx * op->v[0], op->v[1], op->v[2]), mirror ? -op->v[3] : op->v[3]);
        break;
    case PO_PROP: {
        int p = rig_prop_find(s, rig_obj, name, op->prop);
        if (p < 0) return false;
        s->rig.props[p].value = rig_prop_clamp(&s->rig.props[p], op->v[0]);
        break;
    }
    default: return false;
    }
    return true;
}

bool face_arkit_pose(Scene* s, int rig_obj, int pose) {
    if (rig_obj < 0 || rig_obj >= s->object_count || pose < 0 || pose >= FACE_ARKIT_COUNT) return false;
    Armature* rig = object_armature(s, &s->objects[rig_obj]);
    if (!rig) return false;
    const char* name = k_arkit[pose];
    bool mirror = false;
    const PoseDef* def = NULL;
    for (int i = 0; i < POSE_COUNT && !def; i++)
        if (strcmp(k_poses[i].name, name) == 0) def = &k_poses[i];
    size_t l = strlen(name);
    if (!def && l > 5 && strcmp(name + l - 5, "Right") == 0) { // the mirror of the Left pose
        char left[48];
        snprintf(left, sizeof left, "%.*sLeft", (int)(l - 5), name);
        for (int i = 0; i < POSE_COUNT && !def; i++)
            if (strcmp(k_poses[i].name, left) == 0) def = &k_poses[i];
        mirror = def != NULL;
    }
    if (!def) return false;
    float u = face_rig_unit(rig);
    int done = 0;
    for (int k = 0; k < def->count; k++) done += apply_op(s, rig_obj, rig, &def->ops[k], mirror, u);
    return done > 0;
}

// The face's bones of a rig: the face modules' controls and the eye targets.
static bool face_rig_bone(const Bone* b) {
    return face_type(b->rig_mtype) || b->rig_kind == RK_AIM_TARGET || b->rig_mtype == RMOD_AIM;
}

void face_pose_reset(Scene* s, int rig_obj) {
    if (rig_obj < 0 || rig_obj >= s->object_count) return;
    Armature* rig = object_armature(s, &s->objects[rig_obj]);
    if (!rig) return;
    for (int b = 0; b < rig->bone_count; b++) {
        Bone* x = &rig->bones[b];
        if (!face_rig_bone(x)) continue;
        x->loc = v3(0, 0, 0);
        x->quat[0] = 1.0f;
        x->quat[1] = x->quat[2] = x->quat[3] = 0.0f;
        x->scale = v3(1, 1, 1);
    }
    for (int i = 0; i < s->rig.prop_count; i++) {
        CustomProp* p = &s->rig.props[i];
        if (p->object != rig_obj || !p->bone[0]) continue;
        int b = armature_find_bone(rig, p->bone);
        if (b >= 0 && face_rig_bone(&rig->bones[b])) p->value = p->def;
    }
}

typedef struct PoseSave {
    vec3* loc;
    float (*quat)[4];
    vec3* scale;
    float* props;
    int bones, nprops;
} PoseSave;

static bool pose_save(const Scene* s, int rig_obj, const Armature* rig, PoseSave* ps) {
    ps->bones = rig->bone_count;
    ps->nprops = s->rig.prop_count;
    ps->loc = malloc(sizeof *ps->loc * (size_t)(ps->bones + 1));
    ps->quat = malloc(sizeof *ps->quat * (size_t)(ps->bones + 1));
    ps->scale = malloc(sizeof *ps->scale * (size_t)(ps->bones + 1));
    ps->props = malloc(sizeof *ps->props * (size_t)(ps->nprops + 1));
    if (!ps->loc || !ps->quat || !ps->scale || !ps->props) return false;
    for (int b = 0; b < rig->bone_count; b++) {
        ps->loc[b] = rig->bones[b].loc;
        memcpy(ps->quat[b], rig->bones[b].quat, sizeof ps->quat[b]);
        ps->scale[b] = rig->bones[b].scale;
    }
    for (int i = 0; i < ps->nprops; i++) ps->props[i] = s->rig.props[i].value;
    (void)rig_obj;
    return true;
}

static void pose_restore(Scene* s, Armature* rig, PoseSave* ps) {
    for (int b = 0; b < rig->bone_count && b < ps->bones; b++) {
        rig->bones[b].loc = ps->loc[b];
        memcpy(rig->bones[b].quat, ps->quat[b], sizeof ps->quat[b]);
        rig->bones[b].scale = ps->scale[b];
    }
    for (int i = 0; i < ps->nprops && i < s->rig.prop_count; i++) s->rig.props[i].value = ps->props[i];
}

static void pose_save_free(PoseSave* ps) {
    free(ps->loc);
    free(ps->quat);
    free(ps->scale);
    free(ps->props);
}

static void rig_rest(Scene* s, int rig_obj, Armature* rig) {
    for (int b = 0; b < rig->bone_count; b++) {
        Bone* x = &rig->bones[b];
        x->loc = v3(0, 0, 0);
        x->quat[0] = 1.0f;
        x->quat[1] = x->quat[2] = x->quat[3] = 0.0f;
        x->scale = v3(1, 1, 1);
    }
    for (int i = 0; i < s->rig.prop_count; i++)
        if (s->rig.props[i].object == rig_obj && s->rig.props[i].bone[0]) {
            int b = armature_find_bone(rig, s->rig.props[i].bone);
            if (b >= 0 && face_rig_bone(&rig->bones[b])) s->rig.props[i].value = s->rig.props[i].def;
        }
}

static int ensure_key(Mesh* m, const char* name) {
    if (!m->sk || m->sk->count == 0) shapekey_add(m, "Basis", false);
    int k = shapekey_find(m, name);
    if (k < 0) k = shapekey_add(m, name, false);
    return k;
}

static void drive_key_by_prop(Scene* s, int mesh_obj, const char* key) {
    int p = rig_prop_find(s, mesh_obj, "", key);
    if (p < 0) {
        p = rig_prop_add(s, mesh_obj, "", key, PROP_FLOAT);
        if (p >= 0) {
            CustomProp* cp = &s->rig.props[p];
            cp->value = cp->def = 0.0f;
            cp->min = cp->soft_min = 0.0f;
            cp->max = cp->soft_max = 1.0f;
            snprintf(cp->desc, sizeof cp->desc, "%s", TR("Peso da shape key ARKit"));
        }
    }
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    int d = rig_driver_add(s, mesh_obj, "", CH_PROP, path);
    if (d < 0) return;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_SUM;
    dr->var_count = 1;
    DriverVar* v = &dr->vars[0];
    v->type = DVAR_SINGLE_PROP;
    v->t[0].object = mesh_obj;
    v->t[0].bone[0] = '\0';
    v->t[0].channel = CH_PROP;
    snprintf(v->t[0].prop, sizeof v->t[0].prop, "%s", key);
    rig_touch(s);
}

int face_bake_arkit(Scene* s, int mesh_obj, int rig_obj, bool drivers, FaceBakeReport* rep) {
    FaceBakeReport scratch;
    if (!rep) rep = &scratch;
    memset(rep, 0, sizeof *rep);
    if (mesh_obj < 0 || mesh_obj >= s->object_count || s->objects[mesh_obj].type != OBJ_MESH || rig_obj < 0 ||
        rig_obj >= s->object_count || s->objects[rig_obj].type != OBJ_ARMATURE) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Selecione a malha do rosto e o rig gerado"));
        return 0;
    }
    Armature* rig = object_armature(s, &s->objects[rig_obj]);
    Mesh* m = &s->meshes[s->objects[mesh_obj].mesh];
    if (!rig || !m->vert_count) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Selecione a malha do rosto e o rig gerado"));
        return 0;
    }
    PoseSave ps;
    memset(&ps, 0, sizeof ps);
    vec3* pos = malloc(sizeof *pos * (size_t)m->vert_count);
    float* values = NULL;
    if (!pos || !pose_save(s, rig_obj, rig, &ps)) {
        free(pos);
        pose_save_free(&ps);
        snprintf(rep->error, sizeof rep->error, "%s", TR("Memória insuficiente."));
        return 0;
    }
    // the keys don't add to the poses
    int nk0 = m->sk ? m->sk->count : 0;
    values = malloc(sizeof *values * (size_t)(nk0 + 1));
    for (int k = 0; values && k < nk0; k++) {
        values[k] = m->sk->keys[k].value;
        shapekey_set_value(m, k, 0.0f);
    }
    for (int i = 0; i < FACE_ARKIT_COUNT; i++) {
        rig_rest(s, rig_obj, rig);
        if (!face_arkit_pose(s, rig_obj, i)) {
            rep->skipped++;
            continue;
        }
        scene_update_world(s);
        scene_evaluate(s, -1);
        m = &s->meshes[s->objects[mesh_obj].mesh];
        const Mesh* ev = object_eval_mesh(s, &s->objects[mesh_obj]);
        if (!ev || ev->vert_count != m->vert_count) continue;
        memcpy(pos, ev->co, sizeof *pos * (size_t)m->vert_count);
        int k = ensure_key(m, k_arkit[i]);
        if (k < 0) continue;
        shapekey_set_positions(m, k, pos);
        shapekey_set_value(m, k, 0.0f);
        rep->keys++;
        if (drivers) {
            drive_key_by_prop(s, mesh_obj, k_arkit[i]);
            rep->drivers++;
        }
    }
    m = &s->meshes[s->objects[mesh_obj].mesh];
    for (int k = 0; values && k < nk0 && m->sk && k < m->sk->count; k++) shapekey_set_value(m, k, values[k]);
    free(values);
    pose_restore(s, rig, &ps);
    pose_save_free(&ps);
    free(pos);
    shapekeys_touch(m);
    rig_touch(s);
    scene_update_world(s);
    scene_evaluate(s, -1);
    if (!rep->keys) snprintf(rep->error, sizeof rep->error, "%s", TR("O rig não tem os controles do rosto (gere um meta-rig com rosto)"));
    return rep->keys;
}

int face_corrective_add(Scene* s, int mesh_obj, int rig_obj, const char* bone, int axis, float angle) {
    if (mesh_obj < 0 || mesh_obj >= s->object_count || s->objects[mesh_obj].type != OBJ_MESH || rig_obj < 0 ||
        rig_obj >= s->object_count || !bone || !bone[0] || fabsf(angle) < 1e-4f || axis < 0 || axis > 2)
        return -1;
    Mesh* m = &s->meshes[s->objects[mesh_obj].mesh];
    char name[TL_SHAPEKEY_NAME_LEN];
    snprintf(name, sizeof name, "%.40s_%c%s", bone, "XYZ"[axis], angle < 0 ? "-" : "+");
    if (!m->sk || m->sk->count == 0) shapekey_add(m, "Basis", false);
    int k = shapekey_find(m, name);
    if (k < 0) k = shapekey_add(m, name, false);
    if (k < 0) return -1;
    shapekey_set_value(m, k, 0.0f);
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(m->sk->keys[k].name, path, sizeof path);
    int d = rig_driver_add(s, mesh_obj, "", CH_PROP, path);
    if (d < 0) return k;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "clamp(r / %.6f, 0, 1)", angle);
    dr->var_count = 1;
    DriverVar* v = &dr->vars[0];
    snprintf(v->name, sizeof v->name, "r");
    v->type = DVAR_TRANSFORM;
    v->rot_mode = axis == 1 ? DROT_SWING_TWIST_Y : DROT_EULER;
    v->t[0].object = rig_obj;
    snprintf(v->t[0].bone, sizeof v->t[0].bone, "%s", bone);
    v->t[0].transform = DT_ROT_X + axis;
    v->t[0].space = DSPACE_LOCAL;
    rig_touch(s);
    return k;
}

// ---------------------------------------------------------------------------
// Weights
// ---------------------------------------------------------------------------

typedef struct FaceBone {
    int bone, group;
    vec3 h, t;          // mesh space
    float r;            // reach
    uint8_t cls;        // 0 other, 1 upper lip, 2 lower lip (and the jaw / tongue), 3 upper lid, 4 lower lid, 5 eye
    int8_t side;        // lids / eyes: 0 left (+X), 1 right
} FaceBone;

static float seg_dist(vec3 p, vec3 a, vec3 b, vec3* q) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab), t = l2 > 1e-12f ? clampf(v3_dot(v3_sub(p, a), ab) / l2, 0.0f, 1.0f) : 0.0f;
    vec3 c = v3_add(a, v3_scale(ab, t));
    if (q) *q = c;
    return v3_len(v3_sub(p, c));
}

#define SEAM_MAX 64
typedef struct Seam {
    vec3 p[SEAM_MAX];
    int n;
    float reach;
} Seam;

// Above (+1) or below (-1) a seam polyline, from its nearest segment; 0 when farther than its reach.
static int seam_side(const Seam* sm, vec3 p) {
    if (sm->n < 2) return 0;
    float best = 1e30f;
    vec3 bq = p, bt = v3(1, 0, 0);
    for (int i = 0; i + 1 < sm->n; i++) {
        vec3 q;
        float d = seg_dist(p, sm->p[i], sm->p[i + 1], &q);
        if (d < best) {
            best = d;
            bq = q;
            bt = v3_sub(sm->p[i + 1], sm->p[i]);
        }
    }
    if (best > sm->reach) return 0;
    vec3 up = v3_cross(v3(0, -1, 0), bt); // the seam's normal across the face
    if (up.z < 0.0f) up = v3_scale(up, -1.0f);
    return v3_dot(v3_sub(p, bq), up) >= 0.0f ? 1 : -1;
}

// A seam between two polylines: the middle of each point of `a` and the nearest point of `b`, sorted along x.
static void seam_between(Seam* sm, const vec3* a, int na, const vec3* b, int nb) {
    sm->n = 0;
    for (int i = 0; i < na && sm->n < SEAM_MAX; i++) {
        float best = 1e30f;
        vec3 bq = a[i];
        for (int j = 0; j < nb; j++) {
            float d = v3_len(v3_sub(a[i], b[j]));
            if (d < best) {
                best = d;
                bq = b[j];
            }
        }
        sm->p[sm->n++] = v3_scale(v3_add(a[i], bq), 0.5f);
    }
    for (int i = 1; i < sm->n; i++) { // by x
        vec3 v = sm->p[i];
        int j = i - 1;
        while (j >= 0 && sm->p[j].x > v.x) {
            sm->p[j + 1] = sm->p[j];
            j--;
        }
        sm->p[j + 1] = v;
    }
}

int face_weights(const Armature* rig, mat4 rel, Mesh* m, FaceWeightReport* rep) {
    FaceWeightReport scratch;
    if (!rep) rep = &scratch;
    memset(rep, 0, sizeof *rep);
    if (!rig || !m || !m->vert_count) return 0;
    float u = face_rig_unit(rig);
    FaceBone* fb = malloc(sizeof *fb * (size_t)(rig->bone_count + 1));
    if (!fb) return 0;
    int n = 0;
    vec3 lipT[SEAM_MAX], lipB[SEAM_MAX], lidT[2][SEAM_MAX], lidB[2][SEAM_MAX];
    int nlt = 0, nlb = 0, ndt[2] = { 0, 0 }, ndb[2] = { 0, 0 };
    vec3 eye_c[2] = { { 0 } };
    float eye_r[2] = { 0, 0 };
    float jaw_z = 0.0f;
    bool have_jaw = false;
    for (int b = 0; b < rig->bone_count; b++) {
        const Bone* x = &rig->bones[b];
        if (!x->deform || x->rig_role != RROLE_DEF) continue;
        int t = x->rig_mtype;
        if (!face_type(t) && t != RMOD_AIM) continue;
        FaceBone* f = &fb[n++];
        f->bone = b;
        f->group = -1;
        f->h = mat4_mul_point(rel, x->head);
        f->t = mat4_mul_point(rel, x->tail);
        float len = v3_len(v3_sub(f->t, f->h));
        f->r = clampf(1.3f * len + 0.12f * u, 0.22f * u, 0.7f * u);
        f->cls = 0;
        f->side = x->head.x + x->tail.x < 0.0f ? 1 : 0;
        bool top = strncmp(x->name, "DEF-lip.T", 9) == 0, bot = strncmp(x->name, "DEF-lip.B", 9) == 0;
        bool ltop = strncmp(x->name, "DEF-lid.T", 9) == 0, lbot = strncmp(x->name, "DEF-lid.B", 9) == 0;
        if (t == RMOD_LIPS && top) f->cls = 1;
        if (t == RMOD_LIPS && bot) f->cls = 2;
        if (t == RMOD_JAW || t == RMOD_TONGUE) {
            f->cls = 2;
            if (t == RMOD_JAW) {
                f->r = 0.9f * len;
                have_jaw = true;
            }
        }
        if (t == RMOD_EYELID) f->cls = ltop ? 3 : lbot ? 4 : 0;
        if (t == RMOD_AIM) {
            f->cls = 5;
            eye_c[f->side] = f->h;
        }
        if (f->cls == 1 && nlt + 2 <= SEAM_MAX) lipT[nlt++] = f->h, lipT[nlt++] = f->t;
        if (t == RMOD_LIPS && f->cls == 2 && nlb + 2 <= SEAM_MAX) lipB[nlb++] = f->h, lipB[nlb++] = f->t;
        int sd = f->side;
        if (f->cls == 3 && ndt[sd] + 2 <= SEAM_MAX) lidT[sd][ndt[sd]++] = f->h, lidT[sd][ndt[sd]++] = f->t;
        if (f->cls == 4 && ndb[sd] + 2 <= SEAM_MAX) lidB[sd][ndb[sd]++] = f->h, lidB[sd][ndb[sd]++] = f->t;
    }
    if (!n) {
        free(fb);
        return 0;
    }
    Seam mouth = { .n = 0 }, lids[2] = { { .n = 0 }, { .n = 0 } };
    seam_between(&mouth, lipT, nlt, lipB, nlb);
    float mw = 0.0f;
    for (int i = 0; i < mouth.n; i++) mw = fmaxf(mw, fabsf(mouth.p[i].x));
    mouth.reach = fmaxf(0.9f * mw, 0.2f * u);
    for (int i = 0; i < mouth.n; i++) jaw_z += mouth.p[i].z / (float)mouth.n;
    if (getenv("TLENDER_FACE_DEBUG"))
        printf("face_weights: lips %d/%d, lids L %d/%d R %d/%d\n", nlt, nlb, ndt[0], ndb[0], ndt[1], ndb[1]);
    for (int sd = 0; sd < 2; sd++) {
        seam_between(&lids[sd], lidT[sd], ndt[sd], lidB[sd], ndb[sd]);
        float w = 0.0f;
        for (int i = 0; i + 1 < lids[sd].n; i++) w += v3_len(v3_sub(lids[sd].p[i + 1], lids[sd].p[i]));
        lids[sd].reach = fmaxf(0.8f * w, 0.25f * u);
        if (getenv("TLENDER_FACE_DEBUG")) printf("  lid %d: seam %d points, reach %.4f\n", sd, lids[sd].n, lids[sd].reach);
        // the eyeball: a bit inside the lids
        float r = 1e30f;
        for (int i = 0; i < ndt[sd]; i++) r = fminf(r, v3_len(v3_sub(lidT[sd][i], eye_c[sd])));
        eye_r[sd] = r < 1e29f ? 0.92f * r : 0.0f;
    }
    for (int i = 0; i < n; i++) {
        fb[i].group = mesh_vgroup_find(m, rig->bones[fb[i].bone].name);
        if (fb[i].group < 0) fb[i].group = mesh_vgroup_add(m, rig->bones[fb[i].bone].name);
    }
    rep->bones = n;
    float* w = malloc(sizeof *w * (size_t)n);
    uint8_t* face_group = calloc((size_t)m->vgroup_count + 1, 1);
    if (!w || !face_group) {
        free(w);
        free(face_group);
        free(fb);
        return 0;
    }
    for (int i = 0; i < n; i++)
        if (fb[i].group >= 0) face_group[fb[i].group] = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        float total = 0.0f;
        int ms = mouth.n >= 2 ? seam_side(&mouth, p) : 0;
        int ls[2] = { lids[0].n >= 2 ? seam_side(&lids[0], p) : 0, lids[1].n >= 2 ? seam_side(&lids[1], p) : 0 };
        int in_eye = -1;
        for (int sd = 0; sd < 2; sd++)
            if (eye_r[sd] > 0.0f && v3_len(v3_sub(p, eye_c[sd])) < eye_r[sd]) in_eye = sd;
        bool split_lip = false, split_lid = false;
        for (int i = 0; i < n; i++) {
            const FaceBone* f = &fb[i];
            float d = seg_dist(p, f->h, f->t, NULL), x = d / f->r;
            float wi = x < 1.0f ? (1.0f - x * x) * (1.0f - x * x) : 0.0f;
            if (wi > 0.0f) {
                if (f->cls == 1 && ms < 0) wi = 0.0f, split_lip = true;
                if (f->cls == 2 && ms > 0) wi = 0.0f, split_lip = true;
                if (f->cls == 2 && rig->bones[f->bone].rig_mtype == RMOD_JAW && have_jaw) { // the jaw stays below the mouth
                    float k = clampf((jaw_z + 0.1f * u - p.z) / (0.2f * u), 0.0f, 1.0f);
                    wi *= k * k * (3.0f - 2.0f * k);
                }
                if (f->cls == 3 && ls[f->side] < 0) wi = 0.0f, split_lid = true;
                if (f->cls == 4 && ls[f->side] > 0) wi = 0.0f, split_lid = true;
                if (f->cls == 5) wi = in_eye == f->side ? 1.0f : 0.0f;
            }
            if (in_eye >= 0) wi = f->cls == 5 && f->side == in_eye ? 1.0f : 0.0f;
            w[i] = wi;
            total += wi;
        }
        if (total <= 0.0f) continue;
        rep->verts++;
        rep->split_lips += split_lip;
        rep->split_lids += split_lid;
        float F = fminf(total, 1.0f);
        for (int g = 0; g < m->vgroup_count; g++) // the head and the others make room
            if (!face_group[g] && m->vgroups[g].w[v] > 0.0f) m->vgroups[g].w[v] *= 1.0f - F;
        for (int i = 0; i < n; i++)
            if (fb[i].group >= 0) m->vgroups[fb[i].group].w[v] = w[i] * F / total;
    }
    m->weight_revision++;
    free(w);
    free(face_group);
    free(fb);
    return rep->bones;
}

// "DEF-lip.T.L" -> the group of the other side (created when missing).
static int mirror_group(Mesh* m, int g) {
    char mn[TL_VGROUP_NAME_LEN];
    bone_mirror_name(m->vgroups[g].name, mn, sizeof mn);
    if (strcmp(mn, m->vgroups[g].name) == 0) return g;
    int t = mesh_vgroup_find(m, mn);
    if (t < 0) {
        int active = m->vgroup_active;
        t = mesh_vgroup_add(m, mn);
        m->vgroup_active = active;
    }
    return t;
}

uint32_t mesh_vgroups_mirror(Mesh* m, bool to_right, float tol) {
    if (!m || !m->vert_count || !m->vgroup_count) return 0;
    if (tol <= 0.0f) tol = 1e-4f;
    // a hash of the vertices by cells of tol
    uint32_t nv = m->vert_count, cap = 1;
    while (cap < nv * 2) cap <<= 1;
    int32_t* head = malloc(sizeof *head * cap);
    int32_t* next = malloc(sizeof *next * nv);
    int* tg = malloc(sizeof *tg * (size_t)m->vgroup_count);
    if (!head || !next || !tg) {
        free(head);
        free(next);
        free(tg);
        return 0;
    }
    for (uint32_t i = 0; i < cap; i++) head[i] = -1;
#define CELL(v) ((int32_t)floorf((v) / tol))
#define HASH(x, y, z) ((((uint32_t)(x) * 73856093u) ^ ((uint32_t)(y) * 19349663u) ^ ((uint32_t)(z) * 83492791u)) & (cap - 1))
    for (uint32_t i = 0; i < nv; i++) {
        vec3 p = m->co[i];
        uint32_t h = HASH(CELL(p.x), CELL(p.y), CELL(p.z));
        next[i] = head[h];
        head[h] = (int32_t)i;
    }
    int groups = m->vgroup_count;
    for (int g = 0; g < groups; g++) tg[g] = mirror_group(m, g);
    uint32_t done = 0;
    for (uint32_t v = 0; v < nv; v++) {
        vec3 p = m->co[v];
        if (to_right ? p.x <= tol : p.x >= -tol) continue; // the source side
        vec3 q = mirror_x(p);
        int best = -1;
        float bd = tol;
        int cx = CELL(q.x), cy = CELL(q.y), cz = CELL(q.z);
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++)
                    for (int32_t i = head[HASH(cx + dx, cy + dy, cz + dz)]; i >= 0; i = next[i]) {
                        float d = v3_len(v3_sub(m->co[i], q));
                        if (d <= bd) {
                            bd = d;
                            best = i;
                        }
                    }
        if (best < 0) continue;
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[best] = 0.0f;
        for (int g = 0; g < groups; g++)
            if (tg[g] >= 0 && m->vgroups[g].w[v] > 0.0f) m->vgroups[tg[g]].w[best] = m->vgroups[g].w[v];
        done++;
    }
#undef CELL
#undef HASH
    m->weight_revision++;
    free(head);
    free(next);
    free(tg);
    return done;
}

// ---------------------------------------------------------------------------
// The face controls board
// ---------------------------------------------------------------------------

typedef struct GuiDef {
    const char* label;
    uint8_t kind, mode;
    float x, y, w, h;
    const char* bone;
    const char* prop;
    float lo, hi;
    float range; // face units
    bool depth_y; // the knob's y moves along -Y (forward) instead of up
} GuiDef;

static const GuiDef k_gui[] = {
    { N_("Sobrancelha.R"), FGUI_JOYSTICK, FGM_MOVE, 0.06f, 0.02f, 0.26f, 0.15f, "brow_master.R", NULL, 0, 0, 0.15f, false },
    { N_("Olhar"), FGUI_JOYSTICK, FGM_MOVE, 0.37f, 0.02f, 0.26f, 0.15f, "eyes", NULL, 0, 0, 2.5f, false },
    { N_("Sobrancelha.L"), FGUI_JOYSTICK, FGM_MOVE, 0.68f, 0.02f, 0.26f, 0.15f, "brow_master.L", NULL, 0, 0, 0.15f, false },
    { N_("Piscar.R"), FGUI_SLIDER, FGM_PROP, 0.06f, 0.19f, 0.40f, 0.05f, "lid.T.R", "Blink", 0, 1, 0, false },
    { N_("Piscar.L"), FGUI_SLIDER, FGM_PROP, 0.54f, 0.19f, 0.40f, 0.05f, "lid.T.L", "Blink", 0, 1, 0, false },
    { N_("Bochecha.R"), FGUI_JOYSTICK, FGM_MOVE, 0.06f, 0.27f, 0.26f, 0.15f, "cheek_master.R", NULL, 0, 0, 0.10f, false },
    { N_("Nariz"), FGUI_JOYSTICK, FGM_MOVE, 0.37f, 0.27f, 0.26f, 0.15f, "nose_tip", NULL, 0, 0, 0.06f, false },
    { N_("Bochecha.L"), FGUI_JOYSTICK, FGM_MOVE, 0.68f, 0.27f, 0.26f, 0.15f, "cheek_master.L", NULL, 0, 0, 0.10f, false },
    { N_("Canto.R"), FGUI_JOYSTICK, FGM_MOVE, 0.06f, 0.45f, 0.26f, 0.15f, "lip_corner.R", NULL, 0, 0, 0.15f, false },
    { N_("Lábio de cima"), FGUI_JOYSTICK, FGM_MOVE, 0.37f, 0.45f, 0.26f, 0.15f, "lip.T", NULL, 0, 0, 0.08f, false },
    { N_("Canto.L"), FGUI_JOYSTICK, FGM_MOVE, 0.68f, 0.45f, 0.26f, 0.15f, "lip_corner.L", NULL, 0, 0, 0.15f, false },
    { N_("Boca"), FGUI_JOYSTICK, FGM_MOVE, 0.06f, 0.63f, 0.26f, 0.15f, "lips", NULL, 0, 0, 0.20f, false },
    { N_("Lábio de baixo"), FGUI_JOYSTICK, FGM_MOVE, 0.37f, 0.63f, 0.26f, 0.15f, "lip.B", NULL, 0, 0, 0.08f, false },
    { N_("Língua"), FGUI_SLIDER, FGM_PROP, 0.68f, 0.63f, 0.26f, 0.05f, "tongue", "Curl", -1, 1, 0, false },
    { N_("Grudar"), FGUI_SLIDER, FGM_PROP, 0.68f, 0.71f, 0.26f, 0.05f, "lips", "Sticky", 0, 1, 0, false },
    { N_("Zíper.R"), FGUI_SLIDER, FGM_PROP, 0.06f, 0.82f, 0.26f, 0.05f, "lip_corner.R", "Zip", 0, 1, 0, false },
    { N_("Mandíbula"), FGUI_JOYSTICK, FGM_JAW, 0.37f, 0.81f, 0.26f, 0.17f, "jaw", NULL, 0, 0, 0, false },
    { N_("Zíper.L"), FGUI_SLIDER, FGM_PROP, 0.68f, 0.82f, 0.26f, 0.05f, "lip_corner.L", "Zip", 0, 1, 0, false },
};
#define GUI_COUNT ((int)(sizeof k_gui / sizeof k_gui[0]))

#define JAW_YAW 0.20f
#define JAW_OPEN 0.40f

// The rigger's board items as board items (face_gui_build): joysticks moving the bone in X / Z of the armature.
static int board_items(const Armature* rig, FaceGuiItem* out, int cap) {
    int n = 0;
    for (int i = 0; i < rig->face_board_count && n < cap; i++) {
        const FaceBoardItem* b = &rig->face_board[i];
        if (armature_find_bone(rig, b->bone) < 0) continue;
        FaceGuiItem* it = &out[n++];
        memset(it, 0, sizeof *it);
        snprintf(it->label, sizeof it->label, "%s", b->label[0] ? b->label : b->bone);
        snprintf(it->bone, sizeof it->bone, "%s", b->bone);
        it->kind = FGUI_JOYSTICK;
        it->mode = b->mode == FGM_JAW ? FGM_JAW : FGM_MOVE;
        it->x = b->x, it->y = b->y, it->w = b->w, it->h = b->h;
        it->range = b->range;
        it->ax = v3(it->range, 0, 0);
        it->ay = v3(0, 0, it->range);
    }
    return n;
}

static bool name_has(const char* name, const char* part) {
    for (const char* p = name; *p; p++) {
        size_t k = 0;
        while (part[k] && p[k] && tolower((unsigned char)p[k]) == part[k]) k++;
        if (!part[k]) return true;
    }
    return false;
}

static int board_find(const Armature* rig, const char* bone) {
    for (int i = 0; i < rig->face_board_count; i++)
        if (strcmp(rig->face_board[i].bone, bone) == 0) return i;
    return -1;
}

static bool board_add(Armature* rig, int b) {
    if (rig->face_board_count >= TL_FACE_BOARD_MAX || board_find(rig, rig->bones[b].name) >= 0) return false;
    FaceBoardItem* it = &rig->face_board[rig->face_board_count++];
    memset(it, 0, sizeof *it);
    snprintf(it->bone, sizeof it->bone, "%s", rig->bones[b].name);
    const char* label = rig->bones[b].name;
    if ((label[0] == 'c' || label[0] == 'C') && label[1] == '_') label += 2; // Auto-Rig Pro's "c_" of every control
    snprintf(it->label, sizeof it->label, "%s", label);
    it->w = 0.15f, it->h = 0.09f;
    it->range = 0.15f * face_rig_unit(rig);
    it->mode = name_has(rig->bones[b].name, "jaw") ? FGM_JAW : FGM_MOVE;
    return true;
}

void face_board_layout(Armature* rig) {
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (int i = 0; i < rig->face_board_count; i++) {
        int b = armature_find_bone(rig, rig->face_board[i].bone);
        if (b < 0) continue;
        vec3 h = rig->bones[b].head;
        x0 = fminf(x0, h.x), x1 = fmaxf(x1, h.x), z0 = fminf(z0, h.z), z1 = fmaxf(z1, h.z);
    }
    float sx = fmaxf(x1 - x0, 1e-4f), sz = fmaxf(z1 - z0, 1e-4f);
    for (int i = 0; i < rig->face_board_count; i++) {
        FaceBoardItem* it = &rig->face_board[i];
        int b = armature_find_bone(rig, it->bone);
        if (b < 0 || it->placed) continue;
        vec3 h = rig->bones[b].head;
        // seen from the front: the character's left (+X) on the screen's right, the top of the face on top
        float cx = 0.08f + 0.84f * (x1 > x0 ? (h.x - x0) / sx : 0.5f), cy = 0.06f + 0.86f * (z1 > z0 ? (z1 - h.z) / sz : 0.5f);
        it->x = clampf(cx - 0.5f * it->w, 0.0f, 1.0f - it->w);
        it->y = clampf(cy - 0.5f * it->h, 0.0f, 1.0f - it->h);
    }
    // controls at the same place (the jaw, the lower lip, the teeth, the tongue) side by side: each one not moved by hand
    // steps right (then down) until it covers no earlier item
    for (int i = 0; i < rig->face_board_count; i++) {
        FaceBoardItem* it = &rig->face_board[i];
        if (it->placed) continue;
        for (int tries = 0; tries < 64; tries++) {
            bool hit = false;
            for (int j = 0; j < i && !hit; j++) {
                const FaceBoardItem* o = &rig->face_board[j];
                hit = it->x < o->x + o->w && o->x < it->x + it->w && it->y < o->y + o->h && o->y < it->y + it->h;
            }
            if (!hit) break;
            it->x += it->w + 0.01f;
            if (it->x > 1.0f - it->w) it->x = 0.0f, it->y = fminf(it->y + it->h + 0.01f, 1.0f - it->h);
        }
    }
}

int face_board_add_selected(Armature* rig) {
    int n = 0;
    for (int b = 0; b < rig->bone_count; b++)
        if (rig->bones[b].select && board_add(rig, b)) n++;
    if (n) face_board_layout(rig);
    return n;
}

int face_board_detect(Armature* rig) {
    // the head: the shown bone named "head" with the most bones under it (the control over the deforming one)
    int head = -1, best = -1;
    for (int b = 0; b < rig->bone_count; b++) {
        if (!name_has(rig->bones[b].name, "head")) continue;
        int under = 0;
        for (int d = 0; d < rig->bone_count; d++)
            for (int q = rig->bones[d].parent, g = 0; q >= 0 && g < rig->bone_count; q = rig->bones[q].parent, g++)
                if (q == b) {
                    under++;
                    break;
                }
        int score = under * 2 + (armature_bone_visible(rig, b) ? 1 : 0);
        if (score > best) best = score, head = b;
    }
    if (head < 0) return 0;
    int n = 0;
    for (int b = 0; b < rig->bone_count; b++) {
        const Bone* bone = &rig->bones[b];
        if (b == head || bone->deform || !armature_bone_visible(rig, b) || name_has(bone->name, "head")) continue;
        bool under = false;
        for (int q = bone->parent, g = 0; q >= 0 && g < rig->bone_count && !under; q = rig->bones[q].parent, g++) under = q == head;
        if (under && board_add(rig, b)) n++;
    }
    if (n) face_board_layout(rig);
    return n;
}

int face_board_remove_selected(Armature* rig) {
    int k = 0, n = 0;
    for (int i = 0; i < rig->face_board_count; i++) {
        if (rig->face_board[i].select) {
            n++;
            continue;
        }
        rig->face_board[k++] = rig->face_board[i];
    }
    rig->face_board_count = k;
    return n;
}

int face_gui_build(const Armature* rig, FaceGuiItem* out, int cap) {
    if (rig->face_board_count > 0) return board_items(rig, out, cap);
    int n = 0;
    float u = face_rig_unit(rig);
    for (int i = 0; i < GUI_COUNT && n < cap; i++) {
        const GuiDef* d = &k_gui[i];
        if (armature_find_bone(rig, d->bone) < 0) continue;
        FaceGuiItem* it = &out[n++];
        memset(it, 0, sizeof *it);
        snprintf(it->label, sizeof it->label, "%s", d->label);
        it->kind = d->kind;
        it->mode = d->mode;
        it->x = d->x;
        it->y = d->y;
        it->w = d->w;
        it->h = d->h;
        snprintf(it->bone, sizeof it->bone, "%s", d->bone);
        if (d->prop) snprintf(it->prop, sizeof it->prop, "%s", d->prop);
        it->lo = d->lo;
        it->hi = d->hi;
        it->range = d->range * u;
        it->ax = v3(it->range, 0, 0); // screen right is +X (the face seen from the front: its left on the right)
        it->ay = d->depth_y ? v3(0, -it->range, 0) : v3(0, 0, it->range);
    }
    return n;
}

static const Bone* gui_bone(const Scene* s, int rig_obj, const FaceGuiItem* it, const Armature** out_rig) {
    if (rig_obj < 0 || rig_obj >= s->object_count) return NULL;
    const Armature* rig = object_armature_c(s, &s->objects[rig_obj]);
    int b = rig ? armature_find_bone(rig, it->bone) : -1;
    if (out_rig) *out_rig = rig;
    return b >= 0 ? &rig->bones[b] : NULL;
}

void face_gui_get(const Scene* s, int rig_obj, const FaceGuiItem* it, float* x, float* y) {
    *x = *y = 0.0f;
    const Bone* b = gui_bone(s, rig_obj, it, NULL);
    if (it->mode == FGM_PROP) {
        int p = rig_prop_find(s, rig_obj, it->bone, it->prop);
        if (p >= 0 && it->hi > it->lo) *x = clampf((s->rig.props[p].value - it->lo) / (it->hi - it->lo), 0.0f, 1.0f);
        return;
    }
    if (!b) return;
    if (it->mode == FGM_MOVE) {
        vec3 d = mat4_mul_dir(rest_rot(b), b->loc);
        float lx = v3_dot(it->ax, it->ax), ly = v3_dot(it->ay, it->ay);
        *x = lx > 0.0f ? clampf(v3_dot(d, it->ax) / lx, -1.0f, 1.0f) : 0.0f;
        *y = ly > 0.0f ? clampf(v3_dot(d, it->ay) / ly, -1.0f, 1.0f) : 0.0f;
    } else { // the jaw: yaw about Z, open about X (armature space)
        mat4 R = rest_rot(b);
        mat4 w = mat4_mul(R, mat4_mul(mat4_from_quat(b->quat), mat4_transpose3(R)));
        vec3 e = mat4_to_euler_xyz(w);
        *x = clampf(e.z / JAW_YAW, -1.0f, 1.0f);
        *y = clampf(-e.x / JAW_OPEN, -1.0f, 1.0f);
    }
}

bool face_gui_set(Scene* s, int rig_obj, const FaceGuiItem* it, float x, float y) {
    if (it->mode == FGM_PROP) {
        int p = rig_prop_find(s, rig_obj, it->bone, it->prop);
        if (p < 0) return false;
        s->rig.props[p].value = rig_prop_clamp(&s->rig.props[p], it->lo + clampf(x, 0.0f, 1.0f) * (it->hi - it->lo));
        scene_update_world(s);
        return true;
    }
    if (rig_obj < 0 || rig_obj >= s->object_count) return false;
    Armature* rig = object_armature(s, &s->objects[rig_obj]);
    int bi = rig ? armature_find_bone(rig, it->bone) : -1;
    if (bi < 0) return false;
    Bone* b = &rig->bones[bi];
    x = clampf(x, -1.0f, 1.0f);
    y = clampf(y, -1.0f, 1.0f);
    if (it->mode == FGM_MOVE) {
        mat4 R = rest_rot(b);
        vec3 d = mat4_mul_dir(R, b->loc);
        float lx = v3_dot(it->ax, it->ax), ly = v3_dot(it->ay, it->ay);
        vec3 keep = d;
        if (lx > 0.0f) keep = v3_sub(keep, v3_scale(it->ax, v3_dot(d, it->ax) / lx));
        if (ly > 0.0f) keep = v3_sub(keep, v3_scale(it->ay, v3_dot(d, it->ay) / ly));
        vec3 nd = v3_add(keep, v3_add(v3_scale(it->ax, x), v3_scale(it->ay, y)));
        b->loc = local_offset(b, nd);
    } else {
        mat4 w = mat4_mul(mat4_rot_z(x * JAW_YAW), mat4_rot_x(-y * JAW_OPEN));
        mat4 R = rest_rot(b);
        quat_from_mat4(mat4_mul(mat4_transpose3(R), mat4_mul(w, R)), b->quat);
        quat_normalize(b->quat);
    }
    scene_update_world(s);
    return true;
}
