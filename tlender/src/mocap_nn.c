#include "mocap_nn.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "face_rig.h"
#include "i18n.h"
#include "mocap_models.h"
#include "platform.h"

// A network run in fixed-size batches: DirectML builds a much faster graph for fixed shapes (tlender_tests
// bench-mocap-nn; RTX 3060: RTMW-m 17.8 -> 4.7 ms at batch 1, 2.6 ms per person at 8; RTMW-x is best at 1-2), so a
// session of batch 1 and one of the network's good batch size (opened on the first need), the last batch padded when
// it is at least half full. On the CPU one session takes any batch.
typedef struct NnBatched {
    char path[1024];
    const char* dim;  // the free dimension's name ("batch" in MMDeploy's models, "N" in the converted ones)
    NnDevice dev;
    int big;          // the good batch size (1: only batch 1)
    bool dynamic;     // one session for any size (the CPU)
    NnSession *s1, *sb;
} NnBatched;

static bool nb_open(NnBatched* b, const char* path, const char* dim, NnDevice dev, int big, char* err, size_t cap) {
    snprintf(b->path, sizeof b->path, "%s", path);
    b->dim = dim, b->big = big;
    b->s1 = nn_open_fixed(path, dev, 0, dim, 1, err, cap);
    if (!b->s1) return false;
    b->dev = nn_device(b->s1);
    if (b->dev == NN_DEVICE_GPU) return true;
    nn_close(b->s1); // the CPU: the free batch
    b->s1 = nn_open_file(path, b->dev, 0, err, cap);
    b->dynamic = true;
    return b->s1 != NULL;
}

static void nb_close(NnBatched* b) {
    nn_close(b->s1), nn_close(b->sb);
    b->s1 = b->sb = NULL;
}

// The size of the next run for `left` items (the run then holds min(left, size) real ones)
static int nb_next(const NnBatched* b, int left, int cap) {
    if (b->dynamic) return left < cap ? left : cap;
    if (b->big > 1 && left > 1 && left * 2 >= b->big) return b->big; // one alone: batch 1 (cheaper than padding)
    return 1;
}

static NnSession* nb_session(NnBatched* b, int size, char* err, size_t cap) {
    if (b->dynamic || size == 1) return b->s1;
    if (!b->sb) b->sb = nn_open_fixed(b->path, b->dev, 0, b->dim, size, err, cap);
    return b->sb;
}

#define MAX_BATCH 32 // the most per run (memory: 32 x 3 x 384 x 288 floats = 42 MB)

struct MocapNn {
    NnSession *det, *face_det, *face_bs; // fixed shapes already / the two small face networks (on the CPU: as fast)
    NnBatched body, face_lm;
    NnBatched body3d;   // RTMW3D (MOCAP_NN_BODY3D): the 133 points with a depth each
    int det_w, det_h;   // the detector's input (square)
    int body_w, body_h; // the body's input (192 x 256 or 288 x 384)
    int body3d_w, body3d_h;
    float* buf;         // the batch being prepared
    size_t buf_n;
    double t[5];
    char device[48];
};

static const char* const k_shape_names[MOCAP_FACE_SHAPES] = {
    "_neutral",         "browDownLeft",       "browDownRight",       "browInnerUp",     "browOuterUpLeft",
    "browOuterUpRight", "cheekPuff",          "cheekSquintLeft",     "cheekSquintRight", "eyeBlinkLeft",
    "eyeBlinkRight",    "eyeLookDownLeft",    "eyeLookDownRight",    "eyeLookInLeft",   "eyeLookInRight",
    "eyeLookOutLeft",   "eyeLookOutRight",    "eyeLookUpLeft",       "eyeLookUpRight",  "eyeSquintLeft",
    "eyeSquintRight",   "eyeWideLeft",        "eyeWideRight",        "jawForward",      "jawLeft",
    "jawOpen",          "jawRight",           "mouthClose",          "mouthDimpleLeft", "mouthDimpleRight",
    "mouthFrownLeft",   "mouthFrownRight",    "mouthFunnel",         "mouthLeft",       "mouthLowerDownLeft",
    "mouthLowerDownRight", "mouthPressLeft",  "mouthPressRight",     "mouthPucker",     "mouthRight",
    "mouthRollLower",   "mouthRollUpper",     "mouthShrugLower",     "mouthShrugUpper", "mouthSmileLeft",
    "mouthSmileRight",  "mouthStretchLeft",   "mouthStretchRight",   "mouthUpperUpLeft", "mouthUpperUpRight",
    "noseSneerLeft",    "noseSneerRight",
};

// The 146 face points the blendshape model reads (MediaPipe's face_blendshapes_graph.cc, kLandmarksSubsetIdxs)
static const short k_bs_idx[146] = {
    0,   1,   4,   5,   6,   7,   8,   10,  13,  14,  17,  21,  33,  37,  39,  40,  46,  52,  53,  54,  55,  58,
    61,  63,  65,  66,  67,  70,  78,  80,  81,  82,  84,  87,  88,  91,  93,  95,  103, 105, 107, 109, 127, 132,
    133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163, 168, 172, 173,
    176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283, 284, 285, 288, 291,
    293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334, 336, 338, 356, 361, 362,
    365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386, 387, 388, 389, 390, 397, 398, 400, 402, 405,
    409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477,
};

const char* mocap_face_shape_name(int i) { return i >= 0 && i < MOCAP_FACE_SHAPES ? k_shape_names[i] : ""; }

void mocap_face_shapes_to_arkit(const float mp[MOCAP_FACE_SHAPES], float arkit[52]) {
    for (int i = 0; i < FACE_ARKIT_COUNT && i < 52; i++) arkit[i] = 0.0f;
    for (int i = 1; i < MOCAP_FACE_SHAPES; i++) {
        int k = face_arkit_find(k_shape_names[i]);
        if (k >= 0 && k < 52) arkit[k] = mp[i];
    }
}

static float* buf_get(MocapNn* m, size_t n) {
    if (m->buf_n < n) {
        float* b = realloc(m->buf, n * sizeof(float));
        if (!b) return NULL;
        m->buf = b, m->buf_n = n;
    }
    return m->buf;
}

void mocap_nn_close(MocapNn* m) {
    if (!m) return;
    nn_close(m->det), nn_close(m->face_det), nn_close(m->face_bs);
    nb_close(&m->body), nb_close(&m->face_lm), nb_close(&m->body3d);
    free(m->buf);
    free(m);
}

static bool model_file(const char* id, const char* file, char* p, size_t pcap, char* err, size_t cap) {
    const MocapModelInfo* mi = mocap_model_find(id);
    if (!mi || !mocap_model_installed(mi)) {
        snprintf(err, cap, TR("O modelo %s não está instalado (baixe em Preferências > IA > Modelos do mocap por vídeo)."), mi ? mi->name : id);
        return false;
    }
    mocap_model_path(mi, file, p, pcap);
    return true;
}

static NnSession* open_model(const char* id, const char* file, NnDevice dev, char* err, size_t cap) {
    char p[1200];
    return model_file(id, file, p, sizeof p, err, cap) ? nn_open_file(p, dev, 0, err, cap) : NULL;
}

// The time of one run of the light body network (batch 1) on a device, the median of 5 after 2 warm-ups; < 0: it
// does not start there.
static double time_device(const char* path, NnDevice dev) {
    char err[256];
    NnSession* s = nn_open_fixed(path, dev, 0, "batch", 1, err, sizeof err);
    if (!s || nn_device(s) != dev) {
        nn_close(s);
        return -1.0;
    }
    int64_t shape[NN_MAX_DIMS];
    int nd = nn_input_shape(s, 0, shape);
    shape[0] = 1;
    size_t n = (size_t)nn_numel(shape, nd);
    float* x = calloc(n ? n : 1, sizeof(float));
    double t[7];
    bool ok = x != NULL;
    for (int i = 0; i < 7 && ok; i++) {
        NnTensor in = { nn_input_name(s, 0), x, { 0 }, nd, NN_F32 };
        for (int k = 0; k < nd; k++) in.shape[k] = shape[k];
        NnOutput o[2] = { { .name = nn_output_name(s, 0), .alloc = true }, { .name = nn_output_name(s, 1), .alloc = true } };
        double t0 = tl_time_seconds();
        ok = nn_run(s, &in, 1, o, 2, err, sizeof err);
        t[i] = tl_time_seconds() - t0;
        free(o[0].data), free(o[1].data);
    }
    free(x);
    nn_close(s);
    if (!ok) return -1.0;
    for (int i = 2; i < 7; i++) // sort the 5 measured
        for (int j = i + 1; j < 7; j++)
            if (t[j] < t[i]) {
                double q = t[i];
                t[i] = t[j], t[j] = q;
            }
    return t[4];
}

NnDevice mocap_nn_best_device(bool remeasure, char* report, size_t cap) {
    char dir[1024], p[1200], line[256];
    mocap_models_dir(dir, sizeof dir);
    snprintf(p, sizeof p, "%s/best_device.txt", dir);
    if (!nn_runtime_load(NULL, NULL, 0)) return NN_DEVICE_AUTO;
    FILE* f = remeasure ? NULL : tl_fopen(p, "rb");
    if (f) { // "<device> <runtime version>": measured once per runtime
        int d = -1;
        char ver[64] = "";
        bool got = fgets(line, sizeof line, f) && sscanf(line, "%d %63s", &d, ver) == 2;
        fclose(f);
        if (got && d >= NN_DEVICE_CPU && d <= NN_DEVICE_XNNPACK && strcmp(ver, nn_runtime_version()) == 0) {
            if (report) snprintf(report, cap, "%s", line);
            return (NnDevice)d;
        }
    }
    char err[256];
    if (!model_file("body-rtmw-m", NULL, p, sizeof p, err, sizeof err)) return NN_DEVICE_AUTO;
#ifdef __ANDROID__
    const NnDevice cand[3] = { NN_DEVICE_GPU, NN_DEVICE_XNNPACK, NN_DEVICE_CPU };
    const char* names[3] = { "NNAPI", "XNNPACK", "CPU" };
    int nc = 3;
#else
    const NnDevice cand[2] = { NN_DEVICE_GPU, NN_DEVICE_CPU };
    const char* names[2] = { "GPU", "CPU" };
    int nc = 2;
#endif
    NnDevice best = NN_DEVICE_CPU;
    double best_t = 1e30;
    char rep[256] = "";
    for (int i = 0; i < nc; i++) {
        double t = time_device(p, cand[i]);
        size_t l = strlen(rep);
        if (t < 0) snprintf(rep + l, sizeof rep - l, "%s%s -", l ? ", " : "", names[i]);
        else snprintf(rep + l, sizeof rep - l, "%s%s %.1f ms", l ? ", " : "", names[i], 1000.0 * t);
        if (t >= 0 && t < best_t) best_t = t, best = cand[i];
    }
    snprintf(p, sizeof p, "%s/best_device.txt", dir);
    f = tl_fopen(p, "wb");
    if (f) {
        fprintf(f, "%d %s %s\n", (int)best, nn_runtime_version(), rep);
        fclose(f);
    }
    if (report) snprintf(report, cap, "%s", rep);
    return best;
}

MocapNn* mocap_nn_open(int set, unsigned parts, NnDevice dev, char* err, size_t cap) {
    char tmp[256], p[1200];
    if (!err) err = tmp, cap = sizeof tmp;
    MocapNn* m = calloc(1, sizeof *m);
    if (!m) return NULL;
    bool high = set == MOCAP_SET_HIGH;
#ifdef __ANDROID__
    high = false; // the phone runs the light set
    if (dev == NN_DEVICE_AUTO) dev = mocap_nn_best_device(false, NULL, 0); // measured once: NNAPI, XNNPACK or the CPU
#endif
    bool ok = true;
    if (parts & MOCAP_NN_BODY) {
        ok = (m->det = open_model(high ? "det-yolox-m" : "det-yolox-tiny", NULL, dev, err, cap)) != NULL &&
             model_file(high ? "body-rtmw-x" : "body-rtmw-m", NULL, p, sizeof p, err, cap) &&
             nb_open(&m->body, p, "batch", dev, high ? 2 : 8, err, cap);
        if (ok) {
            int64_t s[NN_MAX_DIMS];
            int nd = nn_input_shape(m->det, 0, s);
            m->det_w = nd == 4 && s[3] > 0 ? (int)s[3] : (high ? 640 : 416);
            m->det_h = nd == 4 && s[2] > 0 ? (int)s[2] : m->det_w;
            nd = nn_input_shape(m->body.s1, 0, s);
            m->body_w = nd == 4 && s[3] > 0 ? (int)s[3] : (high ? 288 : 192);
            m->body_h = nd == 4 && s[2] > 0 ? (int)s[2] : (high ? 384 : 256);
        }
    }
    if (ok && (parts & MOCAP_NN_BODY3D)) { // RTMW3D-L: the same crop as RTMW-x (288 x 384); best at batch 1-2 as RTMW-x
        ok = model_file("body3d-rtmw3d-l", NULL, p, sizeof p, err, cap) && nb_open(&m->body3d, p, "batch", dev, 2, err, cap);
        if (ok) {
            int64_t s[NN_MAX_DIMS];
            int nd = nn_input_shape(m->body3d.s1, 0, s);
            m->body3d_w = nd == 4 && s[3] > 0 ? (int)s[3] : 288;
            m->body3d_h = nd == 4 && s[2] > 0 ? (int)s[2] : 384;
        }
    }
    if (ok && (parts & MOCAP_NN_FACE))
        ok = (m->face_det = open_model("face-mediapipe", "mp_face_detector.onnx", NN_DEVICE_CPU, err, cap)) != NULL &&
             model_file("face-mediapipe", "mp_face_landmarks.onnx", p, sizeof p, err, cap) &&
             nb_open(&m->face_lm, p, "N", dev, 8, err, cap) &&
             (m->face_bs = open_model("face-mediapipe", "mp_face_blendshapes.onnx", NN_DEVICE_CPU, err, cap)) != NULL;
    if (!ok) {
        mocap_nn_close(m);
        return NULL;
    }
    NnSession* any = m->body.s1 ? m->body.s1 : (m->face_lm.s1 ? m->face_lm.s1 : m->body3d.s1);
    snprintf(m->device, sizeof m->device, "%s", nn_device_name(any));
    return m;
}

bool mocap_nn_has_body3d(const MocapNn* m) { return m && m->body3d.s1; }

const char* mocap_nn_device(const MocapNn* m) { return m ? m->device : ""; }
void mocap_nn_sizes(const MocapNn* m, int det[2], int body[2]) {
    det[0] = m ? m->det_w : 0, det[1] = m ? m->det_h : 0;
    body[0] = m ? m->body_w : 0, body[1] = m ? m->body_h : 0;
}
void mocap_nn_times(const MocapNn* m, double t[5]) {
    for (int i = 0; i < 5; i++) t[i] = m ? m->t[i] : 0.0;
}

// --- Sampling -------------------------------------------------------------------------------------------------------

typedef enum Border { B_CONST, B_REPLICATE } Border;

static inline const uint8_t* pix(const MocapImage* im, int x, int y) {
    return im->px + (size_t)y * im->stride + (size_t)x * im->channels;
}

// Bilinear at (x, y) (pixel centers at integers, OpenCV's convention), 3 channels as floats 0..255
static inline void sample(const MocapImage* im, float x, float y, Border b, float out[3]) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    float acc[3] = { 0, 0, 0 };
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            float w = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            if (w == 0.0f) continue;
            int xx = x0 + i, yy = y0 + j;
            if (xx < 0 || yy < 0 || xx >= im->w || yy >= im->h) {
                if (b == B_CONST) continue;
                xx = xx < 0 ? 0 : (xx >= im->w ? im->w - 1 : xx);
                yy = yy < 0 ? 0 : (yy >= im->h ? im->h - 1 : yy);
            }
            const uint8_t* p = pix(im, xx, yy);
            acc[0] += w * p[0], acc[1] += w * p[1], acc[2] += w * p[2];
        }
    out[0] = acc[0], out[1] = acc[1], out[2] = acc[2];
}

static inline float round8(float v) { // the 8-bit image OpenCV writes
    v = floorf(v + 0.5f);
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

// --- The person detector (YOLOX, MMDeploy's end2end with NMS) ------------------------------------------------------------

typedef struct DetPrep {
    const MocapImage* im;
    float* out; // 3 x S x S, BGR, 0..255
    int S, rw, rh;
    float inv_x, inv_y; // source pixels per tensor pixel (OpenCV: the source size over the rounded destination size)
} DetPrep;

static void det_row(void* arg, int y) {
    DetPrep* d = arg;
    size_t plane = (size_t)d->S * d->S;
    float* r = d->out + (size_t)y * d->S;
    for (int x = 0; x < d->S; x++) {
        float c[3] = { 114, 114, 114 };
        if (x < d->rw && y < d->rh) { // cv2.resize INTER_LINEAR: the source of a pixel center, clamped to the image
            float sx = ((float)x + 0.5f) * d->inv_x - 0.5f, sy = ((float)y + 0.5f) * d->inv_y - 0.5f;
            if (sx < 0) sx = 0;
            if (sy < 0) sy = 0;
            if (sx > d->im->w - 1) sx = (float)(d->im->w - 1);
            if (sy > d->im->h - 1) sy = (float)(d->im->h - 1);
            sample(d->im, sx, sy, B_REPLICATE, c);
            c[0] = round8(c[0]), c[1] = round8(c[1]), c[2] = round8(c[2]);
        }
        r[x] = c[2], r[plane + x] = c[1], r[2 * plane + x] = c[0]; // BGR
    }
}

static int cmp_box(const void* a, const void* b) {
    float sa = ((const MocapBox*)a)->score, sb = ((const MocapBox*)b)->score;
    return sa < sb ? 1 : (sa > sb ? -1 : 0);
}

int mocap_nn_detect(MocapNn* m, const MocapImage* img, MocapBox* out, int max, char* err, size_t cap) {
    if (!m || !m->det) {
        if (err) snprintf(err, cap, "%s", TR("O detector de pessoas não foi carregado."));
        return -1;
    }
    double t0 = tl_time_seconds();
    int S = m->det_w;
    float ratio = fminf((float)S / (float)img->w, (float)S / (float)img->h);
    DetPrep d = { img, buf_get(m, (size_t)3 * S * S), S, (int)((float)img->w * ratio), (int)((float)img->h * ratio), 0, 0 };
    if (!d.out) return -1;
    d.inv_x = (float)img->w / (float)(d.rw > 0 ? d.rw : 1);
    d.inv_y = (float)img->h / (float)(d.rh > 0 ? d.rh : 1);
    tl_parallel_for(S, det_row, &d);
    NnTensor in = { nn_input_name(m->det, 0), d.out, { 1, 3, S, S }, 4, NN_F32 };
    NnOutput o[2] = { { .name = nn_output_name(m->det, 0), .alloc = true }, { .name = nn_output_name(m->det, 1), .alloc = true } };
    bool ok = nn_run(m->det, &in, 1, o, 2, err, cap);
    int n = 0;
    if (ok) {
        int k = o[0].nd == 3 ? (int)o[0].shape[1] : 0;
        const float* dets = o[0].data;
        const int64_t* lab = o[1].data;
        for (int i = 0; i < k && n < max; i++) {
            const float* q = dets + (size_t)i * 5;
            if (q[4] <= 0.3f || (lab && lab[i] != 0)) continue; // people only
            MocapBox b = { q[0] / ratio, q[1] / ratio, q[2] / ratio, q[3] / ratio, q[4] };
            out[n++] = b;
        }
        qsort(out, (size_t)n, sizeof *out, cmp_box);
    }
    free(o[0].data), free(o[1].data);
    m->t[0] += tl_time_seconds() - t0;
    return ok ? n : -1;
}

// --- The whole body (RTMW: top-down, SimCC) ------------------------------------------------------------------------------

typedef struct BodyPrep {
    const MocapImage* imgs;
    const int* img_of;
    const MocapBox* boxes;
    float* out;
    int first, W, H;
    float (*aff)[4]; // per person: center x, y, scale w, h (the crop's)
} BodyPrep;

// MMPose's TopDownGetBboxCenterScale (x1.25) and TopDownAffine's aspect fix
static void body_cs(const MocapBox* b, int W, int H, float cs[4]) {
    float cx = (b->x0 + b->x1) * 0.5f, cy = (b->y0 + b->y1) * 0.5f;
    float w = (b->x1 - b->x0) * 1.25f, h = (b->y1 - b->y0) * 1.25f, ar = (float)W / (float)H;
    if (w > h * ar) h = w / ar;
    else w = h * ar;
    cs[0] = cx, cs[1] = cy, cs[2] = w, cs[3] = h;
}

static void body_row(void* arg, int r) {
    BodyPrep* p = arg;
    int i = r / p->H, y = r % p->H, gi = p->first + i;
    const MocapImage* im = &p->imgs[p->img_of ? p->img_of[gi] : 0];
    const float* cs = p->aff[gi];
    static const float mean[3] = { 123.675f, 116.28f, 103.53f }, sd[3] = { 58.395f, 57.12f, 57.375f };
    size_t plane = (size_t)p->W * p->H;
    float* o = p->out + (size_t)i * 3 * plane + (size_t)y * p->W;
    float s = cs[2] / (float)p->W; // source pixels per crop pixel (both axes)
    for (int x = 0; x < p->W; x++) { // cv2.warpAffine: the destination pixel (x, y) maps back, no half pixel
        float sx = cs[0] + ((float)x - 0.5f * (float)p->W) * s, sy = cs[1] + ((float)y - 0.5f * (float)p->H) * s;
        float c[3];
        sample(im, sx, sy, B_CONST, c);
        for (int k = 0; k < 3; k++) o[(size_t)k * plane + x] = (round8(c[k]) - mean[k]) / sd[k]; // RGB
    }
}

// The crops of n people through a SimCC whole-body network: RTMW (out2: x and y) or RTMW3D (out3: x, y and the depth;
// the rtmpose3d project's SimCC3DLabel: z = (bin / 2 / (D / 2) - 1) * 2.1744869 m with D = the input's width, the hips as
// the origin). The confidence is the smaller of the x and y peaks (MMPose).
static bool simcc_body_run(MocapNn* m, NnBatched* nb, int W, int H, const MocapImage* imgs, const int* img_of, const MocapBox* boxes,
                           int n, MocapBody2D* out2, MocapBody3D* out3, char* err, size_t cap) {
    if (n <= 0) return true;
    float(*aff)[4] = malloc(sizeof(float[4]) * (size_t)n);
    if (!aff) return false;
    for (int i = 0; i < n; i++) body_cs(&boxes[i], W, H, aff[i]);
    bool ok = true;
    int nout = out3 ? 3 : 2;
    for (int first = 0, b = 0; first < n && ok; first += b) {
        int size = nb_next(nb, n - first, MAX_BATCH); // the run's batch (padded with zeros past b)
        b = n - first < size ? n - first : size;
        double t0 = tl_time_seconds();
        BodyPrep p = { imgs, img_of, boxes, buf_get(m, (size_t)size * 3 * W * H), first, W, H, aff };
        NnSession* sess = nb_session(nb, size, err, cap);
        if (!p.out || !sess || nn_output_count(sess) < nout) {
            ok = false;
            break;
        }
        tl_parallel_for(b * H, body_row, &p);
        if (size > b) memset(p.out + (size_t)b * 3 * W * H, 0, sizeof(float) * (size_t)(size - b) * 3 * W * H);
        double t1 = tl_time_seconds();
        NnTensor in = { nn_input_name(sess, 0), p.out, { size, 3, H, W }, 4, NN_F32 };
        NnOutput o[3] = { { .name = nn_output_name(sess, 0), .alloc = true }, { .name = nn_output_name(sess, 1), .alloc = true },
                          { .name = nout > 2 ? nn_output_name(sess, 2) : NULL, .alloc = true } };
        ok = nn_run(sess, &in, 1, o, nout, err, cap) && o[0].nd == 3 && o[1].nd == 3 && o[0].shape[1] == MOCAP_BODY_POINTS &&
             (nout < 3 || o[2].nd == 3);
        double t2 = tl_time_seconds();
        if (ok) {
            int wx = (int)o[0].shape[2], wy = (int)o[1].shape[2], wz = nout > 2 ? (int)o[2].shape[2] : 0;
            const float *sx = o[0].data, *sy = o[1].data, *sz = nout > 2 ? o[2].data : NULL;
            for (int i = 0; i < b; i++) {
                const float* cs = aff[first + i];
                MocapBody2D* r = out2 ? &out2[first + i] : NULL;
                MocapBody3D* r3 = out3 ? &out3[first + i] : NULL;
                if (r) r->box = boxes[first + i];
                if (r3) r3->box = boxes[first + i];
                for (int k = 0; k < MOCAP_BODY_POINTS; k++) {
                    const float* px = sx + ((size_t)i * MOCAP_BODY_POINTS + k) * wx;
                    const float* py = sy + ((size_t)i * MOCAP_BODY_POINTS + k) * wy;
                    int bx = 0, by = 0;
                    for (int j = 1; j < wx; j++)
                        if (px[j] > px[bx]) bx = j;
                    for (int j = 1; j < wy; j++)
                        if (py[j] > py[by]) by = j;
                    float v = px[bx] < py[by] ? px[bx] : py[by]; // MMPose: the smaller peak
                    float lx = v > 0 ? (float)bx / 2.0f : -1.0f, ly = v > 0 ? (float)by / 2.0f : -1.0f; // split 2.0
                    float x = lx / (float)W * cs[2] + cs[0] - cs[2] * 0.5f, y = ly / (float)H * cs[3] + cs[1] - cs[3] * 0.5f;
                    if (r) r->kp[k][0] = x, r->kp[k][1] = y, r->conf[k] = v;
                    if (r3) {
                        r3->kp[k][0] = x, r3->kp[k][1] = y, r3->conf[k] = v;
                        const float* pz = sz + ((size_t)i * MOCAP_BODY_POINTS + k) * wz;
                        int bz = 0;
                        for (int j = 1; j < wz; j++)
                            if (pz[j] > pz[bz]) bz = j;
                        // the depth's bins span the input's width (288 -> 576 bins at split 2): bin / 2 over D / 2
                        r3->z[k] = (((float)bz / 2.0f) / ((float)wz / 4.0f) - 1.0f) * 2.1744869f;
                    }
                }
            }
        } else if (err && !err[0]) {
            snprintf(err, cap, "%s", TR("A rede do corpo deu uma saída inesperada."));
        }
        free(o[0].data), free(o[1].data), free(o[2].data);
        m->t[1] += t1 - t0, m->t[2] += t2 - t1;
    }
    free(aff);
    return ok;
}

bool mocap_nn_body(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapBox* boxes, int n, MocapBody2D* out,
                   char* err, size_t cap) {
    if (!m || !m->body.s1) {
        if (err) snprintf(err, cap, "%s", TR("A rede do corpo não foi carregada."));
        return false;
    }
    return simcc_body_run(m, &m->body, m->body_w, m->body_h, imgs, img_of, boxes, n, out, NULL, err, cap);
}

bool mocap_nn_body3d(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapBox* boxes, int n, MocapBody3D* out,
                     char* err, size_t cap) {
    if (!m || !m->body3d.s1) {
        if (err) snprintf(err, cap, "%s", TR("A rede do corpo em 3D (RTMW3D) não foi carregada."));
        return false;
    }
    return simcc_body_run(m, &m->body3d, m->body3d_w, m->body3d_h, imgs, img_of, boxes, n, NULL, out, err, cap);
}

// --- The face (MediaPipe Face Landmarker) ------------------------------------------------------------------------------

// BlazeFace short range: SSD anchors (MediaPipe's SsdAnchorsCalculator with the face detector's options)
static float g_anchors[896][2];
static bool g_have_anchors;

static void make_anchors(void) {
    if (g_have_anchors) return;
    int n = 0;
    const int strides[4] = { 8, 16, 16, 16 };
    int layer = 0;
    while (layer < 4) {
        int last = layer, per_cell = 0;
        while (last < 4 && strides[last] == strides[layer]) per_cell += 2, last++; // aspect 1 + the interpolated one
        int fm = (128 + strides[layer] - 1) / strides[layer];
        for (int y = 0; y < fm; y++)
            for (int x = 0; x < fm; x++)
                for (int a = 0; a < per_cell && n < 896; a++)
                    g_anchors[n][0] = ((float)x + 0.5f) / (float)fm, g_anchors[n][1] = ((float)y + 0.5f) / (float)fm, n++;
        layer = last;
    }
    g_have_anchors = true;
}

typedef struct FDet {
    float box[4]; // xmin, ymin, xmax, ymax (normalized to the letterboxed square)
    float kp[6][2];
    float score;
} FDet;

static float iou(const float* a, const float* b) {
    float ix = fminf(a[2], b[2]) - fmaxf(a[0], b[0]), iy = fminf(a[3], b[3]) - fmaxf(a[1], b[1]);
    if (ix <= 0 || iy <= 0) return 0;
    float in = ix * iy, ua = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - in;
    return ua > 0 ? in / ua : 0;
}

static int cmp_fdet(const void* a, const void* b) {
    float sa = ((const FDet*)a)->score, sb = ((const FDet*)b)->score;
    return sa < sb ? 1 : (sa > sb ? -1 : 0);
}

typedef struct CropJob {
    const MocapImage* imgs;
    const int* img_of;
    const float (*roi)[5]; // cx, cy, w, h (pixels), rotation
    float* out;            // NHWC
    int first, S;
    Border border;
    float lo, hi; // the value range (0..255 maps to lo..hi)
} CropJob;

// MediaPipe's ImageToTensor (OpenCV): the rotated rect's corners onto the tensor's corners (warpPerspective, bilinear)
static void crop_row(void* arg, int r) {
    CropJob* c = arg;
    int i = r / c->S, v = r % c->S, gi = c->first + i;
    const MocapImage* im = &c->imgs[c->img_of ? c->img_of[gi] : 0];
    const float* q = c->roi[gi];
    float cs = cosf(q[4]), sn = sinf(q[4]);
    float* o = c->out + ((size_t)i * c->S + v) * c->S * 3;
    float k = (c->hi - c->lo) / 255.0f;
    for (int u = 0; u < c->S; u++) {
        float lx = ((float)u / (float)c->S - 0.5f) * q[2], ly = ((float)v / (float)c->S - 0.5f) * q[3];
        float sx = q[0] + cs * lx - sn * ly, sy = q[1] + sn * lx + cs * ly;
        float px[3];
        sample(im, sx, sy, c->border, px);
        bool outside = c->border == B_CONST && (sx < -1 || sy < -1 || sx > im->w || sy > im->h);
        for (int ch = 0; ch < 3; ch++) o[u * 3 + ch] = (outside ? 0.0f : round8(px[ch])) * k + c->lo;
    }
}

int mocap_nn_face_detect(MocapNn* m, const MocapImage* img, MocapFaceRoi* out, int max, char* err, size_t cap) {
    if (!m || !m->face_det) {
        if (err) snprintf(err, cap, "%s", TR("As redes do rosto não foram carregadas."));
        return -1;
    }
    double t0 = tl_time_seconds();
    make_anchors();
    // the whole frame letterboxed into 128 x 128 (zero border), -1..1
    float S = (float)(img->w > img->h ? img->w : img->h);
    float roi[1][5] = { { img->w * 0.5f, img->h * 0.5f, S, S, 0.0f } };
    float pad_x = (S - (float)img->w) * 0.5f / S, pad_y = (S - (float)img->h) * 0.5f / S;
    CropJob c = { img, NULL, (const float(*)[5])roi, buf_get(m, 128 * 128 * 3), 0, 128, B_CONST, -1.0f, 1.0f };
    if (!c.out) return -1;
    tl_parallel_for(128, crop_row, &c);
    NnTensor in = { nn_input_name(m->face_det, 0), c.out, { 1, 128, 128, 3 }, 4, NN_F32 };
    NnOutput o[2] = { { .name = nn_output_name(m->face_det, 0), .alloc = true }, { .name = nn_output_name(m->face_det, 1), .alloc = true } };
    bool ok = nn_run(m->face_det, &in, 1, o, 2, err, cap) && o[0].count == 896 * 16 && o[1].count == 896;
    int n = 0;
    if (ok) {
        FDet* d = malloc(sizeof(FDet) * 896);
        int nd = 0;
        const float *reg = o[0].data, *cls = o[1].data;
        for (int i = 0; d && i < 896; i++) {
            float s = cls[i];
            s = s < -100 ? -100 : (s > 100 ? 100 : s);
            s = 1.0f / (1.0f + expf(-s));
            if (s < 0.5f) continue;
            const float* r = reg + (size_t)i * 16;
            float ax = g_anchors[i][0], ay = g_anchors[i][1];
            float xc = r[0] / 128.0f + ax, yc = r[1] / 128.0f + ay, w = r[2] / 128.0f, h = r[3] / 128.0f;
            FDet* e = &d[nd++];
            e->box[0] = xc - w * 0.5f, e->box[1] = yc - h * 0.5f, e->box[2] = xc + w * 0.5f, e->box[3] = yc + h * 0.5f;
            for (int k = 0; k < 6; k++) e->kp[k][0] = r[4 + 2 * k] / 128.0f + ax, e->kp[k][1] = r[5 + 2 * k] / 128.0f + ay;
            e->score = s;
        }
        if (d) qsort(d, (size_t)nd, sizeof *d, cmp_fdet);
        // MediaPipe's weighted non-max suppression (IoU > 0.3 merge, weighted by score)
        bool* used = d ? calloc((size_t)(nd ? nd : 1), 1) : NULL;
        for (int i = 0; used && i < nd && n < max; i++) {
            if (used[i]) continue;
            FDet acc = { 0 };
            float wsum = 0;
            for (int j = i; j < nd; j++) {
                if (used[j] || iou(d[i].box, d[j].box) <= 0.3f) continue;
                used[j] = true;
                float w = d[j].score;
                for (int k = 0; k < 4; k++) acc.box[k] += d[j].box[k] * w;
                for (int k = 0; k < 6; k++) acc.kp[k][0] += d[j].kp[k][0] * w, acc.kp[k][1] += d[j].kp[k][1] * w;
                wsum += w;
            }
            for (int k = 0; k < 4; k++) acc.box[k] /= wsum;
            for (int k = 0; k < 6; k++) acc.kp[k][0] /= wsum, acc.kp[k][1] /= wsum;
            // out of the letterbox, to the frame's normalized coordinates
#define UX(v) (((v) - pad_x) / (1.0f - 2.0f * pad_x))
#define UY(v) (((v) - pad_y) / (1.0f - 2.0f * pad_y))
            float x0 = UX(acc.box[0]), y0 = UY(acc.box[1]), x1 = UX(acc.box[2]), y1 = UY(acc.box[3]);
            float ex0 = UX(acc.kp[0][0]), ey0 = UY(acc.kp[0][1]), ex1 = UX(acc.kp[1][0]), ey1 = UY(acc.kp[1][1]);
#undef UX
#undef UY
            // DetectionsToRects (rotation from the eyes, keypoints 0 and 1, in pixels) and x1.5
            float rot = 0.0f - atan2f(-(ey1 - ey0) * (float)img->h, (ex1 - ex0) * (float)img->w);
            rot = rot - 2.0f * 3.14159265f * floorf((rot + 3.14159265f) / (2.0f * 3.14159265f));
            MocapFaceRoi* f = &out[n++];
            f->cx = (x0 + x1) * 0.5f * (float)img->w, f->cy = (y0 + y1) * 0.5f * (float)img->h;
            f->w = (x1 - x0) * 1.5f * (float)img->w, f->h = (y1 - y0) * 1.5f * (float)img->h;
            f->rot = rot, f->score = d[i].score;
        }
        free(used);
        free(d);
    }
    free(o[0].data), free(o[1].data);
    m->t[3] += tl_time_seconds() - t0;
    return ok ? n : -1;
}

bool mocap_nn_face(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapFaceRoi* rois, int n, MocapFace2D* out,
                   char* err, size_t cap) {
    if (!m || !m->face_lm.s1 || !m->face_bs) {
        if (err) snprintf(err, cap, "%s", TR("As redes do rosto não foram carregadas."));
        return false;
    }
    if (n <= 0) return true;
    float(*roi)[5] = malloc(sizeof(float[5]) * (size_t)n);
    float* pts = malloc(sizeof(float) * 146 * 2 * MAX_BATCH);
    if (!roi || !pts) {
        free(roi), free(pts);
        return false;
    }
    for (int i = 0; i < n; i++)
        roi[i][0] = rois[i].cx, roi[i][1] = rois[i].cy, roi[i][2] = rois[i].w, roi[i][3] = rois[i].h, roi[i][4] = rois[i].rot;
    bool ok = true;
    for (int first = 0, b = 0; first < n && ok; first += b) {
        int size = nb_next(&m->face_lm, n - first, MAX_BATCH); // the run's batch (padded with zeros past b)
        b = n - first < size ? n - first : size;
        double t0 = tl_time_seconds();
        CropJob c = { imgs, img_of, (const float(*)[5])roi, buf_get(m, (size_t)size * 256 * 256 * 3), first, 256, B_REPLICATE, 0.0f, 1.0f };
        NnSession* sess = nb_session(&m->face_lm, size, err, cap);
        if (!c.out || !sess) {
            ok = false;
            break;
        }
        tl_parallel_for(b * 256, crop_row, &c);
        if (size > b) memset(c.out + (size_t)b * 256 * 256 * 3, 0, sizeof(float) * (size_t)(size - b) * 256 * 256 * 3);
        double t1 = tl_time_seconds();
        NnTensor in = { nn_input_name(sess, 0), c.out, { size, 256, 256, 3 }, 4, NN_F32 };
        // outputs: the 478 x 3 points and the face's presence (a logit: MediaPipe's TensorsToFloats takes its sigmoid)
        NnOutput o[2] = { { .name = nn_output_name(sess, 0), .alloc = true }, { .name = nn_output_name(sess, 1), .alloc = true } };
        ok = nn_run(sess, &in, 1, o, 2, err, cap) && o[0].count == (size_t)size * 1434 && o[1].count == (size_t)size;
        if (ok) {
            const float *lm = o[0].data, *pr = o[1].data;
            for (int i = 0; i < b; i++) {
                MocapFace2D* f = &out[first + i];
                const MocapImage* im = &imgs[img_of ? img_of[first + i] : 0];
                const float* q = roi[first + i];
                f->roi = rois[first + i];
                f->presence = 1.0f / (1.0f + expf(-pr[i]));
                // MediaPipe's LandmarkProjection, in the frame's normalized coordinates, then pixels
                float W = (float)im->w, H = (float)im->h, rw = q[2] / W, rh = q[3] / H, cs = cosf(q[4]), sn = sinf(q[4]);
                for (int k = 0; k < MOCAP_FACE_POINTS; k++) {
                    const float* l = lm + ((size_t)i * MOCAP_FACE_POINTS + k) * 3;
                    float x = l[0] / 256.0f - 0.5f, y = l[1] / 256.0f - 0.5f;
                    float nx = (cs * x - sn * y) * rw + q[0] / W, ny = (sn * x + cs * y) * rh + q[1] / H;
                    f->lm[k][0] = nx * W, f->lm[k][1] = ny * H, f->lm[k][2] = l[2] / 256.0f * rw * W;
                }
                for (int k = 0; k < 146; k++) pts[(size_t)i * 292 + k * 2] = f->lm[k_bs_idx[k]][0], pts[(size_t)i * 292 + k * 2 + 1] = f->lm[k_bs_idx[k]][1];
            }
        }
        free(o[0].data), free(o[1].data);
        if (ok) { // the 52 shapes from the 146 points (pixels)
            NnTensor bi = { nn_input_name(m->face_bs, 0), pts, { b, 146, 2 }, 3, NN_F32 };
            NnOutput bo = { .name = nn_output_name(m->face_bs, 0), .alloc = true };
            ok = nn_run(m->face_bs, &bi, 1, &bo, 1, err, cap) && bo.count == (size_t)b * MOCAP_FACE_SHAPES;
            for (int i = 0; ok && i < b; i++)
                memcpy(out[first + i].shapes, (const float*)bo.data + (size_t)i * MOCAP_FACE_SHAPES, sizeof(float) * MOCAP_FACE_SHAPES);
            free(bo.data);
        }
        m->t[3] += t1 - t0, m->t[4] += tl_time_seconds() - t1;
    }
    free(roi), free(pts);
    return ok;
}

void mocap_face_roi_from_landmarks(const MocapFace2D* f, int img_w, int img_h, MocapFaceRoi* out) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int k = 0; k < MOCAP_FACE_POINTS; k++) {
        x0 = fminf(x0, f->lm[k][0]), x1 = fmaxf(x1, f->lm[k][0]);
        y0 = fminf(y0, f->lm[k][1]), y1 = fmaxf(y1, f->lm[k][1]);
    }
    float rot = 0.0f - atan2f(-(f->lm[263][1] - f->lm[33][1]), f->lm[263][0] - f->lm[33][0]);
    rot = rot - 2.0f * 3.14159265f * floorf((rot + 3.14159265f) / (2.0f * 3.14159265f));
    float side = fmaxf(x1 - x0, y1 - y0) * 1.5f; // square_long, x1.5
    (void)img_w, (void)img_h;
    out->cx = (x0 + x1) * 0.5f, out->cy = (y0 + y1) * 0.5f, out->w = out->h = side, out->rot = rot, out->score = f->presence;
}

bool mocap_face_roi_from_body(const MocapBody2D* b, MocapFaceRoi* out) {
    // COCO-WholeBody face points 23..90 (the 68 of iBUG); the eyes' corners 36..47 -> 59..70
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, conf = 0;
    int n = 0;
    for (int k = 23; k <= 90; k++) {
        if (b->conf[k] < 0.3f) continue;
        x0 = fminf(x0, b->kp[k][0]), x1 = fmaxf(x1, b->kp[k][0]);
        y0 = fminf(y0, b->kp[k][1]), y1 = fmaxf(y1, b->kp[k][1]);
        conf += b->conf[k], n++;
    }
    if (n < 20) return false;
    float lx = 0, ly = 0, rx = 0, ry = 0;
    for (int k = 59; k <= 64; k++) rx += b->kp[k][0] / 6.0f, ry += b->kp[k][1] / 6.0f; // the subject's right eye
    for (int k = 65; k <= 70; k++) lx += b->kp[k][0] / 6.0f, ly += b->kp[k][1] / 6.0f;
    float rot = 0.0f - atan2f(-(ly - ry), lx - rx);
    float side = fmaxf(x1 - x0, y1 - y0) * 1.5f;
    out->cx = (x0 + x1) * 0.5f, out->cy = (y0 + y1) * 0.5f, out->w = out->h = side, out->rot = rot, out->score = conf / (float)n;
    return true;
}

bool mocap_box_from_body(const MocapBody2D* b, int img_w, int img_h, MocapBox* out) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, conf = 0;
    int n = 0;
    for (int k = 0; k < MOCAP_BODY_POINTS; k++) {
        if (b->conf[k] < 0.3f) continue;
        x0 = fminf(x0, b->kp[k][0]), x1 = fmaxf(x1, b->kp[k][0]);
        y0 = fminf(y0, b->kp[k][1]), y1 = fmaxf(y1, b->kp[k][1]);
        conf += b->conf[k], n++;
    }
    if (n < 8) return false;
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f, hw = (x1 - x0) * 0.625f, hh = (y1 - y0) * 0.625f;
    out->x0 = fmaxf(cx - hw, 0.0f), out->y0 = fmaxf(cy - hh, 0.0f);
    out->x1 = fminf(cx + hw, (float)img_w), out->y1 = fminf(cy + hh, (float)img_h);
    out->score = conf / (float)n;
    return out->x1 > out->x0 + 4 && out->y1 > out->y0 + 4;
}
