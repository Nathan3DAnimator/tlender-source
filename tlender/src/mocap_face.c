// The face tracker of the video mocap (MC7, mocap_face.h): the face network's points -> the head's pose, every point
// in the head's space, the eyes and lids from the points, the actor's calibration, filters, finding the face in any
// frame, the take's clock. Pure: no scene, no UI.
#include "mocap_face.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "face_rig.h"
#include "platform.h"
#include "platform_files.h"

// The points that move least with expressions and do not slide along the face's outline when the head turns (the
// outline's points are where the silhouette is, not on the skin): the forehead, the nose's bridge and sides, the
// cheekbones under the eyes, the eye corners (lower weight). MediaPipe's own head pose uses about these.
static const int k_stable[] = { 10, 151, 108, 337, 67, 297, 54, 284, 168, 6, 197, 195, 5, 4, 129, 358, 198, 420, 117, 346,
                                119, 348, 121, 350, 143, 372, 127, 356, 133, 362, 33, 263 };
#define MF_STABLE ((int)(sizeof k_stable / sizeof k_stable[0]))
static const int k_lid_up[2][3] = { { 158, 159, 160 }, { 385, 386, 387 } };
static const int k_lid_dn[2][3] = { { 144, 145, 153 }, { 373, 374, 380 } };
static const int k_eye_out[2] = { MF_P_EYE_R_OUT, MF_P_EYE_L_OUT }, k_eye_in[2] = { MF_P_EYE_R_IN, MF_P_EYE_L_IN };

// --- Small linear algebra ---------------------------------------------------------------------------------------------
static void m3_mulv(const float R[9], const float v[3], float o[3]) { // row major
    o[0] = R[0] * v[0] + R[1] * v[1] + R[2] * v[2];
    o[1] = R[3] * v[0] + R[4] * v[1] + R[5] * v[2];
    o[2] = R[6] * v[0] + R[7] * v[1] + R[8] * v[2];
}
static void m3_tmulv(const float R[9], const float v[3], float o[3]) {
    o[0] = R[0] * v[0] + R[3] * v[1] + R[6] * v[2];
    o[1] = R[1] * v[0] + R[4] * v[1] + R[7] * v[2];
    o[2] = R[2] * v[0] + R[5] * v[1] + R[8] * v[2];
}
static void m3_mul(const float A[9], const float B[9], float C[9]) {
    float t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i * 3 + j] = A[i * 3] * B[j] + A[i * 3 + 1] * B[3 + j] + A[i * 3 + 2] * B[6 + j];
    memcpy(C, t, sizeof t);
}
static void rotvec_to_m3(const float w[3], float R[9]) {
    float th = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    if (th < 1e-9f) {
        float I[9] = { 1, -w[2], w[1], w[2], 1, -w[0], -w[1], w[0], 1 };
        memcpy(R, I, sizeof I);
        return;
    }
    float x = w[0] / th, y = w[1] / th, z = w[2] / th, c = cosf(th), s = sinf(th), C = 1.0f - c;
    R[0] = c + x * x * C, R[1] = x * y * C - z * s, R[2] = x * z * C + y * s;
    R[3] = y * x * C + z * s, R[4] = c + y * y * C, R[5] = y * z * C - x * s;
    R[6] = z * x * C - y * s, R[7] = z * y * C + x * s, R[8] = c + z * z * C;
}
static void m3_orthonormalize(float R[9]) {
    vec3 x = v3_norm(v3(R[0], R[3], R[6])), y = v3(R[1], R[4], R[7]);
    y = v3_norm(v3_sub(y, v3_scale(x, v3_dot(x, y))));
    vec3 z = v3_cross(x, y);
    R[0] = x.x, R[3] = x.y, R[6] = x.z, R[1] = y.x, R[4] = y.y, R[7] = y.z, R[2] = z.x, R[5] = z.y, R[8] = z.z;
}
static void m3_to_quat(const float R[9], float q[4]) { // w x y z
    float tr = R[0] + R[4] + R[8];
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q[0] = 0.25f * s, q[1] = (R[7] - R[5]) / s, q[2] = (R[2] - R[6]) / s, q[3] = (R[3] - R[1]) / s;
    } else if (R[0] > R[4] && R[0] > R[8]) {
        float s = sqrtf(1.0f + R[0] - R[4] - R[8]) * 2.0f;
        q[0] = (R[7] - R[5]) / s, q[1] = 0.25f * s, q[2] = (R[1] + R[3]) / s, q[3] = (R[2] + R[6]) / s;
    } else if (R[4] > R[8]) {
        float s = sqrtf(1.0f + R[4] - R[0] - R[8]) * 2.0f;
        q[0] = (R[2] - R[6]) / s, q[1] = (R[1] + R[3]) / s, q[2] = 0.25f * s, q[3] = (R[5] + R[7]) / s;
    } else {
        float s = sqrtf(1.0f + R[8] - R[0] - R[4]) * 2.0f;
        q[0] = (R[3] - R[1]) / s, q[1] = (R[2] + R[6]) / s, q[2] = (R[5] + R[7]) / s, q[3] = 0.25f * s;
    }
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] /= n > 0.0f ? n : 1.0f;
}
static void quat_to_m3(const float q[4], float R[9]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    R[0] = 1 - 2 * (y * y + z * z), R[1] = 2 * (x * y - w * z), R[2] = 2 * (x * z + w * y);
    R[3] = 2 * (x * y + w * z), R[4] = 1 - 2 * (x * x + z * z), R[5] = 2 * (y * z - w * x);
    R[6] = 2 * (x * z - w * y), R[7] = 2 * (y * z + w * x), R[8] = 1 - 2 * (x * x + y * y);
}

// Largest eigenvector of a symmetric 4x4 (Jacobi).
static void sym4_top(double A[4][4], double v[4]) {
    double V[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
    for (int sweep = 0; sweep < 30; sweep++) {
        double off = 0.0;
        for (int p = 0; p < 4; p++)
            for (int q = p + 1; q < 4; q++) off += A[p][q] * A[p][q];
        if (off < 1e-24) break;
        for (int p = 0; p < 4; p++)
            for (int q = p + 1; q < 4; q++) {
                if (fabs(A[p][q]) < 1e-30) continue;
                double th = 0.5 * atan2(2.0 * A[p][q], A[q][q] - A[p][p]);
                double c = cos(th), s = sin(th);
                for (int k = 0; k < 4; k++) {
                    double akp = A[k][p], akq = A[k][q];
                    A[k][p] = c * akp - s * akq, A[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 4; k++) {
                    double apk = A[p][k], aqk = A[q][k];
                    A[p][k] = c * apk - s * aqk, A[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 4; k++) {
                    double vkp = V[k][p], vkq = V[k][q];
                    V[k][p] = c * vkp - s * vkq, V[k][q] = s * vkp + c * vkq;
                }
            }
    }
    int best = 0;
    for (int i = 1; i < 4; i++)
        if (A[i][i] > A[best][best]) best = i;
    for (int k = 0; k < 4; k++) v[k] = V[k][best];
}

// The best similarity b ~ s R a + t (Horn's quaternions), weights w (NULL: 1). R row major. with_scale false: s = 1.
static void mf_similarity(const float (*a)[3], const float (*b)[3], const float* w, int n, bool with_scale, float R[9], float* s, float t[3]) {
    double ca[3] = { 0, 0, 0 }, cb[3] = { 0, 0, 0 }, sw = 0.0;
    for (int i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        for (int k = 0; k < 3; k++) ca[k] += wi * a[i][k], cb[k] += wi * b[i][k];
        sw += wi;
    }
    if (sw <= 0.0) sw = 1.0;
    for (int k = 0; k < 3; k++) ca[k] /= sw, cb[k] /= sw;
    double S[3][3] = { { 0 } }, va = 0.0, vb = 0.0;
    for (int i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0, da[3], db[3];
        for (int k = 0; k < 3; k++) da[k] = a[i][k] - ca[k], db[k] = b[i][k] - cb[k];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) S[r][c] += wi * da[r] * db[c];
        va += wi * (da[0] * da[0] + da[1] * da[1] + da[2] * da[2]);
        vb += wi * (db[0] * db[0] + db[1] * db[1] + db[2] * db[2]);
    }
    double N[4][4] = {
        { S[0][0] + S[1][1] + S[2][2], S[1][2] - S[2][1], S[2][0] - S[0][2], S[0][1] - S[1][0] },
        { S[1][2] - S[2][1], S[0][0] - S[1][1] - S[2][2], S[0][1] + S[1][0], S[2][0] + S[0][2] },
        { S[2][0] - S[0][2], S[0][1] + S[1][0], -S[0][0] + S[1][1] - S[2][2], S[1][2] + S[2][1] },
        { S[0][1] - S[1][0], S[2][0] + S[0][2], S[1][2] + S[2][1], -S[0][0] - S[1][1] + S[2][2] },
    };
    double q[4];
    sym4_top(N, q);
    float qf[4] = { (float)q[0], (float)q[1], (float)q[2], (float)q[3] };
    quat_to_m3(qf, R);
    // scale: sum of b . R a over sum |a|^2
    double num = 0.0;
    for (int i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        float da[3] = { (float)(a[i][0] - ca[0]), (float)(a[i][1] - ca[1]), (float)(a[i][2] - ca[2]) }, ra[3];
        m3_mulv(R, da, ra);
        num += wi * (ra[0] * (b[i][0] - cb[0]) + ra[1] * (b[i][1] - cb[1]) + ra[2] * (b[i][2] - cb[2]));
    }
    float sc = with_scale && va > 0.0 ? (float)(num / va) : 1.0f;
    (void)vb;
    *s = sc;
    float cf[3] = { (float)ca[0], (float)ca[1], (float)ca[2] }, rc[3];
    m3_mulv(R, cf, rc);
    for (int k = 0; k < 3; k++) t[k] = (float)cb[k] - sc * rc[k];
}

int mf_stable_points(const int** out) {
    *out = k_stable;
    return MF_STABLE;
}
void mf_similarity_pub(const float (*a)[3], const float (*b)[3], const float* w, int n, bool with_scale, float R[9], float* s, float t[3]) {
    mf_similarity(a, b, w, n, with_scale, R, s, t);
}

// --- The actor --------------------------------------------------------------------------------------------------------
void mf_actor_init(MfActor* a) {
    memset(a, 0, sizeof *a);
    a->eye_span_m = 0.090f;
    a->eye_radius = 0.0120f;
    for (int e = 0; e < 2; e++) {
        a->aperture0[e] = 0.30f, a->aperture_min[e] = 0.03f, a->aperture_max[e] = 0.42f;
        a->gaze_rom[e][0] = a->gaze_rom[e][1] = 0.45f, a->gaze_rom[e][2] = 0.35f, a->gaze_rom[e][3] = 0.35f;
    }
}

bool mf_actor_save(const MfActor* a, const char* path, char* err, size_t cap) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return snprintf(err, cap, "nÃ£o abriu %s", path), false;
    fprintf(f, "tlface_ator 1\nneutro %d %d\nrom %d %d\nolhos %.6g %.6g\n", a->has_neutral, a->neutral_frames, a->has_rom,
            a->rom_frames, a->eye_span_m, a->eye_radius);
    for (int e = 0; e < 2; e++)
        fprintf(f, "olho %d %.7g %.7g %.7g %.6g %.6g %.6g %.6g %.6g %.6g %.6g\n", e, a->eye_center[e][0], a->eye_center[e][1],
                a->eye_center[e][2], a->aperture0[e], a->aperture_min[e], a->aperture_max[e], a->gaze_rom[e][0], a->gaze_rom[e][1],
                a->gaze_rom[e][2], a->gaze_rom[e][3]);
    fprintf(f, "formas");
    for (int i = 0; i < MF_ARKIT; i++) fprintf(f, " %.6g %.6g", a->shapes0[i], a->rom_max[i]);
    fprintf(f, "\npontos %d\n", MF_LM);
    for (int i = 0; i < MF_LM; i++) fprintf(f, "%.7g %.7g %.7g\n", a->neutral[i][0], a->neutral[i][1], a->neutral[i][2]);
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) snprintf(err, cap, "erro ao gravar %s", path);
    return ok;
}

bool mf_actor_load(MfActor* a, const char* path, char* err, size_t cap) {
    mf_actor_init(a);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return snprintf(err, cap, "nÃ£o abriu %s", path), false;
    int ver = 0, hn = 0, hr = 0, n = 0;
    bool ok = fscanf(f, "tlface_ator %d neutro %d %d rom %d %d olhos %f %f", &ver, &hn, &a->neutral_frames, &hr, &a->rom_frames,
                     &a->eye_span_m, &a->eye_radius) == 7 && ver == 1;
    for (int e = 0; ok && e < 2; e++) {
        int idx = 0;
        ok = fscanf(f, " olho %d %f %f %f %f %f %f %f %f %f %f", &idx, &a->eye_center[e][0], &a->eye_center[e][1], &a->eye_center[e][2],
                    &a->aperture0[e], &a->aperture_min[e], &a->aperture_max[e], &a->gaze_rom[e][0], &a->gaze_rom[e][1], &a->gaze_rom[e][2],
                    &a->gaze_rom[e][3]) == 11;
    }
    ok = ok && fscanf(f, " formas") == 0;
    for (int i = 0; ok && i < MF_ARKIT; i++) ok = fscanf(f, "%f %f", &a->shapes0[i], &a->rom_max[i]) == 2;
    ok = ok && fscanf(f, " pontos %d", &n) == 1 && n == MF_LM;
    for (int i = 0; ok && i < MF_LM; i++) ok = fscanf(f, "%f %f %f", &a->neutral[i][0], &a->neutral[i][1], &a->neutral[i][2]) == 3;
    fclose(f);
    a->has_neutral = hn != 0, a->has_rom = hr != 0;
    if (!ok) snprintf(err, cap, "arquivo do ator invÃ¡lido: %s", path);
    return ok;
}

// A frame's points in "q space" (pixels: x right, z_px away, -y up: X left, Y back, Z up for a face seen from the
// front) put into the canonical frame: origin between the outer eye corners, X along them, Z up (forehead - chin),
// metres by the actor's eye span.
static void mf_canonical(const MocapFace2D* in, float span_m, float (*out)[3]) {
    vec3 q[MF_LM];
    for (int i = 0; i < MF_LM; i++) q[i] = v3(in->lm[i][0], in->lm[i][2], -in->lm[i][1]);
    vec3 o = v3_scale(v3_add(q[MF_P_EYE_R_OUT], q[MF_P_EYE_L_OUT]), 0.5f);
    vec3 x = v3_sub(q[MF_P_EYE_L_OUT], q[MF_P_EYE_R_OUT]);
    float span = v3_len(x);
    x = v3_scale(x, 1.0f / fmaxf(span, 1e-6f));
    vec3 u = v3_sub(q[MF_P_FOREHEAD], q[MF_P_CHIN]);
    vec3 z = v3_norm(v3_sub(u, v3_scale(x, v3_dot(u, x))));
    vec3 y = v3_cross(z, x);
    float k = span_m / fmaxf(span, 1e-6f);
    for (int i = 0; i < MF_LM; i++) {
        vec3 d = v3_sub(q[i], o);
        out[i][0] = k * v3_dot(d, x), out[i][1] = k * v3_dot(d, y), out[i][2] = k * v3_dot(d, z);
    }
}

// --- One Euro filter --------------------------------------------------------------------------------------------------
typedef struct OneEuro {
    float x, dx;
    bool init;
} OneEuro;
static float oe_alpha(float cutoff, float dt) {
    float tau = 1.0f / (6.2831853f * cutoff);
    return 1.0f / (1.0f + tau / dt);
}
static float oe_filter(OneEuro* f, float x, float dt, float min_cutoff, float beta) {
    if (!f->init || dt <= 0.0f) {
        f->x = x, f->dx = 0.0f, f->init = true;
        return x;
    }
    float dx = (x - f->x) / dt;
    float a_d = oe_alpha(1.0f, dt);
    f->dx = f->dx + a_d * (dx - f->dx);
    float cutoff = min_cutoff + beta * fabsf(f->dx);
    float a = oe_alpha(cutoff, dt);
    f->x = f->x + a * (x - f->x);
    return f->x;
}

void mf_shape_cutoff(int i, float* min_cutoff, float* beta) {
    const char* n = face_arkit_name(i);
    if (strncmp(n, "eyeBlink", 8) == 0 || strncmp(n, "eyeLook", 7) == 0) *min_cutoff = 9.0f, *beta = 3.2f;
    else if (strncmp(n, "jaw", 3) == 0 || (strncmp(n, "mouth", 5) == 0 && strncmp(n, "mouthSmile", 10) != 0 &&
                                           strncmp(n, "mouthFrown", 10) != 0 && strncmp(n, "mouthDimple", 11) != 0))
        *min_cutoff = 4.5f, *beta = 1.8f;
    else *min_cutoff = 2.4f, *beta = 0.9f;
}

void mf_smooth_shapes(float* arkit, const uint8_t* ok, int frames, float rate, int mode) {
    if (!arkit || frames <= 0 || mode == MF_SMOOTH_NONE || rate <= 0) return;
    float* tmp = malloc(sizeof(float) * (size_t)frames * MF_ARKIT); // the values as they came
    if (!tmp) return;
    memcpy(tmp, arkit, sizeof(float) * (size_t)frames * MF_ARKIT);
    if (mode == MF_SMOOTH_WINDOW) { // zero-lag: a centered window of about 50 ms over the tracked frames
        int r = (int)(0.025 * rate + 0.5);
        for (int i = 0; r > 0 && i < frames; i++) {
            if (ok && !ok[i]) continue;
            for (int c = 0; c < MF_ARKIT; c++) {
                float acc = 0;
                int m = 0;
                for (int k = i - r; k <= i + r; k++)
                    if (k >= 0 && k < frames && (!ok || ok[k])) acc += tmp[(size_t)k * MF_ARKIT + c], m++;
                arkit[(size_t)i * MF_ARKIT + c] = acc / (float)m;
            }
        }
        free(tmp);
        return;
    }
    // One Euro per channel over the tracked frames (the frames skipped count as time), forward; and backward too when
    // zero phase is wanted: the mean of the two passes has no lag
    for (int c = 0; c < MF_ARKIT; c++) {
        float mc, be;
        mf_shape_cutoff(c, &mc, &be);
        for (int dir = 0; dir < (mode == MF_SMOOTH_EURO_ZERO ? 2 : 1); dir++) {
            OneEuro f = { 0 };
            int prev = -1;
            for (int s = 0; s < frames; s++) {
                int i = dir ? frames - 1 - s : s;
                if (ok && !ok[i]) continue;
                float dt = prev < 0 ? 0.0f : (float)abs(i - prev) / rate;
                float v = oe_filter(&f, tmp[(size_t)i * MF_ARKIT + c], dt, mc, be);
                arkit[(size_t)i * MF_ARKIT + c] = dir ? 0.5f * (arkit[(size_t)i * MF_ARKIT + c] + v) : v;
                prev = i;
            }
        }
    }
    free(tmp);
}

struct MfTracker {
    MfTrackOptions o;
    MfActor a;
    bool provisional; // the neutral is the first frame's (no calibration)
    bool has_prev;
    float R[9], T[3];
    double t_prev;
    float q_prev[4];
    OneEuro f_q[4], f_T[3], f_shape[MF_ARKIT], f_gaze[2][2], f_ap[2], f_lm[MF_LM][3], f_mid[2][2];
};

void mf_track_defaults(MfTrackOptions* o) {
    memset(o, 0, sizeof *o);
    o->hfov_deg = 60.0f;
    o->geometric_eyes = true;
    o->smooth = true;
    o->min_cutoff = 3.0f, o->beta = 1.5f;
    o->shape_profiles = false;
    o->eye_min_cutoff = 1.0f, o->eye_beta = 0.8f;
}

MfTracker* mf_tracker_new(const MfTrackOptions* o, const MfActor* actor) {
    MfTracker* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    if (o) t->o = *o;
    else mf_track_defaults(&t->o);
    if (actor) t->a = *actor;
    else mf_actor_init(&t->a);
    t->provisional = !t->a.has_neutral;
    return t;
}
void mf_tracker_free(MfTracker* t) { free(t); }
void mf_tracker_reset(MfTracker* t) {
    t->has_prev = false;
    memset(t->f_q, 0, sizeof t->f_q), memset(t->f_T, 0, sizeof t->f_T), memset(t->f_shape, 0, sizeof t->f_shape);
    memset(t->f_gaze, 0, sizeof t->f_gaze), memset(t->f_ap, 0, sizeof t->f_ap), memset(t->f_lm, 0, sizeof t->f_lm);
    memset(t->f_mid, 0, sizeof t->f_mid);
}
const MfActor* mf_tracker_actor(const MfTracker* t) { return &t->a; }

static float mf_focal(const MfTrackOptions* o, int w) {
    if (o->focal_px > 0.0f) return o->focal_px;
    return 0.5f * (float)w / tanf(0.5f * TL_DEG2RAD(o->hfov_deg > 1.0f ? o->hfov_deg : 60.0f));
}

// The head's pose from the stable points: a similarity for the start (weak perspective) unless a previous pose is
// given, then Gauss-Newton on the reprojection (Huber weights). Returns the RMS (px).
static float mf_pose(const MfActor* a, const MocapFace2D* in, float f, float cx, float cy, bool warm, float R[9], float T[3]) {
    float M[MF_STABLE][3], obs[MF_STABLE][3], w[MF_STABLE];
    for (int i = 0; i < MF_STABLE; i++) {
        int p = k_stable[i];
        memcpy(M[i], a->neutral[p], sizeof M[i]);
        obs[i][0] = in->lm[p][0] - cx, obs[i][1] = in->lm[p][1] - cy, obs[i][2] = in->lm[p][2];
        bool corner = p == 133 || p == 362 || p == 33 || p == 263;
        bool cheek = p == 117 || p == 346 || p == 119 || p == 348 || p == 121 || p == 350 || p == 143 || p == 372 || p == 127 || p == 356;
        w[i] = corner ? 0.4f : (cheek ? 0.5f : 1.0f); // the cheeks rise with a smile, the corners with a squint
    }
    if (!warm) {
        float s = 1.0f, t[3];
        mf_similarity((const float (*)[3])M, (const float (*)[3])obs, w, MF_STABLE, true, R, &s, t);
        float Z = f / fmaxf(s, 1e-6f);
        T[0] = t[0] / s, T[1] = t[1] / s, T[2] = Z;
    }
    float rms = 0.0f;
    for (int it = 0; it < 8; it++) {
        double H[6][6] = { { 0 } }, g[6] = { 0 };
        double err2 = 0.0, wsum = 0.0;
        float res[MF_STABLE];
        for (int i = 0; i < MF_STABLE; i++) {
            float rp[3], p[3];
            m3_mulv(R, M[i], rp);
            for (int k = 0; k < 3; k++) p[k] = rp[k] + T[k];
            if (p[2] < 1e-3f) p[2] = 1e-3f;
            float u = f * p[0] / p[2], v = f * p[1] / p[2];
            float ru = u - obs[i][0], rv = v - obs[i][1];
            res[i] = sqrtf(ru * ru + rv * rv);
            float wi = w[i];
            const float huber = 3.0f;
            if (res[i] > huber) wi *= huber / res[i];
            // d(u,v)/dp
            float iz = 1.0f / p[2];
            float J[2][3] = { { f * iz, 0, -f * p[0] * iz * iz }, { 0, f * iz, -f * p[1] * iz * iz } };
            // dp/dw = -[rp]x, dp/dT = I
            float Jw[2][6];
            for (int r = 0; r < 2; r++) {
                // d(exp(w) rp)/dw at 0: column k is e_k x rp
                float c0[3] = { 0, -rp[2], rp[1] }, c1[3] = { rp[2], 0, -rp[0] }, c2[3] = { -rp[1], rp[0], 0 };
                Jw[r][0] = J[r][0] * c0[0] + J[r][1] * c0[1] + J[r][2] * c0[2];
                Jw[r][1] = J[r][0] * c1[0] + J[r][1] * c1[1] + J[r][2] * c1[2];
                Jw[r][2] = J[r][0] * c2[0] + J[r][1] * c2[1] + J[r][2] * c2[2];
                Jw[r][3] = J[r][0], Jw[r][4] = J[r][1], Jw[r][5] = J[r][2];
            }
            float rr[2] = { ru, rv };
            for (int r = 0; r < 2; r++) {
                for (int x = 0; x < 6; x++) {
                    g[x] += wi * Jw[r][x] * rr[r];
                    for (int y = 0; y < 6; y++) H[x][y] += wi * Jw[r][x] * Jw[r][y];
                }
                err2 += wi * rr[r] * rr[r];
            }
            wsum += wi;
        }
        rms = (float)sqrt(err2 / fmax(wsum, 1e-9));
        // solve H d = -g (Cholesky with a little damping)
        double A[6][7];
        for (int x = 0; x < 6; x++) {
            for (int y = 0; y < 6; y++) A[x][y] = H[x][y] + (x == y ? 1e-6 * (H[x][x] + 1.0) : 0.0);
            A[x][6] = -g[x];
        }
        for (int c = 0; c < 6; c++) {
            int piv = c;
            for (int r = c + 1; r < 6; r++)
                if (fabs(A[r][c]) > fabs(A[piv][c])) piv = r;
            if (fabs(A[piv][c]) < 1e-18) break;
            if (piv != c)
                for (int k = 0; k < 7; k++) {
                    double tmp = A[c][k];
                    A[c][k] = A[piv][k], A[piv][k] = tmp;
                }
            for (int r = 0; r < 6; r++) {
                if (r == c) continue;
                double fct = A[r][c] / A[c][c];
                for (int k = c; k < 7; k++) A[r][k] -= fct * A[c][k];
            }
        }
        float d[6];
        for (int x = 0; x < 6; x++) d[x] = fabs(A[x][x]) > 1e-18 ? (float)(A[x][6] / A[x][x]) : 0.0f;
        float dR[9], nR[9];
        rotvec_to_m3(d, dR);
        m3_mul(dR, R, nR);
        memcpy(R, nR, sizeof nR);
        m3_orthonormalize(R);
        T[0] += d[3], T[1] += d[4], T[2] += d[5];
        if (fabsf(d[0]) + fabsf(d[1]) + fabsf(d[2]) < 1e-6f && fabsf(d[3]) + fabsf(d[4]) + fabsf(d[5]) < 1e-7f) break;
    }
    return rms;
}

// Every point into the head's space: its depth from the network's z fitted to the model's depth on the stable points.
static void mf_lift(const MfActor* a, const MocapFace2D* in, float f, float cx, float cy, const float R[9], const float T[3], float (*out)[3]) {
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int n = 0;
    for (int i = 0; i < MF_STABLE; i++) {
        int p = k_stable[i];
        float rp[3];
        m3_mulv(R, a->neutral[p], rp);
        double depth = rp[2] + T[2], z = in->lm[p][2];
        sx += z, sy += depth, sxx += z * z, sxy += z * depth, n++;
    }
    double den = n * sxx - sx * sx;
    double b = den > 1e-9 ? (n * sxy - sx * sy) / den : T[2] / f;
    double nominal = T[2] / f;
    if (!(b > 0.3 * nominal && b < 3.0 * nominal)) b = nominal; // a broken fit: the network's z at the x scale
    double c0 = (sy - b * sx) / n;
    for (int i = 0; i < MF_LM; i++) {
        float Z = (float)(c0 + b * in->lm[i][2]);
        if (Z < 0.05f) Z = 0.05f;
        float P[3] = { (in->lm[i][0] - cx) * Z / f - T[0], (in->lm[i][1] - cy) * Z / f - T[1], Z - T[2] };
        m3_tmulv(R, P, out[i]);
    }
}

static vec3 lmv(const float (*lm)[3], int i) { return v3(lm[i][0], lm[i][1], lm[i][2]); }

// The eyes in the head's space: lid opening (lids' distance / eye width) and the iris center of each eye.
static void mf_eyes(const float (*lm)[3], float ap[2], vec3 iris[2]) {
    // each iris: its center and the 4 points around it, averaged (steadier than the center alone)
    vec3 ia = v3(0, 0, 0), ib = v3(0, 0, 0);
    for (int k = 0; k < 5; k++) ia = v3_add(ia, lmv(lm, MF_P_IRIS_A + k)), ib = v3_add(ib, lmv(lm, MF_P_IRIS_B + k));
    ia = v3_scale(ia, 0.2f), ib = v3_scale(ib, 0.2f);
    for (int e = 0; e < 2; e++) {
        vec3 o = lmv(lm, k_eye_out[e]), in = lmv(lm, k_eye_in[e]);
        vec3 up = v3(0, 0, 0), dn = v3(0, 0, 0);
        for (int k = 0; k < 3; k++) up = v3_add(up, lmv(lm, k_lid_up[e][k])), dn = v3_add(dn, lmv(lm, k_lid_dn[e][k]));
        up = v3_scale(up, 1.0f / 3.0f), dn = v3_scale(dn, 1.0f / 3.0f);
        float width = fmaxf(v3_len(v3_sub(o, in)), 1e-6f);
        // the opening across the eye (Z in the head's space, so a turned head doesn't change it)
        ap[e] = fabsf(up.z - dn.z) / width;
        vec3 mid = v3_scale(v3_add(o, in), 0.5f);
        iris[e] = v3_len(v3_sub(ia, mid)) < v3_len(v3_sub(ib, mid)) ? ia : ib;
    }
}

// The iris in the eye's own frame: from the corners' middle, along the corners (outward) and up (head Z without the
// corners' slope). Errors of the head's pose move the corners with the iris, so they cancel.
// iris_* the iris along the axes, mid_* the corners' middle along them (the caller subtracts, after filtering the middle
// more: two noisy corners would shake the gaze).
static void mf_eye_local(const float (*lm)[3], int e, vec3 iris, float* iris_o, float* iris_u, float* mid_o, float* mid_u) {
    vec3 o = lmv(lm, k_eye_out[e]), in = lmv(lm, k_eye_in[e]);
    vec3 m = v3_scale(v3_add(o, in), 0.5f);
    vec3 ax = v3_norm(v3_sub(o, in));
    vec3 az = v3_norm(v3_sub(v3(0, 0, 1), v3_scale(ax, ax.z)));
    *iris_o = v3_dot(iris, ax), *iris_u = v3_dot(iris, az), *mid_o = v3_dot(m, ax), *mid_u = v3_dot(m, az);
}

static int mf_arkit_index(const char* n) { return face_arkit_find(n); }

// The eyes' ARKit values from the gaze and the lids.
static void mf_eye_shapes(const MfActor* a, const float gaze[2][2], const float ap[2], float* arkit) {
    static const char* const side[2] = { "Right", "Left" };
    char n[48];
    for (int e = 0; e < 2; e++) {
        float yaw = gaze[e][0], pitch = gaze[e][1];
        // out: away from the nose (the left eye's out is + yaw)
        float out = e == 1 ? yaw : -yaw;
        snprintf(n, sizeof n, "eyeLookOut%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, out) / fmaxf(a->gaze_rom[e][1], 0.05f));
        snprintf(n, sizeof n, "eyeLookIn%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, -out) / fmaxf(a->gaze_rom[e][0], 0.05f));
        snprintf(n, sizeof n, "eyeLookUp%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, pitch) / fmaxf(a->gaze_rom[e][2], 0.05f));
        snprintf(n, sizeof n, "eyeLookDown%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, -pitch) / fmaxf(a->gaze_rom[e][3], 0.05f));
        float rel = ap[e];
        float lo = a->aperture_min[e] / fmaxf(a->aperture0[e], 1e-6f), hi = a->aperture_max[e] / fmaxf(a->aperture0[e], 1e-6f);
        snprintf(n, sizeof n, "eyeBlink%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, (1.0f - rel) / fmaxf(1.0f - lo, 0.05f)));
        snprintf(n, sizeof n, "eyeWide%s", side[e]);
        arkit[mf_arkit_index(n)] = fminf(1.0f, fmaxf(0.0f, (rel - 1.0f) / fmaxf(hi - 1.0f, 0.05f)));
    }
}

static void mf_raw_arkit(const MocapFace2D* in, float* raw) { mocap_face_shapes_to_arkit(in->shapes, raw); }

bool mf_track(MfTracker* t, const MocapFace2D* in, int w, int h, double ts, MfFrame* out) {
    memset(out, 0, sizeof *out);
    out->t = ts;
    out->conf = in->presence;
    if (in->presence < 0.3f) return false;
    MfActor* a = &t->a;
    if (!a->has_neutral && t->provisional && a->neutral_frames == 0) {
        // no calibration: this frame is the neutral until one is made
        mf_canonical(in, a->eye_span_m, a->neutral);
        mf_raw_arkit(in, a->shapes0);
        for (int i = 0; i < MF_ARKIT; i++) a->shapes0[i] = 0.0f; // the network's values as they are
        a->neutral_frames = 1;
        float ap[2];
        vec3 iris[2];
        mf_eyes((const float (*)[3])a->neutral, ap, iris);
        for (int e = 0; e < 2; e++) {
            a->aperture0[e] = ap[e];
            a->eye_center[e][0] = iris[e].x, a->eye_center[e][1] = iris[e].y + a->eye_radius, a->eye_center[e][2] = iris[e].z;
        }
    }
    float f = mf_focal(&t->o, w), cx = 0.5f * w, cy = 0.5f * h;
    float R[9], T[3];
    if (t->has_prev) memcpy(R, t->R, sizeof R), memcpy(T, t->T, sizeof T);
    out->fit_px = mf_pose(a, in, f, cx, cy, t->has_prev, R, T);
    if (!(out->fit_px < 0.15f * w) || T[2] <= 0.0f) { // lost: start again from the similarity
        out->fit_px = mf_pose(a, in, f, cx, cy, false, R, T);
        if (!(out->fit_px < 0.15f * w) || T[2] <= 0.0f) return false;
    }
    memcpy(t->R, R, sizeof R), memcpy(t->T, T, sizeof T);
    float dt = t->has_prev ? (float)(ts - t->t_prev) : 0.0f;
    t->has_prev = true;
    t->t_prev = ts;
    // the head (filtered as a quaternion with a continuous sign)
    float q[4];
    m3_to_quat(R, q);
    if (q[0] * t->q_prev[0] + q[1] * t->q_prev[1] + q[2] * t->q_prev[2] + q[3] * t->q_prev[3] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    memcpy(t->q_prev, q, sizeof q);
    bool sm = t->o.smooth && dt > 0.0f;
    if (sm) {
        for (int k = 0; k < 4; k++) q[k] = oe_filter(&t->f_q[k], q[k], dt, t->o.min_cutoff, t->o.beta);
        for (int k = 0; k < 3; k++) T[k] = oe_filter(&t->f_T[k], T[k], dt, t->o.min_cutoff, t->o.beta * 10.0f);
    } else {
        for (int k = 0; k < 4; k++) oe_filter(&t->f_q[k], q[k], 0.0f, 1, 0);
        for (int k = 0; k < 3; k++) oe_filter(&t->f_T[k], T[k], 0.0f, 1, 0);
    }
    float qn = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; k++) q[k] /= qn > 0.0f ? qn : 1.0f;
    quat_to_m3(q, out->R);
    memcpy(out->T, T, sizeof out->T);
    // every point in the head's space (from the unfiltered pose: the points' own filter follows)
    mf_lift(a, in, f, cx, cy, R, t->T, out->lm);
    float span = a->eye_span_m;
    for (int i = 0; i < MF_LM; i++)
        for (int k = 0; k < 3; k++)
            out->lm[i][k] = sm ? span * oe_filter(&t->f_lm[i][k], out->lm[i][k] / span, dt, t->o.min_cutoff, t->o.beta)
                               : (oe_filter(&t->f_lm[i][k], out->lm[i][k] / span, 0.0f, 1, 0), out->lm[i][k]);
    // the network's shapes, calibrated
    mf_raw_arkit(in, out->raw);
    for (int i = 0; i < MF_ARKIT; i++) {
        float v = out->raw[i] - a->shapes0[i];
        float den = a->rom_max[i] > 0.05f ? a->rom_max[i] : 1.0f - a->shapes0[i];
        v = fminf(1.0f, fmaxf(0.0f, v / fmaxf(den, 0.05f)));
        float mc = t->o.min_cutoff, be = t->o.beta;
        if (t->o.shape_profiles) mf_shape_cutoff(i, &mc, &be);
        out->arkit[i] = sm ? fminf(1.0f, fmaxf(0.0f, oe_filter(&t->f_shape[i], v, dt, mc, be)))
                           : (oe_filter(&t->f_shape[i], v, 0.0f, 1, 0), v);
    }
    // the eyes from the points (the unfiltered points: the eyes have their own filter)
    float lm_raw[MF_LM][3];
    mf_lift(a, in, f, cx, cy, R, t->T, lm_raw);
    float ap[2];
    vec3 iris[2];
    mf_eyes((const float (*)[3])lm_raw, ap, iris);
    float ap0[2];
    vec3 iris0[2];
    mf_eyes((const float (*)[3])a->neutral, ap0, iris0);
    for (int e = 0; e < 2; e++) {
        // the 5 iris points' mean sits inside the eyeball's surface (the 4 on the iris' rim are ~0.47 rad off the center):
        // it turns on a sphere 0.92 of the eyeball's radius
        float r = 0.92f * fmaxf(a->eye_radius, 1e-4f), io, iu, mo, mu, io0, iu0, mo0, mu0;
        mf_eye_local((const float (*)[3])lm_raw, e, iris[e], &io, &iu, &mo, &mu);
        mf_eye_local((const float (*)[3])a->neutral, e, iris0[e], &io0, &iu0, &mo0, &mu0);
        if (sm) { // the corners' middle: slow (it only moves with the head's pose error), the iris quick
            mo = oe_filter(&t->f_mid[e][0], mo, dt, 0.4f, 0.0f);
            mu = oe_filter(&t->f_mid[e][1], mu, dt, 0.4f, 0.0f);
        } else {
            oe_filter(&t->f_mid[e][0], mo, 0.0f, 1, 0), oe_filter(&t->f_mid[e][1], mu, 0.0f, 1, 0);
        }
        float o1 = io - mo, u1 = iu - mu, o0 = io0 - mo0, u0 = iu0 - mu0;
        // the eye turns about its vertical axis, then up: the sideways shift is r cos(pitch) sin(yaw)
        float pitch = asinf(fmaxf(-1.0f, fminf(1.0f, (u1 - u0) / r)));
        float out_a = asinf(fmaxf(-1.0f, fminf(1.0f, (o1 - o0) / (r * fmaxf(cosf(pitch), 0.3f)))));
        float yaw = e == 1 ? out_a : -out_a;
        float rel = ap[e] / fmaxf(a->aperture0[e], 1e-6f);
        if (sm) {
            yaw = oe_filter(&t->f_gaze[e][0], yaw, dt, t->o.eye_min_cutoff, t->o.eye_beta);
            pitch = oe_filter(&t->f_gaze[e][1], pitch, dt, t->o.eye_min_cutoff, t->o.eye_beta);
            rel = oe_filter(&t->f_ap[e], rel, dt, t->o.eye_min_cutoff * 2.0f, t->o.eye_beta * 2.0f);
        } else {
            oe_filter(&t->f_gaze[e][0], yaw, 0.0f, 1, 0), oe_filter(&t->f_gaze[e][1], pitch, 0.0f, 1, 0), oe_filter(&t->f_ap[e], rel, 0.0f, 1, 0);
        }
        out->gaze[e][0] = yaw, out->gaze[e][1] = pitch;
        out->aperture[e] = rel;
    }
    if (!t->o.independent_eyes) {
        // both eyes look the same way: their mean, each weighted by how wide it looks in the image (a turned head
        // foreshortens the far eye, whose points are the worst); when they disagree much, the wider one alone
        float wgt[2];
        for (int e = 0; e < 2; e++) {
            float dx = in->lm[k_eye_out[e]][0] - in->lm[k_eye_in[e]][0], dy = in->lm[k_eye_out[e]][1] - in->lm[k_eye_in[e]][1];
            wgt[e] = sqrtf(dx * dx + dy * dy);
        }
        float g[2];
        int wide = wgt[1] > wgt[0] ? 1 : 0;
        for (int d = 0; d < 2; d++) {
            float diff = fabsf(out->gaze[0][d] - out->gaze[1][d]);
            g[d] = diff > 0.15f ? out->gaze[wide][d] : (wgt[0] * out->gaze[0][d] + wgt[1] * out->gaze[1][d]) / fmaxf(wgt[0] + wgt[1], 1e-6f);
        }
        for (int e = 0; e < 2; e++) out->gaze[e][0] = g[0], out->gaze[e][1] = g[1];
    }
    if (t->o.geometric_eyes) mf_eye_shapes(a, out->gaze, out->aperture, out->arkit);
    out->ok = true;
    return true;
}

// --- Calibration ------------------------------------------------------------------------------------------------------
static bool mf_actor_neutral_flat(MfActor* a, const MocapFace2D* frames, int n, char* err, size_t cap);

// The neutral face: first from the image's points as they are (a shape the perspective distorts: the nose is nearer,
// larger), then twice again from every frame's points lifted to 3D through its own head pose (mf_lift: the camera's
// focal length and each point's depth), averaged in the head's space.
bool mf_actor_neutral(MfActor* a, const MocapFace2D* frames, int n, int w, int h, const MfTrackOptions* o, char* err, size_t cap) {
    if (!mf_actor_neutral_flat(a, frames, n, err, cap)) return false;
    MfTrackOptions def;
    if (!o) mf_track_defaults(&def), o = &def;
    float f = mf_focal(o, w), cx = 0.5f * w, cy = 0.5f * h;
    float (*acc)[3] = malloc(MF_LM * sizeof *acc);
    float (*lm)[3] = malloc(MF_LM * sizeof *lm);
    for (int pass = 0; acc && lm && pass < 3; pass++) {
        memset(acc, 0, MF_LM * sizeof *acc);
        int used = 0;
        for (int k = 0; k < n; k++) {
            if (frames[k].presence < 0.5f) continue;
            float R[9], T[3];
            mf_pose(a, &frames[k], f, cx, cy, false, R, T);
            if (!(T[2] > 0.0f)) continue;
            mf_lift(a, &frames[k], f, cx, cy, R, T, lm);
            for (int i = 0; i < MF_LM; i++)
                for (int q = 0; q < 3; q++) acc[i][q] += lm[i][q];
            used++;
        }
        if (!used) break;
        MocapFace2D tmp;
        memset(&tmp, 0, sizeof tmp);
        for (int i = 0; i < MF_LM; i++) tmp.lm[i][0] = acc[i][0] / used, tmp.lm[i][2] = acc[i][1] / used, tmp.lm[i][1] = -acc[i][2] / used;
        mf_canonical(&tmp, a->eye_span_m, a->neutral);
    }
    free(acc), free(lm);
    float ap[2];
    vec3 iris[2];
    mf_eyes((const float (*)[3])a->neutral, ap, iris);
    for (int e = 0; e < 2; e++) {
        a->aperture0[e] = ap[e];
        a->aperture_min[e] = 0.1f * ap[e], a->aperture_max[e] = 1.35f * ap[e];
        a->eye_center[e][0] = iris[e].x, a->eye_center[e][1] = iris[e].y + a->eye_radius, a->eye_center[e][2] = iris[e].z;
    }
    return true;
}

static bool mf_actor_neutral_flat(MfActor* a, const MocapFace2D* frames, int n, char* err, size_t cap) {
    int used = 0;
    float (*mean)[3] = calloc(MF_LM, sizeof *mean);
    float (*c)[3] = malloc(MF_LM * sizeof *c);
    float (*al)[3] = malloc(MF_LM * sizeof *al);
    if (!mean || !c || !al) {
        free(mean), free(c), free(al);
        return snprintf(err, cap, "sem memÃ³ria"), false;
    }
    // generalized Procrustes: each frame canonical, aligned (rotation and translation; the scale is fixed by the eye
    // span) to the running mean of the stable points, averaged; twice
    float shapes[MF_ARKIT] = { 0 };
    for (int pass = 0; pass < 3; pass++) {
        float (*acc)[3] = calloc(MF_LM, sizeof *acc);
        if (!acc) break;
        used = 0;
        memset(shapes, 0, sizeof shapes);
        for (int k = 0; k < n; k++) {
            if (frames[k].presence < 0.5f) continue;
            mf_canonical(&frames[k], a->eye_span_m, c);
            if (pass > 0) {
                float A[MF_STABLE][3], B[MF_STABLE][3], R[9], s, t[3];
                for (int i = 0; i < MF_STABLE; i++) memcpy(A[i], c[k_stable[i]], sizeof A[i]), memcpy(B[i], mean[k_stable[i]], sizeof B[i]);
                mf_similarity((const float (*)[3])A, (const float (*)[3])B, NULL, MF_STABLE, false, R, &s, t);
                for (int i = 0; i < MF_LM; i++) {
                    m3_mulv(R, c[i], al[i]);
                    for (int q = 0; q < 3; q++) al[i][q] += t[q];
                }
            } else {
                memcpy(al, c, MF_LM * sizeof *al);
            }
            for (int i = 0; i < MF_LM; i++)
                for (int q = 0; q < 3; q++) acc[i][q] += al[i][q];
            float raw[MF_ARKIT];
            mf_raw_arkit(&frames[k], raw);
            for (int i = 0; i < MF_ARKIT; i++) shapes[i] += raw[i];
            used++;
        }
        if (used > 0)
            for (int i = 0; i < MF_LM; i++)
                for (int q = 0; q < 3; q++) mean[i][q] = acc[i][q] / used;
        free(acc);
    }
    free(c), free(al);
    if (used == 0) {
        free(mean);
        return snprintf(err, cap, "nenhum quadro com rosto no trecho neutro"), false;
    }
    // the mean back in the canonical frame (its own eye corners and up)
    MocapFace2D tmp;
    memset(&tmp, 0, sizeof tmp);
    for (int i = 0; i < MF_LM; i++) tmp.lm[i][0] = mean[i][0], tmp.lm[i][2] = mean[i][1], tmp.lm[i][1] = -mean[i][2];
    mf_canonical(&tmp, a->eye_span_m, a->neutral);
    free(mean);
    for (int i = 0; i < MF_ARKIT; i++) a->shapes0[i] = shapes[i] / used;
    a->has_neutral = true;
    a->neutral_frames = used;
    float ap[2];
    vec3 iris[2];
    mf_eyes((const float (*)[3])a->neutral, ap, iris);
    for (int e = 0; e < 2; e++) {
        a->aperture0[e] = ap[e];
        a->aperture_min[e] = 0.1f * ap[e], a->aperture_max[e] = 1.35f * ap[e];
        a->eye_center[e][0] = iris[e].x, a->eye_center[e][1] = iris[e].y + a->eye_radius, a->eye_center[e][2] = iris[e].z;
    }
    return true;
}

void mf_actor_rom(MfActor* a, const MfFrame* fr, int n) {
    float rmax[MF_ARKIT] = { 0 }, gmax[2][4] = { { 0 } }, amin[2] = { 1e9f, 1e9f }, amax[2] = { 0, 0 };
    int used = 0;
    for (int k = 0; k < n; k++) {
        if (!fr[k].ok) continue;
        used++;
        for (int i = 0; i < MF_ARKIT; i++) rmax[i] = fmaxf(rmax[i], fr[k].raw[i] - a->shapes0[i]);
        for (int e = 0; e < 2; e++) {
            float out = e == 1 ? fr[k].gaze[e][0] : -fr[k].gaze[e][0], pitch = fr[k].gaze[e][1];
            gmax[e][0] = fmaxf(gmax[e][0], -out), gmax[e][1] = fmaxf(gmax[e][1], out);
            gmax[e][2] = fmaxf(gmax[e][2], pitch), gmax[e][3] = fmaxf(gmax[e][3], -pitch);
            amin[e] = fminf(amin[e], fr[k].aperture[e]), amax[e] = fmaxf(amax[e], fr[k].aperture[e]);
        }
    }
    if (!used) return;
    for (int i = 0; i < MF_ARKIT; i++) a->rom_max[i] = rmax[i] > 0.05f ? rmax[i] : 0.0f;
    for (int e = 0; e < 2; e++) {
        for (int d = 0; d < 4; d++)
            if (gmax[e][d] > 0.05f) a->gaze_rom[e][d] = gmax[e][d];
        if (amin[e] < 0.9f) a->aperture_min[e] = amin[e] * a->aperture0[e];
        if (amax[e] > 1.05f) a->aperture_max[e] = amax[e] * a->aperture0[e];
    }
    a->has_rom = true;
    a->rom_frames = used;
}

// --- Finding the face -------------------------------------------------------------------------------------------------
// A part of the frame enlarged k times (bilinear), RGBA.
static uint8_t* mf_zoom(const MocapImage* img, int x0, int y0, int tw, int th, float k, int* ow, int* oh) {
    int w = (int)(tw * k), h = (int)(th * k);
    uint8_t* out = malloc((size_t)w * h * 4);
    if (!out) return NULL;
    for (int y = 0; y < h; y++) {
        float sy = y0 + (y + 0.5f) / k - 0.5f;
        int iy = (int)floorf(sy);
        float fy = sy - iy;
        for (int x = 0; x < w; x++) {
            float sx = x0 + (x + 0.5f) / k - 0.5f;
            int ix = (int)floorf(sx);
            float fx = sx - ix;
            for (int c = 0; c < 4; c++) {
                float v = 0.0f;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        int px = ix + dx, py = iy + dy;
                        px = px < 0 ? 0 : (px >= img->w ? img->w - 1 : px);
                        py = py < 0 ? 0 : (py >= img->h ? img->h - 1 : py);
                        float wgt = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy);
                        int cc = c < img->channels ? c : -1;
                        float s = cc >= 0 ? img->px[(size_t)py * img->stride + px * img->channels + cc] : 255.0f;
                        v += wgt * s;
                    }
                out[((size_t)y * w + x) * 4 + c] = (uint8_t)(v + 0.5f);
            }
        }
    }
    *ow = w, *oh = h;
    return out;
}

bool mf_find_face(MocapNn* nn, const MocapImage* img, const MocapFace2D* prev, const MocapBody2D* body, MocapFaceRoi* out,
                  const char** how, char* err, size_t cap) {
    const char* dummy;
    if (!how) how = &dummy;
    if (prev && prev->presence > 0.5f) {
        mocap_face_roi_from_landmarks(prev, img->w, img->h, out);
        *how = "pontos";
        return true;
    }
    MocapFaceRoi r[8];
    int n = mocap_nn_face_detect(nn, img, r, 8, err, cap);
    if (n > 0) {
        *out = r[0];
        *how = "detector";
        return true;
    }
    // the body's head before the zoom (the zoom runs the detector on 26 tiles: a face turned away or off the picture
    // cost a third of a second each frame)
    if (body && mocap_face_roi_from_body(body, out)) {
        *how = "corpo";
        return true;
    }
    // a small face: tiles enlarged so that the detector sees them (2x and 3x, half overlapping)
    float best = 0.0f;
    for (int z = 2; z <= 3; z++) {
        int tw = img->w / z, th = img->h / z;
        float k = fminf((float)z, 640.0f / (float)(tw > th ? tw : th));
        if (k < 1.5f) k = 1.5f;
        for (int ty = 0; ty + th <= img->h + th / 2; ty += th / 2)
            for (int tx = 0; tx + tw <= img->w + tw / 2; tx += tw / 2) {
                int x0 = tx + tw > img->w ? img->w - tw : tx, y0 = ty + th > img->h ? img->h - th : ty;
                int zw = 0, zh = 0;
                uint8_t* zp = mf_zoom(img, x0, y0, tw, th, k, &zw, &zh);
                if (!zp) continue;
                MocapImage zi = { zp, zw, zh, zw * 4, 4 };
                int m = mocap_nn_face_detect(nn, &zi, r, 8, err, cap);
                for (int i = 0; i < m; i++)
                    if (r[i].score > best) {
                        best = r[i].score;
                        *out = r[i];
                        out->cx = x0 + (r[i].cx + 0.5f) / k - 0.5f, out->cy = y0 + (r[i].cy + 0.5f) / k - 0.5f;
                        out->w = r[i].w / k, out->h = r[i].h / k;
                    }
                free(zp);
            }
        if (best > 0.0f) {
            *how = "zoom";
            return true;
        }
    }
    *how = "-";
    return false;
}

// --- The take's clock -------------------------------------------------------------------------------------------------
int mf_frames_to_take(const MfFrame* in, int n, double off, double scale, double fps, double duration, double max_gap, MfFrame* out, int cap) {
    int k = 0, j = 0;
    for (; k < cap; k++) {
        double tt = k / fps;
        if (tt > duration + 1e-9) break;
        MfFrame* o = &out[k];
        memset(o, 0, sizeof *o);
        o->t = tt;
        double ts = (tt - off) / scale;
        while (j + 1 < n && in[j + 1].t <= ts) j++;
        if (n == 0 || ts < in[0].t - 1e-9 || ts > in[n - 1].t + 1e-9) continue;
        const MfFrame* a = &in[j];
        const MfFrame* b = j + 1 < n ? &in[j + 1] : a;
        if (!a->ok || !b->ok || b->t - a->t > max_gap) continue;
        float u = b->t > a->t ? (float)((ts - a->t) / (b->t - a->t)) : 0.0f;
        u = fminf(1.0f, fmaxf(0.0f, u));
#define LERP(x, y) ((x) + u * ((y) - (x)))
        for (int i = 0; i < MF_ARKIT; i++) o->arkit[i] = LERP(a->arkit[i], b->arkit[i]), o->raw[i] = LERP(a->raw[i], b->raw[i]);
        for (int i = 0; i < MF_LM; i++)
            for (int c = 0; c < 3; c++) o->lm[i][c] = LERP(a->lm[i][c], b->lm[i][c]);
        for (int e = 0; e < 2; e++) {
            o->gaze[e][0] = LERP(a->gaze[e][0], b->gaze[e][0]), o->gaze[e][1] = LERP(a->gaze[e][1], b->gaze[e][1]);
            o->aperture[e] = LERP(a->aperture[e], b->aperture[e]);
        }
        for (int c = 0; c < 3; c++) o->T[c] = LERP(a->T[c], b->T[c]);
        float qa[4], qb[4];
        m3_to_quat(a->R, qa), m3_to_quat(b->R, qb);
        if (qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3] < 0.0f)
            for (int c = 0; c < 4; c++) qb[c] = -qb[c];
        float q[4], qn = 0.0f;
        for (int c = 0; c < 4; c++) q[c] = LERP(qa[c], qb[c]), qn += q[c] * q[c];
        qn = sqrtf(qn);
        for (int c = 0; c < 4; c++) q[c] /= qn > 0.0f ? qn : 1.0f;
        quat_to_m3(q, o->R);
        o->fit_px = LERP(a->fit_px, b->fit_px), o->conf = LERP(a->conf, b->conf);
#undef LERP
        o->ok = true;
    }
    return k;
}
