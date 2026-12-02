// MC9 (`tlender_tests mocap-clean`): the mocap's cleanup (mocap_clean.h) measured on MC4's bench.
//   1. the pieces: the two bone IK, the quality spans and their reasons, the correction layer (and its track in a
//      take), bridging and redoing a span with continuous edges;
//   2. the body as MC5 gives it (the bench's known walk at 60 fps, 15 mm of noise, 5% holes, the spine and the
//      clavicles not seen): before (MC5's skeleton as merged) and after the cleanup: MPJPE, jerk, foot sliding, lag;
//   3. a punch (a standing actor whose right fist stops on a target at 6 m/s, four times): the peak speed kept, the
//      stop, the overshoot and the error around the impact, with and without keeping the impacts;
//   4. the light physics: a body sunk into the floor, a body leaning with its center of mass off its feet, and that the
//      walk is not made worse;
//   6. a jump: the walk with an arc in its middle: no contact in the flight, the apex kept;
//   5. the body from one camera (MC6, when the bench is there: mocap_bench/completo/estudio): the solver on the true
//      2D and, when `mocap-mono` left them in mocap_bench/mono_resultados, the networks' results: before and after.
// Included by test_core.c after test_mocap_mono.c (uses its mmo_* helpers).
#include "mocap_clean.h"
#include "mocap_hands.h"
#include "mocap_take.h"

#define MCL_RATE 60.0f

// --- Helpers ----------------------------------------------------------------------------------------------------------
// The defaults, changed by TLENDER_CLEAN_OPTS="smooth=120 impacts=0 physics=0 balance=0 feet=0 sigma=4 speed=1.5 blend=120
// blendmax=500 blendspeed=0.8 gate=0 jumps=1 split=0.12 spline=1 floorfeet=0" (to study them)
static void mcl_settings(MocapCleanSettings* s) {
    mocap_clean_settings_default(s);
    mocap_clean_settings_parse(s, getenv("TLENDER_CLEAN_OPTS"));
}

// Frames (joints) as a bench take on times t, to measure
static bool mcl_take(const MocapSkelFrame* f, const double* t, int n, MbTake* k) {
    memset(k, 0, sizeof *k);
    snprintf(k->scene, sizeof k->scene, "limpeza");
    k->joint_count = MBJ_COUNT;
    for (int j = 0; j < MBJ_COUNT; j++) k->joint_id[j] = j;
    k->frames = n;
    k->t = malloc(sizeof(double) * (size_t)n);
    k->joints = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    if (!k->t || !k->joints) return false;
    memcpy(k->t, t, sizeof(double) * (size_t)n);
    for (int i = 0; i < n; i++) memcpy(&k->joints[(size_t)i * MBJ_COUNT * 3], f[i].joints, sizeof(float) * MBJ_COUNT * 3);
    k->duration = t[n - 1];
    return true;
}

typedef struct MclRow {
    char name[64];
    MbMetrics m;
    float under_floor_cm; // the deepest toe tip under the floor
} MclRow;

static void mcl_print(const MclRow* r) {
    printf("    %-34s MPJPE %6.1f  PA %5.1f mm | jerk %7.0f (verdade %5.0f) | pé %5.2f cm | atraso %5.1f ms | sob o chão %4.1f cm\n",
           r->name, r->m.mpjpe_world_mm, r->m.pa_mpjpe_mm, r->m.jerk_result, r->m.jerk_truth, r->m.foot_slide_cm,
           r->m.lag_ms, r->under_floor_cm);
}

static MclRow mcl_measure(const char* name, const MbTake* truth, const MocapSkelFrame* f, const double* t, int n, float floor_z) {
    MclRow r;
    memset(&r, 0, sizeof r);
    snprintf(r.name, sizeof r.name, "%s", name);
    MbTake k;
    if (mcl_take(f, t, n, &k)) mb_metrics_compute(truth, &k, &r.m);
    mb_take_free(&k);
    for (int i = 0; i < n; i++)
        for (int s = 0; s < 2; s++) {
            float d = floor_z - f[i].joints[(s ? MBJ_R_TOE_TIP : MBJ_L_TOE_TIP) * 3 + 2];
            if (d * 100.0f > r.under_floor_cm) r.under_floor_cm = d * 100.0f;
        }
    mcl_print(&r);
    return r;
}

// The longest bone length change against the profile (m): a valid skeleton keeps them
static float mcl_bone_drift(const MocapActorProfile* p, const MocapSkelFrame* f, int n) {
    float worst = 0;
    for (int i = 0; i < n; i++)
        for (int j = 1; j < MBJ_COUNT; j++) {
            int pj = mocap_skel_parent(j);
            const float *a = &f[i].joints[j * 3], *b = &f[i].joints[pj * 3];
            float l = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
            float d = fabsf(l - mocap_skel_bone_length(p, j));
            if (d > worst) worst = d;
        }
    return worst;
}

// The mean joint error of frames [a, b] against the clean joints (m)
static double mcl_span_err(const MocapSkelFrame* f, const float* clean, int a, int b) {
    double e = 0;
    int n = 0;
    for (int i = a; i <= b; i++)
        for (int j = 0; j < MBJ_COUNT; j++, n++) {
            const float *y = &f[i].joints[j * 3], *z = &clean[((size_t)i * MBJ_COUNT + j) * 3];
            e += sqrt((y[0] - z[0]) * (y[0] - z[0]) + (y[1] - z[1]) * (y[1] - z[1]) + (y[2] - z[2]) * (y[2] - z[2]));
        }
    return n ? e / n : 0;
}
// The largest change of speed of any joint from one frame to the next over frames [a, b] (m per frame)
static double mcl_max_d2(const MocapSkelFrame* f, int a, int b) {
    double m = 0;
    for (int i = a; i <= b; i++)
        for (int q = 0; q < MBJ_COUNT * 3; q++) m = fmax(m, fabs(f[i + 1].joints[q] - 2.0 * f[i].joints[q] + f[i - 1].joints[q]));
    return m;
}

// The truth of the walk: the bench's file when it is there, else the same known motion (mb_motion_joints) at 120 Hz,
// the contacts = the foot that is lower and still (the bench's own rule)
static bool mcl_truth(MbTake* k, bool* from_bench, char* dir, size_t cap) {
    char err[512] = "";
    *from_bench = mmo_bench(dir, cap) && mb_take_read(k, dir, "verdade.txt", true, err, sizeof err);
    if (*from_bench) return true;
    memset(k, 0, sizeof *k);
    snprintf(k->scene, sizeof k->scene, "movimento");
    int n = 1441;
    k->duration = 12.0, k->ground_z = 0, k->frames = n, k->joint_count = MBJ_COUNT;
    for (int j = 0; j < MBJ_COUNT; j++) k->joint_id[j] = j;
    k->t = malloc(sizeof(double) * n);
    k->joints = malloc(sizeof(float) * n * MBJ_COUNT * 3);
    k->contact = calloc((size_t)n * 2, 1);
    if (!k->t || !k->joints || !k->contact) return false;
    for (int i = 0; i < n; i++) k->t[i] = i / 120.0, mb_motion_joints(k->t[i], &k->joints[(size_t)i * MBJ_COUNT * 3]);
    for (int i = 0; i < n; i++) {
        const float* J = &k->joints[(size_t)i * MBJ_COUNT * 3];
        const float* P = &k->joints[(size_t)(i > 0 ? i - 1 : i + 1) * MBJ_COUNT * 3];
        for (int s = 0; s < 2; s++) {
            int a = s ? MBJ_R_FOOT : MBJ_L_FOOT, o = s ? MBJ_L_FOOT : MBJ_R_FOOT;
            float sp = hypotf(J[a * 3] - P[a * 3], J[a * 3 + 1] - P[a * 3 + 1]) * 120.0f;
            k->contact[i * 2 + s] = J[a * 3 + 2] <= J[o * 3 + 2] + 0.002f && sp < 0.05f;
        }
    }
    return true;
}

// The truth's joints at rate (frames from 0 to its duration)
static int mcl_resample(const MbTake* truth, float rate, double** t, float** joints) {
    int n = (int)floor(truth->duration * rate) + 1;
    *t = malloc(sizeof(double) * (size_t)n);
    *joints = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    if (!*t || !*joints) return 0;
    for (int i = 0; i < n; i++) {
        bool has[MBJ_COUNT];
        (*t)[i] = i / (double)rate;
        mb_take_joints_at(truth, (*t)[i], &(*joints)[(size_t)i * MBJ_COUNT * 3], has);
    }
    return n;
}

// MC5's input: 15 mm of noise, 5% of the joints missing, the spine, the clavicles, the hips and the neck never seen
static void mcl_noisy(const float* clean, int n, uint32_t seed, float sigma, float* x, float* conf) {
    for (int i = 0; i < n; i++)
        for (int j = 0; j < MBJ_COUNT; j++) {
            size_t q = (size_t)i * MBJ_COUNT + j;
            bool hidden = j == MBJ_HIPS || j == MBJ_SPINE || j == MBJ_CHEST || j == MBJ_UPPER_CHEST || j == MBJ_NECK ||
                          j == MBJ_L_SHOULDER || j == MBJ_R_SHOULDER;
            conf[q] = hidden ? 0.0f : 1.0f;
            if (!hidden && (mmo_gauss((uint32_t)(i * 31 + j), seed + 5u) > 1.645f)) conf[q] = 0.0f; // ~5% holes
            for (int k = 0; k < 3; k++) x[q * 3 + k] = clean[q * 3 + k] + sigma * mmo_gauss((uint32_t)(q * 3 + k), seed);
        }
}

// --- 1. The pieces ----------------------------------------------------------------------------------------------------
static void mcl_rest_frame(const MocapActorProfile* p, MocapSkelFrame* f) {
    memset(f, 0, sizeof *f);
    for (int j = 0; j < MBJ_COUNT; j++) f->rot[j][0] = 1;
    f->root[2] = p->offset[MBJ_HIPS][2];
    mocap_skel_fk(p, f->root, (const float (*)[4])f->rot, f->joints);
}
static void mcl_axis_q(float x, float y, float z, float a, float* q) {
    float s = sinf(a * 0.5f);
    q[0] = cosf(a * 0.5f), q[1] = x * s, q[2] = y * s, q[3] = z * s;
}

static void test_mocap_clean_pieces(void) {
    printf("  as peças:\n");
    MocapActorProfile P;
    mocap_skel_profile_default(&P, 1.75f);
    // the IK: random reachable targets for both legs and both arms
    {
        double worst = 0, rot_worst = 0, bone = 0;
        int reached = 0, tries = 0;
        for (int it = 0; it < 200; it++) {
            MocapSkelFrame f;
            mcl_rest_frame(&P, &f);
            mcl_axis_q(0, 1, 0, 1.1f, f.rot[MBJ_L_UPPER_ARM]);
            mcl_axis_q(0, 1, 0, -1.1f, f.rot[MBJ_R_UPPER_ARM]);
            mcl_axis_q(1, 0, 0, 0.3f, f.rot[MBJ_L_LOWER_LEG]);
            mcl_axis_q(1, 0, 0, 0.3f, f.rot[MBJ_R_LOWER_LEG]);
            mocap_skel_fk(&P, f.root, (const float (*)[4])f.rot, f.joints);
            static const int ch[4][3] = { { MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT }, { MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT },
                                          { MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND }, { MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND } };
            int c = it % 4;
            const float* e = &f.joints[ch[c][2] * 3];
            float tg[3] = { e[0] + 0.15f * mmo_gauss(it, 1), e[1] + 0.15f * mmo_gauss(it, 2), e[2] + 0.15f * mmo_gauss(it, 3) };
            const float* h = &f.joints[ch[c][0] * 3];
            float d = sqrtf((tg[0] - h[0]) * (tg[0] - h[0]) + (tg[1] - h[1]) * (tg[1] - h[1]) + (tg[2] - h[2]) * (tg[2] - h[2]));
            float reach = mocap_skel_bone_length(&P, ch[c][1]) + mocap_skel_bone_length(&P, ch[c][2]);
            if (d > reach * 0.98f) continue;
            // the end's world rotation before
            float g0[4] = { 1, 0, 0, 0 };
            for (int j = ch[c][2]; j >= 0; j = mocap_skel_parent(j)) {
                float t[4];
                mh_quat_mul(f.rot[j], g0, t);
                memcpy(g0, t, sizeof t);
            }
            tries++;
            bool ok = mocap_clean_ik(&P, &f, ch[c][0], ch[c][1], ch[c][2], tg);
            e = &f.joints[ch[c][2] * 3];
            double err = sqrt((e[0] - tg[0]) * (e[0] - tg[0]) + (e[1] - tg[1]) * (e[1] - tg[1]) + (e[2] - tg[2]) * (e[2] - tg[2]));
            if (ok && err < 1e-4) reached++;
            if (err > worst) worst = err;
            float g1[4] = { 1, 0, 0, 0 };
            for (int j = ch[c][2]; j >= 0; j = mocap_skel_parent(j)) {
                float t[4];
                mh_quat_mul(f.rot[j], g1, t);
                memcpy(g1, t, sizeof t);
            }
            double ra = mh_quat_angle(g0, g1);
            if (ra > rot_worst) rot_worst = ra;
            float bd = mcl_bone_drift(&P, &f, 1);
            if (bd > bone) bone = bd;
        }
        printf("    IK de dois ossos: %d de %d alvos alcançados, maior erro %.3f mm, giro da ponta %.4f°, osso %.4f mm\n",
               reached, tries, worst * 1000.0, rot_worst * 57.29578, bone * 1000.0);
        CHECK(tries > 50 && reached == tries, "mocap-clean: IK alcançou %d de %d", reached, tries);
        CHECK(rot_worst < 1e-3 && bone < 1e-5, "mocap-clean: IK mudou a ponta (%.5f rad) ou um osso (%.6f m)", rot_worst, bone);
    }
    // quality: occlusion, out of the frame, blurred, low confidence
    {
        int F = 600;
        float* conf = malloc(sizeof(float) * F * MBJ_COUNT);
        uint8_t* flags = calloc((size_t)F * MBJ_COUNT, 1);
        float* sharp = malloc(sizeof(float) * F);
        if (conf && flags && sharp) {
            for (int i = 0; i < F; i++) {
                sharp[i] = 0.9f;
                for (int j = 0; j < MBJ_COUNT; j++) {
                    float c = 0.92f + 0.05f * mmo_gauss(i, j);
                    if (j == MBJ_HIPS || j == MBJ_SPINE || j == MBJ_CHEST || j == MBJ_UPPER_CHEST) c = 0; // never given
                    if (i >= 100 && i < 180 && j >= MBJ_L_SHOULDER && j <= MBJ_R_HAND_TIP) c = 0.05f; // arms behind the body
                    if (i >= 250 && i < 330 && j >= MBJ_L_UPPER_LEG) c = 0.1f, flags[i * MBJ_COUNT + j] = MCQ_F_OUT_OF_FRAME;
                    if (i >= 520 && i < 570 && c > 0) c = 0.3f;
                    conf[i * MBJ_COUNT + j] = c;
                }
                if (i >= 400 && i < 470) sharp[i] = 0.12f;
            }
            McQualityInput qi = { F, MCL_RATE, conf, flags, sharp, NULL };
            McSpan sp[32];
            float score[600];
            int n = mocap_quality_spans(&qi, NULL, score, sp, 32);
            const struct { int a, b, reason; const char* name; } want[] = {
                { 100, 179, MCQ_R_OCCLUSION, "oclusão" }, { 250, 329, MCQ_R_OUT_OF_FRAME, "fora do quadro" },
                { 400, 469, MCQ_R_BLUR, "desfocado" }, { 520, 569, MCQ_R_LOW_CONF, "baixa confiança" } };
            printf("    qualidade: %d trechos:", n);
            for (int i = 0; i < n && i < 32; i++)
                printf(" [%d-%d %s%s%s]", sp[i].first, sp[i].last, sp[i].level == MCQ_GREEN ? "verde" : (sp[i].level == MCQ_YELLOW ? "amarelo" : "vermelho"),
                       sp[i].reason ? " " : "", sp[i].reason ? mocap_quality_reason_label(sp[i].reason) : "");
            printf("\n");
            for (size_t w = 0; w < sizeof want / sizeof want[0]; w++) {
                bool found = false;
                for (int i = 0; i < n && i < 32; i++)
                    if (sp[i].level != MCQ_GREEN && abs(sp[i].first - want[w].a) <= 8 && abs(sp[i].last - want[w].b) <= 8 &&
                        sp[i].reason == want[w].reason)
                        found = true;
                CHECK(found, "mocap-clean: qualidade: o trecho %s (%d-%d) não foi achado com o motivo certo", want[w].name, want[w].a, want[w].b);
            }
            CHECK(n == 9, "mocap-clean: qualidade: %d trechos (esperados 9)", n);
        }
        free(conf), free(flags), free(sharp);
        // the sharpness of an image: a checkerboard against the same blurred
        uint8_t img[64 * 64], blur[64 * 64];
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) img[y * 64 + x] = ((x / 4 + y / 4) & 1) ? 220 : 30;
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                int s = 0, c = 0;
                for (int dy = -3; dy <= 3; dy++)
                    for (int dx = -3; dx <= 3; dx++)
                        if (y + dy >= 0 && y + dy < 64 && x + dx >= 0 && x + dx < 64) s += img[(y + dy) * 64 + x + dx], c++;
                blur[y * 64 + x] = (uint8_t)(s / c);
            }
        float s1 = mocap_quality_sharpness(img, 64, 64, 64, 0, 0, 64, 64), s2 = mocap_quality_sharpness(blur, 64, 64, 64, 0, 0, 64, 64);
        printf("    nitidez: nítida %.2f, desfocada %.2f\n", s1, s2);
        CHECK(s1 > 0.9f && s2 < 0.4f, "mocap-clean: nitidez %.2f / %.2f", s1, s2);
    }
    // the correction layer: a key on the head, one on the root; the take underneath untouched; kept in a take
    {
        int F = 200;
        MocapSkelFrame* base = malloc(sizeof(MocapSkelFrame) * F);
        MocapSkelFrame* out = malloc(sizeof(MocapSkelFrame) * F);
        if (base && out) {
            for (int i = 0; i < F; i++) {
                mcl_rest_frame(&P, &base[i]);
                mcl_axis_q(0, 0, 1, 0.3f * sinf(i * 0.05f), base[i].rot[MBJ_HEAD]);
                base[i].root[0] = 0.01f * i;
                mocap_skel_fk(&P, base[i].root, (const float (*)[4])base[i].rot, base[i].joints);
            }
            MocapSkelFrame keep = base[100];
            McLayer L;
            mocap_layer_init(&L, "correcao", 30);
            float want[4], root_want[3] = { base[100].root[0], base[100].root[1] + 0.05f, base[100].root[2] };
            mcl_axis_q(1, 0, 0, 0.35f, want);
            CHECK(mocap_layer_key_rotation(&L, base, 100, MBJ_HEAD, want), "mocap-clean: chave");
            CHECK(mocap_layer_key_root(&L, base, 100, root_want), "mocap-clean: chave da raiz");
            mocap_layer_apply(&P, &L, 1, base, F, out);
            float ang = mh_quat_angle(out[100].rot[MBJ_HEAD], want);
            float far = mh_quat_angle(out[20].rot[MBJ_HEAD], base[20].rot[MBJ_HEAD]);
            double jump = 0;
            for (int i = 1; i + 1 < F; i++) { // the largest second difference of the head top: no jumps
                double s = 0;
                for (int k = 0; k < 3; k++) {
                    double d2 = out[i + 1].joints[MBJ_HEAD_TOP * 3 + k] - 2.0 * out[i].joints[MBJ_HEAD_TOP * 3 + k] + out[i - 1].joints[MBJ_HEAD_TOP * 3 + k];
                    s += d2 * d2;
                }
                if (sqrt(s) > jump) jump = sqrt(s);
            }
            printf("    camada de correção: na chave %.4f°, raiz %.1f mm, longe (quadro 20) %.4f°, maior 2ª diferença %.2f mm, "
                   "original intacto %s\n", ang * 57.29578, (out[100].root[1] - base[100].root[1]) * 1000.0f, far * 57.29578, jump * 1000.0,
                   memcmp(&keep, &base[100], sizeof keep) == 0 ? "sim" : "NÃO");
            CHECK(ang < 1e-3f && fabsf(out[100].root[1] - root_want[1]) < 1e-5f, "mocap-clean: a camada não deu a pose da chave");
            CHECK(far < 1e-6f, "mocap-clean: a camada mexeu longe da chave");
            CHECK(jump < 0.004, "mocap-clean: a camada salta (%.2f mm)", jump * 1000.0);
            CHECK(memcmp(&keep, &base[100], sizeof keep) == 0, "mocap-clean: a camada mudou o original");
            // weight 0.5 halfway; off = nothing
            L.weight = 0.5f;
            mocap_layer_apply(&P, &L, 1, base, F, out);
            float half = mh_quat_angle(out[100].rot[MBJ_HEAD], base[100].rot[MBJ_HEAD]), full = mh_quat_angle(want, base[100].rot[MBJ_HEAD]);
            CHECK(fabsf(half - full * 0.5f) < 1e-3f, "mocap-clean: peso 0,5 deu %.3f de %.3f", half, full);
            L.weight = 1.0f;
            // in a take and back
            MocapTake take;
            mocap_take_init(&take);
            McLayer back;
            bool ok = mocap_layer_to_take(&L, &take) && mocap_layer_from_take(&back, &take, "correcao");
            CHECK(ok && back.count == L.count && back.falloff == L.falloff && memcmp(back.keys, L.keys, sizeof(McKey) * L.count) == 0,
                  "mocap-clean: a camada não voltou igual do take");
            if (ok) mocap_layer_free(&back);
            mocap_take_free(&take);
            CHECK(mocap_layer_remove_key(&L, 100, MBJ_HEAD) && L.count == 1, "mocap-clean: tirar a chave");
            mocap_layer_free(&L);
        }
        free(base), free(out);
    }
}

// --- 2/4. The walk (MC5's body) ---------------------------------------------------------------------------------------
typedef struct MclWalk {
    int n;
    double* t;
    float *clean, *noisy, *conf;
    MocapActorProfile P;
} MclWalk;

static void mcl_walk_free(MclWalk* w) { free(w->t), free(w->clean), free(w->noisy), free(w->conf); }

static bool mcl_walk(const MbTake* truth, MclWalk* w) {
    memset(w, 0, sizeof *w);
    w->n = mcl_resample(truth, MCL_RATE, &w->t, &w->clean);
    if (!w->n) return false;
    w->noisy = malloc(sizeof(float) * (size_t)w->n * MBJ_COUNT * 3);
    w->conf = malloc(sizeof(float) * (size_t)w->n * MBJ_COUNT);
    if (!w->noisy || !w->conf) return false;
    mcl_noisy(w->clean, w->n, 9001u, 0.015f, w->noisy, w->conf);
    // the actor's profile: what MC5's calibration measures (from the clean joints here)
    return mocap_skel_profile_measure(&w->P, w->clean, NULL, w->n, 0);
}

static MocapSkelFrame* mcl_fit(const MclWalk* w, const float* joints, const float* conf, bool smooth) {
    MocapSkelSettings s;
    mocap_skel_settings_default(&s, MCL_RATE);
    s.smooth = smooth, s.use_floor = true, s.floor_z = 0;
    MocapSkelResult r;
    if (!mocap_skel_fit(&w->P, joints, conf, w->n, &s, &r)) return NULL;
    return r.f; // the caller frees
}

static void test_mocap_clean_walk(const MbTake* truth, const MclWalk* w) {
    printf("  o corpo do MC5 (o andar do banco a 60 qps, ruído de 15 mm, 5%% de buracos, coluna e clavículas não vistas):\n");
    MocapSkelFrame* before = mcl_fit(w, w->noisy, w->conf, true);
    MocapSkelFrame* raw = mcl_fit(w, w->noisy, w->conf, false);
    MocapSkelFrame* exact = mcl_fit(w, w->clean, NULL, false);
    if (!before || !raw || !exact) {
        CHECK(false, "mocap-clean: o esqueleto do MC5 falhou");
        free(before), free(raw), free(exact);
        return;
    }
    MclRow rb = mcl_measure("antes: esqueleto do MC5 (suavizado)", truth, before, w->t, w->n, 0);
    mcl_measure("esqueleto sem suavizar", truth, raw, w->t, w->n, 0);
    MocapCleanSettings s;
    mcl_settings(&s);
    MocapCleanResult r, r2, r3, r4, r5;
    bool ok = mocap_clean_from_joints(&w->P, w->noisy, w->conf, w->n, MCL_RATE, NULL, NULL, 0.0f, &s, &r);
    CHECK(ok, "mocap-clean: a limpeza falhou");
    if (!ok) {
        free(before), free(raw), free(exact);
        return;
    }
    MclRow ra = mcl_measure("depois: limpeza (das juntas)", truth, r.f, w->t, w->n, 0);
    {
        int tp = 0, fp = 0, fn = 0;
        for (int i = 0; truth->contact && i < w->n; i++) {
            int tf = (int)lround(w->t[i] * 120.0);
            if (tf >= truth->frames) continue;
            for (int sd = 0; sd < 2; sd++) {
                bool x = r.contact[(size_t)i * MCL_LIMBS + sd], y = truth->contact[tf * 2 + sd];
                tp += x && y, fp += x && !y, fn += !x && y;
            }
        }
        double f1 = tp ? 2.0 * tp / (2.0 * tp + fp + fn) : 0.0;
        printf("      contatos dos pés achados: F1 %.2f contra a verdade\n", f1);
        CHECK(f1 > 0.8, "mocap-clean: contatos dos pés F1 %.2f", f1);
    }
    printf("      %d impactos, %d travas (maior correção %.1f cm), equilíbrio: %d quadros fora antes, %d depois "
           "(maior desvio %.1f cm), %.0f ms\n", r.impact_count, r.locks, r.lock_max_m * 100.0f, r.balance_frames,
           r.balance_frames_after, r.balance_max_m * 100.0f, r.seconds * 1000.0);
    MocapCleanInput in = { &w->P, w->n, MCL_RATE, before, w->conf, NULL, NULL, 0.0f };
    mocap_clean_run(&in, &s, &r2);
    printf("      ruído das juntas: %.1f mm (o esqueleto do MC5 suavizado: %.1f mm, não suavizado de novo)\n",
           mocap_clean_noise(w->noisy, w->n) * 1000.0f, r2.noise_mm);
    mcl_measure("limpeza sobre o MC5 suavizado", truth, r2.f, w->t, w->n, 0);
    in.f = raw;
    mocap_clean_run(&in, &s, &r5);
    mcl_measure("limpeza sobre o esqueleto sem suavizar", truth, r5.f, w->t, w->n, 0);
    MocapCleanSettings s3 = s;
    s3.physics = false;
    mocap_clean_from_joints(&w->P, w->noisy, w->conf, w->n, MCL_RATE, NULL, NULL, 0.0f, &s3, &r3);
    MclRow rnp = mcl_measure("limpeza sem física", truth, r3.f, w->t, w->n, 0);
    MocapCleanSettings s4 = s;
    s4.lock_feet = false;
    mocap_clean_from_joints(&w->P, w->noisy, w->conf, w->n, MCL_RATE, NULL, NULL, 0.0f, &s4, &r4);
    mcl_measure("limpeza sem travar os pés", truth, r4.f, w->t, w->n, 0);
    // the truth itself through the cleanup (does it hurt a perfect take?)
    MocapCleanResult rt;
    mocap_clean_from_joints(&w->P, w->clean, NULL, w->n, MCL_RATE, NULL, NULL, 0.0f, &s, &rt);
    MclRow re = mcl_measure("a verdade pela limpeza", truth, rt.f, w->t, w->n, 0);
    MclRow rx = mcl_measure("a verdade no esqueleto", truth, exact, w->t, w->n, 0);
    printf("      a verdade: equilíbrio %d quadros fora (de %d), %d travas, %d impactos\n", rt.balance_frames, w->n, rt.locks,
           rt.impact_count);
    float drift = mcl_bone_drift(&w->P, r.f, w->n);
    printf("      ossos: maior mudança de comprimento %.4f mm\n", drift * 1000.0f);
    CHECK(drift < 1e-4f, "mocap-clean: um osso mudou %.3f mm", drift * 1000.0f);
    CHECK(ra.m.foot_slide_cm < rb.m.foot_slide_cm * 0.4, "mocap-clean: pé %.2f cm (antes %.2f)", ra.m.foot_slide_cm, rb.m.foot_slide_cm);
    CHECK(ra.m.mpjpe_world_mm < rb.m.mpjpe_world_mm * 1.15, "mocap-clean: MPJPE %.1f (antes %.1f)", ra.m.mpjpe_world_mm, rb.m.mpjpe_world_mm);
    CHECK(ra.m.jerk_result < rb.m.jerk_result * 1.15, "mocap-clean: jerk %.0f (verdade %.0f, antes %.0f)", ra.m.jerk_result,
          ra.m.jerk_truth, rb.m.jerk_result);
    CHECK(fabs(ra.m.lag_ms) < 5.0, "mocap-clean: atraso %.1f ms", ra.m.lag_ms);
    CHECK(ra.under_floor_cm < 0.2f, "mocap-clean: %.1f cm sob o chão", ra.under_floor_cm);
    CHECK(re.m.mpjpe_world_mm < rx.m.mpjpe_world_mm + 8.0, "mocap-clean: a limpeza piora a verdade (%.1f mm)", re.m.mpjpe_world_mm);
    CHECK(fabs(rnp.m.mpjpe_world_mm - ra.m.mpjpe_world_mm) < 10.0, "mocap-clean: a física muda demais o andar (%.1f x %.1f mm)",
          rnp.m.mpjpe_world_mm, ra.m.mpjpe_world_mm);

    // redo and bridge a span: frames 300-345 ruined (a turn of the hips, the arms thrown), then fixed: bridged (a short
    // loss, 300-315: a bridge cannot know a step it did not see) or fitted again (the whole span)
    {
        int a = 300, b = 345, bb = 315;
        MocapSkelFrame* bad = malloc(sizeof(MocapSkelFrame) * (size_t)w->n);
        MocapSkelFrame* fixed = malloc(sizeof(MocapSkelFrame) * (size_t)w->n);
        float* ruined = malloc(sizeof(float) * (size_t)w->n * MBJ_COUNT * 3);
        if (bad && ruined && fixed) {
            memcpy(bad, r.f, sizeof(MocapSkelFrame) * (size_t)w->n);
            memcpy(ruined, w->noisy, sizeof(float) * (size_t)w->n * MBJ_COUNT * 3);
            for (int i = a; i <= b; i++) {
                bad[i].root[0] += 0.25f * sinf((i - a) * 0.7f);
                mcl_axis_q(0, 0, 1, 1.2f * sinf((i - a) * 0.4f), bad[i].rot[MBJ_HIPS]);
                mcl_axis_q(1, 0, 0, 2.0f, bad[i].rot[MBJ_L_UPPER_ARM]);
                mocap_skel_fk(&w->P, bad[i].root, (const float (*)[4])bad[i].rot, bad[i].joints);
                for (int q = 0; q < MBJ_COUNT * 3; q++) ruined[(size_t)i * MBJ_COUNT * 3 + q] += 0.08f * mmo_gauss(i, q + 77u);
            }
            double typ = mcl_max_d2(r.f, a - 60, b + 60); // the cleaned take's own largest change of speed nearby
            memcpy(fixed, r.f, sizeof(MocapSkelFrame) * (size_t)w->n); // only 300-315 lost here
            memcpy(&fixed[a], &bad[a], sizeof(MocapSkelFrame) * (size_t)(bb - a + 1));
            mocap_clean_bridge(&w->P, fixed, w->n, a, bb);
            double eb = mcl_span_err(bad, w->clean, a, bb), ef = mcl_span_err(fixed, w->clean, a, bb);
            double edge = mcl_max_d2(fixed, a - 3, bb + 3);
            printf("    ponte num trecho perdido (%d-%d): erro %.0f → %.0f mm; maior mudança de velocidade nas bordas %.2f mm/quadro "
                   "(o take perto: %.2f)\n", a, bb, eb * 1000.0, ef * 1000.0, edge * 1000.0, typ * 1000.0);
            CHECK(ef < eb * 0.35 && ef < 0.08, "mocap-clean: a ponte não consertou (%.0f → %.0f mm)", eb * 1000.0, ef * 1000.0);
            CHECK(edge < typ * 1.5 + 0.002, "mocap-clean: a ponte salta nas bordas (%.2f mm/quadro)", edge * 1000.0);
            // redo: the span fitted again from joints with noise there, more smoothing, spliced in
            memcpy(fixed, bad, sizeof(MocapSkelFrame) * (size_t)w->n);
            MocapSkelSettings ss;
            mocap_skel_settings_default(&ss, MCL_RATE);
            ss.smooth_ms = 120.0f, ss.use_floor = true;
            bool rok = mocap_clean_redo(&w->P, fixed, w->n, ruined, w->conf, a, b, &ss, 100.0f);
            double eb2 = mcl_span_err(bad, w->clean, a, b), er = mcl_span_err(fixed, w->clean, a, b);
            double jump = mcl_max_d2(fixed, a - 10, b + 10); // the ease is outside [a, b]
            printf("    refazer o trecho (%d-%d) com outra suavização: erro %.0f → %.0f mm; maior mudança de velocidade %.2f mm/quadro\n",
                   a, b, eb2 * 1000.0, er * 1000.0, jump * 1000.0);
            CHECK(rok && er < eb2 * 0.5, "mocap-clean: refazer não consertou (%.0f mm)", er * 1000.0);
            CHECK(jump < typ * 2.0 + 0.003, "mocap-clean: refazer salta nas bordas (%.2f mm/quadro)", jump * 1000.0);
        }
        free(bad), free(ruined), free(fixed);
    }
    mocap_clean_result_free(&r), mocap_clean_result_free(&r2), mocap_clean_result_free(&r3), mocap_clean_result_free(&r4);
    mocap_clean_result_free(&r5), mocap_clean_result_free(&rt);
    free(before), free(raw), free(exact);
}

// --- 3. The punch -----------------------------------------------------------------------------------------------------
#define MCL_PUNCHES 4
static const double k_punch_t[MCL_PUNCHES] = { 1.5, 2.6, 3.7, 4.8 }; // the impacts (s)

// The standing actor: hips swaying a little over planted feet, the left arm down, the right in guard and punching
static int mcl_punch_take(const MocapActorProfile* P, MocapSkelFrame** out, double** times, float strike[MCL_PUNCHES][3],
                          float dir[MCL_PUNCHES][3]) {
    int n = (int)(6.0 * MCL_RATE);
    MocapSkelFrame* f = malloc(sizeof(MocapSkelFrame) * (size_t)n);
    double* t = malloc(sizeof(double) * (size_t)n);
    if (!f || !t) {
        free(f), free(t);
        return 0;
    }
    MocapSkelFrame rest;
    mcl_rest_frame(P, &rest);
    float ankle[2][3];
    memcpy(ankle[0], &rest.joints[MBJ_L_FOOT * 3], sizeof ankle[0]);
    memcpy(ankle[1], &rest.joints[MBJ_R_FOOT * 3], sizeof ankle[1]);
    for (int i = 0; i < n; i++) {
        double tt = i / (double)MCL_RATE;
        t[i] = tt;
        MocapSkelFrame* g = &f[i];
        *g = rest;
        g->root[0] = 0.03f * sinf((float)(2.0 * TL_PI * 0.3 * tt));
        g->root[1] = 0.02f * sinf((float)(2.0 * TL_PI * 0.2 * tt));
        g->root[2] = rest.root[2] - 0.03f;
        mcl_axis_q(0, 1, 0, 1.2f, g->rot[MBJ_L_UPPER_ARM]);
        mcl_axis_q(0, 0, 1, -0.4f, g->rot[MBJ_L_LOWER_ARM]);
        mcl_axis_q(0, 1, 0, -1.2f, g->rot[MBJ_R_UPPER_ARM]);
        mcl_axis_q(0, 0, 1, 0.4f, g->rot[MBJ_R_LOWER_ARM]);
        mocap_skel_fk(P, g->root, (const float (*)[4])g->rot, g->joints);
        mocap_clean_ik(P, g, MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, ankle[0]);
        mocap_clean_ik(P, g, MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, ankle[1]);
        // the right wrist: from the arm down to the guard (0.8-1.2 s), then the punches
        const float* sh = &g->joints[MBJ_R_UPPER_ARM * 3];
        float down[3], guard[3] = { sh[0] + 0.08f, sh[1] - 0.12f, sh[2] - 0.12f }, hit[3] = { sh[0] + 0.03f, sh[1] - 0.47f, sh[2] };
        memcpy(down, &g->joints[MBJ_R_HAND * 3], sizeof down);
        double u = (tt - 0.8) / 0.4;
        float wgt = (float)(u <= 0 ? 0 : (u >= 1 ? 1 : u * u * (3 - 2 * u)));
        float tg[3];
        for (int k = 0; k < 3; k++) tg[k] = down[k] + (guard[k] - down[k]) * wgt;
        for (int p = 0; p < MCL_PUNCHES; p++) {
            double ti = k_punch_t[p], s = -1;
            if (tt >= ti - 0.12 && tt < ti) s = ((tt - (ti - 0.12)) / 0.12) * ((tt - (ti - 0.12)) / 0.12); // speeding up
            else if (tt >= ti && tt < ti + 0.08) s = 1;                                                // stopped on the target
            else if (tt >= ti + 0.08 && tt < ti + 0.38) {                                               // back to the guard
                double v = (tt - ti - 0.08) / 0.30;
                s = 1.0 - v * v * (3 - 2 * v);
            }
            if (s >= 0)
                for (int k = 0; k < 3; k++) tg[k] = guard[k] + (hit[k] - guard[k]) * (float)s;
            if (fabs(tt - ti) < 0.5 / MCL_RATE) {
                memcpy(strike[p], hit, sizeof hit);
                float l = 0;
                for (int k = 0; k < 3; k++) dir[p][k] = hit[k] - guard[k], l += dir[p][k] * dir[p][k];
                for (int k = 0; k < 3; k++) dir[p][k] /= sqrtf(l);
            }
        }
        mocap_clean_ik(P, g, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND, tg);
    }
    *out = f, *times = t;
    return n;
}

typedef struct MclPunch {
    double peak_ratio, stop_speed, overshoot_cm, err_mm, impact_dt_ms;
    int found;
} MclPunch;

static double mcl_hand_speed(const MocapSkelFrame* f, int n, int i) {
    int a = i > 0 ? i - 1 : i, b = i + 1 < n ? i + 1 : i;
    const float *p = &f[a].joints[MBJ_R_HAND * 3], *q = &f[b].joints[MBJ_R_HAND * 3];
    return sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2])) * MCL_RATE / (b - a);
}

static MclPunch mcl_punch_measure(const char* name, const MocapSkelFrame* truth, const MocapSkelFrame* f, int n,
                                  const float strike[MCL_PUNCHES][3], const float dir[MCL_PUNCHES][3], const McImpact* imp, int nimp) {
    MclPunch m;
    memset(&m, 0, sizeof m);
    for (int p = 0; p < MCL_PUNCHES; p++) {
        int ci = (int)lround(k_punch_t[p] * MCL_RATE);
        double pk_t = 0, pk_r = 0, stop = 0, over = 0, err = 0;
        int ns = 0, ne = 0;
        for (int i = ci - 6; i <= ci; i++) pk_t = fmax(pk_t, mcl_hand_speed(truth, n, i)), pk_r = fmax(pk_r, mcl_hand_speed(f, n, i));
        for (int i = ci + 1; i <= ci + 4; i++) stop += mcl_hand_speed(f, n, i), ns++;
        for (int i = ci; i <= ci + 6; i++) {
            const float* h = &f[i].joints[MBJ_R_HAND * 3];
            over = fmax(over, (h[0] - strike[p][0]) * dir[p][0] + (h[1] - strike[p][1]) * dir[p][1] + (h[2] - strike[p][2]) * dir[p][2]);
        }
        for (int i = ci - 6; i <= ci + 6; i++) {
            const float *h = &f[i].joints[MBJ_R_HAND * 3], *g = &truth[i].joints[MBJ_R_HAND * 3];
            err += sqrt((h[0] - g[0]) * (h[0] - g[0]) + (h[1] - g[1]) * (h[1] - g[1]) + (h[2] - g[2]) * (h[2] - g[2])), ne++;
        }
        // the frame of the largest drop of speed (where the result stops)
        int best = ci;
        double drop = -1;
        for (int i = ci - 6; i <= ci + 6; i++) {
            double d = mcl_hand_speed(f, n, i - 1) - mcl_hand_speed(f, n, i + 1);
            if (d > drop) drop = d, best = i;
        }
        m.peak_ratio += pk_r / pk_t / MCL_PUNCHES;
        m.stop_speed += stop / ns / MCL_PUNCHES;
        m.overshoot_cm += over * 100.0 / MCL_PUNCHES;
        m.err_mm += err / ne * 1000.0 / MCL_PUNCHES;
        m.impact_dt_ms += fabs((best - ci) * 1000.0 / MCL_RATE) / MCL_PUNCHES;
        for (int k = 0; imp && k < nimp; k++)
            if (imp[k].joint == MBJ_R_HAND && abs(imp[k].frame - ci) <= 3) {
                m.found++;
                break;
            }
    }
    printf("    %-34s pico %3.0f%% | velocidade depois do impacto %4.2f m/s | passa do alvo %4.1f cm | erro perto %5.1f mm | "
           "parada a %4.1f ms\n", name, m.peak_ratio * 100.0, m.stop_speed, m.overshoot_cm, m.err_mm, m.impact_dt_ms);
    if (imp) printf("      impactos achados: %d de %d socos, %d no total\n", m.found, MCL_PUNCHES, nimp);
    return m;
}

static void test_mocap_clean_punch(void) {
    printf("  o golpe (soco que para no alvo a ~6 m/s, 4 vezes; 60 qps, ruído de 15 mm):\n");
    MocapActorProfile P;
    mocap_skel_profile_default(&P, 1.75f);
    MocapSkelFrame* truth = NULL;
    double* t = NULL;
    float strike[MCL_PUNCHES][3], dir[MCL_PUNCHES][3];
    int n = mcl_punch_take(&P, &truth, &t, strike, dir);
    if (!n) return;
    float* clean = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    float* noisy = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    float* conf = malloc(sizeof(float) * (size_t)n * MBJ_COUNT);
    if (clean && noisy && conf) {
        for (int i = 0; i < n; i++) memcpy(&clean[(size_t)i * MBJ_COUNT * 3], truth[i].joints, sizeof(float) * MBJ_COUNT * 3);
        mcl_noisy(clean, n, 4242u, 0.015f, noisy, conf);
        for (int i = 0; i < n * MBJ_COUNT; i++) // no holes here (the punch is what is measured)
            if (i % MBJ_COUNT != MBJ_HIPS && i % MBJ_COUNT != MBJ_SPINE && i % MBJ_COUNT != MBJ_CHEST && i % MBJ_COUNT != MBJ_UPPER_CHEST &&
                i % MBJ_COUNT != MBJ_NECK && i % MBJ_COUNT != MBJ_L_SHOULDER && i % MBJ_COUNT != MBJ_R_SHOULDER)
                conf[i] = 1.0f;
        float vmax = 0;
        for (int i = 1; i + 1 < n; i++) vmax = fmaxf(vmax, (float)mcl_hand_speed(truth, n, i));
        printf("    verdade: maior velocidade do punho %.1f m/s\n", vmax);
        MocapSkelSettings ss;
        mocap_skel_settings_default(&ss, MCL_RATE);
        ss.use_floor = true;
        MocapSkelResult sm, raw;
        bool ok = mocap_skel_fit(&P, noisy, conf, n, &ss, &sm);
        ss.smooth = false;
        ok = ok && mocap_skel_fit(&P, noisy, conf, n, &ss, &raw);
        CHECK(ok, "mocap-clean: o esqueleto falhou no soco");
        if (ok) {
            mcl_punch_measure("verdade", truth, truth, n, strike, dir, NULL, 0);
            MclPunch b = mcl_punch_measure("antes: esqueleto do MC5 (suavizado)", truth, sm.f, n, strike, dir, NULL, 0);
            mcl_punch_measure("esqueleto sem suavizar", truth, raw.f, n, strike, dir, NULL, 0);
            MocapCleanSettings s;
            mcl_settings(&s);
            // the feet held where they stand (the standing actor), the hands free
            MocapCleanResult r, r0;
            s.keep_impacts = false;
            mocap_clean_from_joints(&P, noisy, conf, n, MCL_RATE, NULL, NULL, 0.0f, &s, &r0);
            MclPunch z = mcl_punch_measure("limpeza sem guardar impactos", truth, r0.f, n, strike, dir, NULL, 0);
            s.keep_impacts = true;
            mocap_clean_from_joints(&P, noisy, conf, n, MCL_RATE, NULL, NULL, 0.0f, &s, &r);
            MclPunch a = mcl_punch_measure("depois: limpeza (impactos guardados)", truth, r.f, n, strike, dir, r.impacts, r.impact_count);
            CHECK(a.found >= MCL_PUNCHES - 1, "mocap-clean: %d de %d impactos achados", a.found, MCL_PUNCHES);
            int extra = 0;
            for (int k = 0; k < r.impact_count; k++) {
                bool near = false;
                for (int p = 0; p < MCL_PUNCHES; p++) near |= abs(r.impacts[k].frame - (int)lround(k_punch_t[p] * MCL_RATE)) <= 3;
                extra += !near;
            }
            printf("      impactos fora dos socos: %d\n", extra);
            CHECK(extra <= 2, "mocap-clean: %d impactos falsos", extra);
            CHECK(a.peak_ratio > b.peak_ratio + 0.03, "mocap-clean: pico %.0f%% (antes %.0f%%)", a.peak_ratio * 100.0, b.peak_ratio * 100.0);
            CHECK(a.stop_speed < b.stop_speed * 0.85, "mocap-clean: depois do impacto %.2f m/s (antes %.2f)", a.stop_speed, b.stop_speed);
            CHECK(a.overshoot_cm < b.overshoot_cm + 0.3, "mocap-clean: passa do alvo %.1f cm (antes %.1f)", a.overshoot_cm, b.overshoot_cm);
            CHECK(a.err_mm < z.err_mm, "mocap-clean: erro perto do golpe %.1f mm (sem guardar %.1f)", a.err_mm, z.err_mm);
            CHECK(a.impact_dt_ms <= 17.0, "mocap-clean: a parada a %.1f ms do impacto", a.impact_dt_ms);
            mocap_clean_result_free(&r), mocap_clean_result_free(&r0);
        }
        mocap_skel_result_free(&sm), mocap_skel_result_free(&raw);
    }
    free(clean), free(noisy), free(conf), free(truth), free(t);
}

// --- 4. The light physics ---------------------------------------------------------------------------------------------
static void test_mocap_clean_physics(void) {
    printf("  a física leve:\n");
    MocapActorProfile P;
    mocap_skel_profile_default(&P, 1.75f);
    MocapSkelFrame* f = NULL;
    double* t = NULL;
    float strike[MCL_PUNCHES][3], dir[MCL_PUNCHES][3];
    int n = mcl_punch_take(&P, &f, &t, strike, dir);
    if (!n) return;
    MocapSkelFrame* bad = malloc(sizeof(MocapSkelFrame) * (size_t)n);
    if (bad) {
        // sunk: the whole body 6 cm down over 1 s; leaning: the hips 12 cm forward and the back bent 0.7 rad forward over
        // 1 s (the feet where they were): the center of mass well ahead of the toes
        memcpy(bad, f, sizeof(MocapSkelFrame) * (size_t)n);
        for (int i = 60; i < 120; i++) {
            double u = (i - 60) / 60.0;
            bad[i].root[2] -= (float)(0.06 * sin(TL_PI * u));
            mocap_skel_fk(&P, bad[i].root, (const float (*)[4])bad[i].rot, bad[i].joints);
        }
        for (int i = 200; i < 320; i++) { // 0.4 s in, 1.2 s held, 0.4 s out
            double u = (i - 200) / 120.0, amt = 1.0 - cos(TL_PI * fmin(1.0, fmin(u, 1.0 - u) / 0.2));
            amt *= 0.5;
            float ank[2][3];
            memcpy(ank[0], &bad[i].joints[MBJ_L_FOOT * 3], sizeof ank[0]);
            memcpy(ank[1], &bad[i].joints[MBJ_R_FOOT * 3], sizeof ank[1]);
            bad[i].root[1] -= (float)(0.14 * amt);
            mcl_axis_q(1, 0, 0, (float)(0.9 * amt), bad[i].rot[MBJ_SPINE]);
            mocap_skel_fk(&P, bad[i].root, (const float (*)[4])bad[i].rot, bad[i].joints);
            mocap_clean_ik(&P, &bad[i], MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, ank[0]);
            mocap_clean_ik(&P, &bad[i], MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, ank[1]);
        }
        uint8_t* con = malloc((size_t)n * MCL_LIMBS);
        for (int i = 0; con && i < n; i++) con[i * MCL_LIMBS] = con[i * MCL_LIMBS + 1] = 1, con[i * MCL_LIMBS + 2] = con[i * MCL_LIMBS + 3] = 0;
        MocapCleanSettings s;
        mcl_settings(&s);
        s.filter = false;
        MocapCleanInput in = { &P, n, MCL_RATE, bad, NULL, con, NULL, 0.0f };
        MocapCleanResult r, r0;
        bool ok = con && mocap_clean_run(&in, &s, &r);
        s.physics = false;
        ok = ok && mocap_clean_run(&in, &s, &r0);
        CHECK(ok, "mocap-clean: física: a limpeza falhou");
        if (ok) {
            float under_b = 0, under_a = 0, under_n = 0, lean_b = 0, lean_a = 0;
            for (int i = 0; i < n; i++)
                for (int j = 0; j < MBJ_COUNT; j++) {
                    under_b = fmaxf(under_b, -bad[i].joints[j * 3 + 2]);
                    under_a = fmaxf(under_a, -r.f[i].joints[j * 3 + 2]);
                    under_n = fmaxf(under_n, -r0.f[i].joints[j * 3 + 2]);
                }
            for (int i = 236; i < 284; i++) { // the CoM ahead of the toes (m), while the lean is held
                float cb[3], ca[3];
                mocap_clean_com(bad[i].joints, cb);
                mocap_clean_com(r.f[i].joints, ca);
                float toes = fminf(bad[i].joints[MBJ_L_TOE_TIP * 3 + 1], bad[i].joints[MBJ_R_TOE_TIP * 3 + 1]);
                lean_b = fmaxf(lean_b, toes - cb[1]);
                lean_a = fmaxf(lean_a, toes - ca[1]);
            }
            printf("    afundado 6 cm: ponto mais fundo %.1f cm → %.1f cm (sem física %.1f cm); com as margens das juntas %.1f cm\n",
                   under_b * 100.0f, under_a * 100.0f, under_n * 100.0f, r.floor_max_m * 100.0f);
            printf("    inclinado (quadris 14 cm, costas 0,9 rad): centro de massa à frente dos dedos %.1f → %.1f cm; quadros fora do apoio %d → %d "
                   "(maior desvio dos quadris %.1f cm)\n", lean_b * 100.0f, lean_a * 100.0f, r.balance_frames,
                   r.balance_frames_after, r.balance_max_m * 100.0f);
            CHECK(under_b > 0.02f && under_a < 0.002f, "mocap-clean: algo atravessa o chão (%.1f cm)", under_a * 100.0f);
            CHECK(r.balance_frames > 10 && r.balance_frames_after < r.balance_frames / 3, "mocap-clean: equilíbrio %d → %d quadros",
                  r.balance_frames, r.balance_frames_after);
            CHECK(lean_b > 0.05f && lean_a < 0.035f, "mocap-clean: o centro de massa não voltou (%.1f → %.1f cm)", lean_b * 100.0f, lean_a * 100.0f);
            // the feet stay planted (the holds after the shift)
            float slide = 0;
            for (int i = 1; i < n; i++)
                for (int sd = 0; sd < 2; sd++) {
                    const float *a = &r.f[i].joints[(sd ? MBJ_R_TOES : MBJ_L_TOES) * 3], *b = &r.f[0].joints[(sd ? MBJ_R_TOES : MBJ_L_TOES) * 3];
                    slide = fmaxf(slide, hypotf(a[0] - b[0], a[1] - b[1]));
                }
            printf("    os pés plantados: maior deslize %.2f mm\n", slide * 1000.0f);
            CHECK(slide < 0.002f, "mocap-clean: os pés deslizaram %.1f mm", slide * 1000.0f);
            mocap_clean_result_free(&r), mocap_clean_result_free(&r0);
        }
        free(con);
    }
    free(bad), free(f), free(t);
}

// --- 5. MC6 (one camera) --------------------------------------------------------------------------------------------
// One result of the body from one camera (joints, contacts or NULL) cleaned and measured
static void mcl_mono_one(const char* name, const MbTake* truth, const double* t, const float* joints, const uint8_t* feet, int n,
                         float rate) {
    MocapActorProfile P;
    if (!mocap_skel_profile_measure(&P, joints, NULL, n, 0)) {
        CHECK(false, "mocap-clean: %s: perfil", name);
        return;
    }
    // before: the joints as MC6 gives them
    MbTake k;
    memset(&k, 0, sizeof k);
    k.joint_count = MBJ_COUNT, k.frames = n, k.t = (double*)t, k.joints = (float*)joints;
    for (int j = 0; j < MBJ_COUNT; j++) k.joint_id[j] = j;
    MbMetrics mb;
    mb_metrics_compute(truth, &k, &mb);
    char label[96];
    snprintf(label, sizeof label, "%s antes", name);
    MclRow rb;
    memset(&rb, 0, sizeof rb);
    snprintf(rb.name, sizeof rb.name, "%s", label);
    rb.m = mb;
    for (int i = 0; i < n; i++)
        rb.under_floor_cm = fmaxf(rb.under_floor_cm, -100.0f * fminf(joints[((size_t)i * MBJ_COUNT + MBJ_L_TOE_TIP) * 3 + 2], joints[((size_t)i * MBJ_COUNT + MBJ_R_TOE_TIP) * 3 + 2]));
    mcl_print(&rb);
    uint8_t* con = NULL;
    if (feet && (con = malloc((size_t)n * MCL_LIMBS))) mocap_clean_contacts_from_feet(feet, n, con);
    MocapCleanSettings cs;
    mcl_settings(&cs);
    MocapCleanResult r;
    if (mocap_clean_from_joints(&P, joints, NULL, n, rate, con, NULL, 0.0f, &cs, &r)) {
        snprintf(label, sizeof label, "%s depois", name);
        MclRow ra = mcl_measure(label, truth, r.f, t, n, 0);
        int tp = 0, fp = 0, fn = 0;
        for (int i = 0; truth->contact && i < n; i++) {
            int tf = (int)lround(t[i] * 120.0); // the truth's grid is 120 Hz from 0
            if (tf < 0 || tf >= truth->frames) continue;
            for (int sd = 0; sd < 2; sd++) {
                bool x = r.contact[(size_t)i * MCL_LIMBS + sd], y = truth->contact[tf * 2 + sd];
                tp += x && y, fp += x && !y, fn += !x && y;
            }
        }
        double f1 = tp ? 2.0 * tp / (2.0 * tp + fp + fn) : 0.0;
        printf("      ruído %.1f mm, %d impactos, %d travas, contatos F1 %.2f (%s), equilíbrio %d → %d quadros, %.0f ms\n", r.noise_mm,
               r.impact_count, r.locks, f1, feet ? "do MC6" : "achados aqui", r.balance_frames, r.balance_frames_after,
               r.seconds * 1000.0);
        // MC6 already holds the feet by its own contacts: the cleanup must not make them worse (with contacts this poorly
        // found, F1 < 0.5, the holds are not trusted: only reported)
        if (f1 >= 0.5) CHECK(ra.m.foot_slide_cm < rb.m.foot_slide_cm * 1.1 + 1.0, "mocap-clean: %s: pé %.2f cm (antes %.2f)", name, ra.m.foot_slide_cm, rb.m.foot_slide_cm);
        CHECK(ra.m.mpjpe_world_mm < rb.m.mpjpe_world_mm * 1.08 + 3.0, "mocap-clean: %s: MPJPE %.1f (antes %.1f)", name, ra.m.mpjpe_world_mm, rb.m.mpjpe_world_mm);
        CHECK(ra.under_floor_cm < 0.2f, "mocap-clean: %s: %.1f cm sob o chão", name, ra.under_floor_cm);
        mocap_clean_result_free(&r);
    }
    free(con);
}

static void test_mocap_clean_mono(const MbTake* truth) {
    printf("  o corpo com uma câmera (MC6), alinhado à verdade por giro e deslocamento:\n");
    // the solver on the true 2D (+2 px) of cam1 and cam2
    for (int si = 0; si < truth->source_count; si++) {
        const MbSource* s = &truth->src[si];
        if (s->kind != MB_SRC_FIXED || !s->uv || !s->cam || (strcmp(s->name, "cam1") && strcmp(s->name, "cam2"))) continue;
        int F = s->frame_count;
        float* obs = calloc((size_t)F * MMP_COUNT * 3, sizeof(float));
        double* t = malloc(sizeof(double) * (size_t)F);
        if (!obs || !t) {
            free(obs), free(t);
            return;
        }
        for (int f = 0; f < F; f++) {
            t[f] = mmo_take_time(s, f);
            for (int j = 0; j < MBJ_COUNT; j++) {
                const float* uv = s->uv + ((size_t)f * MBJ_COUNT + j) * 2;
                if (uv[0] < 0 || uv[0] >= s->width || uv[1] < 0 || uv[1] >= s->height) continue;
                float* o = obs + ((size_t)f * MMP_COUNT + j) * 3;
                o[0] = uv[0] + 2.0f * mmo_gauss((uint32_t)(f * 64 + j), 11u + si);
                o[1] = uv[1] + 2.0f * mmo_gauss((uint32_t)(f * 64 + j), 977u + si);
                o[2] = 1.0f;
            }
        }
        MocapMonoInput in = { 0 };
        in.frames = F, in.t = t, in.obs = obs;
        mmo_lens(s, &in.lens, false);
        MocapMonoSettings set;
        mmo_settings(&set);
        MocapMonoResult r;
        char err[256] = "";
        if (mocap_mono_solve(&in, &set, &r, err, sizeof err)) {
            MbTake k;
            if (mmo_take(&r, &k)) {
                double yaw, shift;
                mmo_align(truth, &k, &yaw, &shift);
                char name[64];
                snprintf(name, sizeof name, "%s 2D verdadeiro", s->name);
                mcl_mono_one(name, truth, k.t, k.joints, r.contact, F, (float)s->fps_nominal);
                mb_take_free(&k);
            }
            mocap_mono_result_free(&r);
        } else {
            CHECK(false, "mocap-clean: mono %s: %s", s->name, err);
        }
        free(obs), free(t);
    }
    // the networks' results that mocap-mono left (the joints only: the contacts found here)
    const char* files[] = { "cam1_redes_alta.txt", "cam2_redes_alta.txt", "cam1_ao_vivo.txt" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        MbTake k;
        char err[256];
        if (!mb_take_read(&k, "mocap_bench/mono_resultados", files[i], false, err, sizeof err)) continue;
        if (k.joint_count == MBJ_COUNT && k.frames > 30) {
            float rate = (float)(1.0 / (k.t[1] - k.t[0]));
            char name[64];
            snprintf(name, sizeof name, "%.*s", (int)(strlen(files[i]) - 4), files[i]);
            mcl_mono_one(name, truth, k.t, k.joints, NULL, k.frames, rate);
        }
        mb_take_free(&k);
    }
}

// --- 6. A jump: the walk with an arc (every joint raised by a parabola, 35 cm high over 0.5 s) in its middle --------------
static void test_mocap_clean_jump(const MbTake* truth, const MclWalk* w) {
    printf("  o salto (o andar com um arco de 35 cm em 0,5 s no meio; ruído de 15 mm; os contatos do andar dados, como uma fonte\n"
           "    que não viu o salto):\n");
    int n = w->n, a = n / 2 - 15, b = n / 2 + 15; // 31 frames at 60 qps
    float* clean = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    float* noisy = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    float* conf = malloc(sizeof(float) * (size_t)n * MBJ_COUNT);
    uint8_t* fl = malloc((size_t)n);
    uint8_t* given = calloc((size_t)n * MCL_LIMBS, 1);
    if (!clean || !noisy || !conf || !fl || !given) {
        free(clean), free(noisy), free(conf), free(fl), free(given);
        return;
    }
    memcpy(clean, w->clean, sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    for (int i = a; i <= b; i++) {
        double u = 2.0 * (i - a) / (double)(b - a) - 1.0, lift = 0.35 * (1.0 - u * u);
        for (int j = 0; j < MBJ_COUNT; j++) clean[((size_t)i * MBJ_COUNT + j) * 3 + 2] += (float)lift;
    }
    mcl_noisy(clean, n, 777u, 0.015f, noisy, conf);
    for (int i = 0; truth->contact && i < n; i++) { // the walk's true contacts, the jump not in them
        int tf = (int)lround(w->t[i] * 120.0);
        if (tf >= 0 && tf < truth->frames)
            for (int sd = 0; sd < 2; sd++) given[(size_t)i * MCL_LIMBS + sd] = truth->contact[tf * 2 + sd];
    }
    int nf = mocap_clean_flight(clean, n, MCL_RATE, fl), in_arc = 0;
    for (int i = 0; i < n; i++) in_arc += fl[i] && i >= a && i <= b;
    printf("    voo achado na verdade: %d quadros (%d dentro do arco de %d)\n", nf, in_arc, b - a + 1);
    CHECK(in_arc >= (b - a + 1) / 2 && nf - in_arc <= 6, "mocap-clean: o voo: %d quadros, %d no arco", nf, in_arc);
    for (int keep = 0; keep < 2; keep++) {
        MocapCleanSettings s;
        mcl_settings(&s);
        s.keep_jumps = keep != 0;
        MocapCleanResult r;
        if (!mocap_clean_from_joints(&w->P, noisy, conf, n, MCL_RATE, given, NULL, 0.0f, &s, &r)) continue;
        int con = 0;
        double apex = -1, apex_t = -1, err = 0;
        for (int i = a; i <= b; i++) {
            double u = 2.0 * (i - a) / (double)(b - a) - 1.0;
            if (0.35 * (1.0 - u * u) >= 0.05) con += r.contact[(size_t)i * MCL_LIMBS] || r.contact[(size_t)i * MCL_LIMBS + 1];
            apex = fmax(apex, r.f[i].joints[MBJ_HIPS * 3 + 2]), apex_t = fmax(apex_t, clean[((size_t)i * MBJ_COUNT + MBJ_HIPS) * 3 + 2]);
            for (int sd = 0; sd < 2; sd++) {
                int j = sd ? MBJ_R_TOES : MBJ_L_TOES;
                err += fabs(r.f[i].joints[j * 3 + 2] - clean[((size_t)i * MBJ_COUNT + j) * 3 + 2]) / (2.0 * (b - a + 1));
            }
        }
        printf("    %-22s contatos no arco %d quadros, pico do quadril %.1f cm da verdade, altura dos pés no arco %.1f cm de erro, %d quadros em voo\n",
               keep ? "salto guardado:" : "sem guardar o salto:", con, 100.0 * (apex - apex_t), 100.0 * err, r.flight_frames);
        if (keep) {
            CHECK(con == 0, "mocap-clean: o salto: %d quadros com contato no arco", con);
            CHECK(fabs(apex - apex_t) < 0.04, "mocap-clean: o salto: o pico do quadril a %.1f cm", 100.0 * (apex - apex_t));
            CHECK(err < 0.03, "mocap-clean: o salto: os pés no arco a %.1f cm da altura certa", 100.0 * err);
        }
        mocap_clean_result_free(&r);
    }
    free(clean), free(noisy), free(conf), free(fl), free(given);
}

static void test_mocap_clean_all(void) {
    printf("MC9: a limpeza do mocap (mocap-clean)\n");
    test_mocap_clean_pieces();
    MbTake truth;
    bool bench = false;
    char dir[1024];
    if (!mcl_truth(&truth, &bench, dir, sizeof dir)) {
        CHECK(false, "mocap-clean: sem memória para a verdade");
        return;
    }
    printf("  verdade: %s (%.1f s)\n", bench ? dir : "o movimento do banco (mb_motion_joints), sem os vídeos", truth.duration);
    MclWalk w;
    if (mcl_walk(&truth, &w)) test_mocap_clean_walk(&truth, &w), test_mocap_clean_jump(&truth, &w);
    else CHECK(false, "mocap-clean: o andar");
    mcl_walk_free(&w);
    test_mocap_clean_punch();
    test_mocap_clean_physics();
    if (bench) test_mocap_clean_mono(&truth);
    else printf("  sem o banco renderizado (tlender_tests mocap-metrics completo mocap_bench/completo 0): o MC6 pulado\n");
    mb_take_free(&truth);
}
