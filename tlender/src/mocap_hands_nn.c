// The hands' network of the video mocap (MC8). See mocap_hands_nn.h.
#include "mocap_hands_nn.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_models.h"
#include "platform.h"

#define PI_F 3.14159265358979f
#define LM_SIZE 224   // the landmarks network's input
#define DET_SIZE 192  // the palm detector's
#define DET_ANCHORS 2016
#define BIG_BATCH 8

struct MocapHandNn {
    NnSession* det;          // the palm detector (fixed shape)
    NnSession *lm1, *lmb;    // the landmarks: batch 1 and BIG_BATCH on the GPU (fixed shapes), or one free batch on the CPU
    bool dynamic;
    char lm_path[1200];
    NnDevice dev;
    float* buf;
    size_t buf_n;
    double t[3];
    char device[48];
};

static float* buf_get(MocapHandNn* m, size_t n) {
    if (m->buf_n < n) {
        float* b = realloc(m->buf, n * sizeof(float));
        if (!b) return NULL;
        m->buf = b, m->buf_n = n;
    }
    return m->buf;
}

void mocap_hand_nn_close(MocapHandNn* m) {
    if (!m) return;
    nn_close(m->det), nn_close(m->lm1), nn_close(m->lmb);
    free(m->buf);
    free(m);
}

static bool model_file(const char* file, char* p, size_t pcap, char* err, size_t cap) {
    const MocapModelInfo* mi = mocap_model_find("hand-mediapipe");
    if (!mi || !mocap_model_installed(mi)) {
        snprintf(err, cap, TR("O modelo %s não está instalado (baixe em Preferências > IA > Modelos do mocap por vídeo)."),
                 mi ? mi->name : "hand-mediapipe");
        return false;
    }
    mocap_model_path(mi, file, p, pcap);
    return true;
}

MocapHandNn* mocap_hand_nn_open(bool detector, NnDevice dev, char* err, size_t cap) {
    char tmp[256], p[1200];
    if (!err) err = tmp, cap = sizeof tmp;
    MocapHandNn* m = calloc(1, sizeof *m);
    if (!m) return NULL;
#ifdef __ANDROID__
    if (dev == NN_DEVICE_AUTO) dev = mocap_nn_best_device(false, NULL, 0);
#endif
    bool ok = model_file("mp_hand_landmarks.onnx", m->lm_path, sizeof m->lm_path, err, cap);
    if (ok) ok = (m->lm1 = nn_open_fixed(m->lm_path, dev, 0, "N", 1, err, cap)) != NULL;
    if (ok) {
        m->dev = nn_device(m->lm1);
        if (m->dev != NN_DEVICE_GPU) { // the CPU: one session for any batch
            nn_close(m->lm1);
            ok = (m->lm1 = nn_open_file(m->lm_path, m->dev, 0, err, cap)) != NULL;
            m->dynamic = true;
        }
    }
    if (ok && detector) // small: as fast on the CPU, and no copy to the GPU
        ok = model_file("mp_hand_detector.onnx", p, sizeof p, err, cap) &&
             (m->det = nn_open_fixed(p, NN_DEVICE_CPU, 0, "N", 1, err, cap)) != NULL;
    if (!ok) {
        mocap_hand_nn_close(m);
        return NULL;
    }
    snprintf(m->device, sizeof m->device, "%s", nn_device_name(m->lm1));
    return m;
}

const char* mocap_hand_nn_device(const MocapHandNn* m) { return m ? m->device : ""; }
void mocap_hand_nn_times(const MocapHandNn* m, double t[3]) {
    for (int i = 0; i < 3; i++) t[i] = m ? m->t[i] : 0.0;
}

// --- The crops -------------------------------------------------------------------------------------------------------

static inline float round8(float v) { // the 8-bit image MediaPipe's OpenCV warp writes
    v = floorf(v + 0.5f);
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

typedef struct Crop {
    const MocapImage* imgs;
    const int* img_of;
    const float (*roi)[5]; // cx, cy, w, h (pixels), rotation
    float* out;            // NHWC, 0..1
    int first, S;
    bool replicate;        // the border: the nearest pixel (else zero)
} Crop;

// MediaPipe's ImageToTensor: the rotated rect's corners onto the tensor's (bilinear, zero outside)
static void crop_row(void* arg, int r) {
    Crop* c = arg;
    int i = r / c->S, v = r % c->S, gi = c->first + i;
    const MocapImage* im = &c->imgs[c->img_of ? c->img_of[gi] : 0];
    const float* q = c->roi[gi];
    float cs = cosf(q[4]), sn = sinf(q[4]);
    float* o = c->out + ((size_t)i * c->S + v) * c->S * 3;
    for (int u = 0; u < c->S; u++) {
        float lx = ((float)u / (float)c->S - 0.5f) * q[2], ly = ((float)v / (float)c->S - 0.5f) * q[3];
        float sx = q[0] + cs * lx - sn * ly, sy = q[1] + sn * lx + cs * ly;
        int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
        float fx = sx - (float)x0, fy = sy - (float)y0, acc[3] = { 0, 0, 0 };
        for (int j = 0; j < 2; j++)
            for (int k = 0; k < 2; k++) {
                float w = (k ? fx : 1 - fx) * (j ? fy : 1 - fy);
                int xx = x0 + k, yy = y0 + j;
                if (w == 0.0f) continue;
                if (xx < 0 || yy < 0 || xx >= im->w || yy >= im->h) {
                    if (!c->replicate) continue;
                    xx = xx < 0 ? 0 : (xx >= im->w ? im->w - 1 : xx);
                    yy = yy < 0 ? 0 : (yy >= im->h ? im->h - 1 : yy);
                }
                const uint8_t* p = im->px + (size_t)yy * im->stride + (size_t)xx * im->channels;
                acc[0] += w * p[0], acc[1] += w * p[1], acc[2] += w * p[2];
            }
        for (int ch = 0; ch < 3; ch++) o[u * 3 + ch] = round8(acc[ch]) / 255.0f;
    }
}

// --- The palm detector -------------------------------------------------------------------------------------------------

static float g_anchors[DET_ANCHORS][2];
static bool g_have_anchors;

// MediaPipe's SSD anchors for the palm (192 x 192; strides 8, 16, 16, 16; two anchors per cell and layer, fixed size)
static void make_anchors(void) {
    if (g_have_anchors) return;
    int n = 0;
    static const int strides[2] = { 8, 16 }, per_cell[2] = { 2, 6 };
    for (int l = 0; l < 2; l++) {
        int g = DET_SIZE / strides[l];
        for (int y = 0; y < g; y++)
            for (int x = 0; x < g; x++)
                for (int a = 0; a < per_cell[l]; a++, n++)
                    g_anchors[n][0] = ((float)x + 0.5f) / (float)g, g_anchors[n][1] = ((float)y + 0.5f) / (float)g;
    }
    g_have_anchors = true;
}

typedef struct PDet {
    float box[4]; // x0 y0 x1 y1 (normalized, in the letterbox)
    float kp[7][2];
    float score;
} PDet;

static float iou(const float* a, const float* b) {
    float ix = fminf(a[2], b[2]) - fmaxf(a[0], b[0]), iy = fminf(a[3], b[3]) - fmaxf(a[1], b[1]);
    if (ix <= 0 || iy <= 0) return 0;
    float in = ix * iy, u = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - in;
    return u > 0 ? in / u : 0;
}

static int cmp_pdet(const void* a, const void* b) {
    float sa = ((const PDet*)a)->score, sb = ((const PDet*)b)->score;
    return sa < sb ? 1 : (sa > sb ? -1 : 0);
}

static float norm_rad(float a) { return a - 2.0f * PI_F * floorf((a + PI_F) / (2.0f * PI_F)); }

// MediaPipe's RectTransformation (pixels): shift in the rotated frame, square to the long side, scale
static void rect_transform(float* cx, float* cy, float* w, float* h, float rot, float scale, float shift_y) {
    float sn = sinf(rot), cs = cosf(rot);
    *cx += -(*h) * shift_y * sn;
    *cy += (*h) * shift_y * cs;
    float side = fmaxf(*w, *h);
    *w = *h = side * scale;
}

int mocap_hand_detect(MocapHandNn* m, const MocapImage* img, MocapHandRoi* out, int max, char* err, size_t cap) {
    if (!m || !m->det) {
        if (err) snprintf(err, cap, "%s", TR("O detector de mãos não foi carregado."));
        return -1;
    }
    double t0 = tl_time_seconds();
    make_anchors();
    // the whole frame letterboxed into 192 x 192 (zero border), 0..1
    float S = (float)(img->w > img->h ? img->w : img->h);
    float roi[1][5] = { { img->w * 0.5f, img->h * 0.5f, S, S, 0.0f } };
    float pad_x = (S - (float)img->w) * 0.5f / S, pad_y = (S - (float)img->h) * 0.5f / S;
    Crop c = { img, NULL, (const float(*)[5])roi, buf_get(m, DET_SIZE * DET_SIZE * 3), 0, DET_SIZE, false };
    if (!c.out) return -1;
    tl_parallel_for(DET_SIZE, crop_row, &c);
    NnTensor in = { nn_input_name(m->det, 0), c.out, { 1, DET_SIZE, DET_SIZE, 3 }, 4, NN_F32 };
    NnOutput o[2] = { { .name = nn_output_name(m->det, 0), .alloc = true }, { .name = nn_output_name(m->det, 1), .alloc = true } };
    bool ok = nn_run(m->det, &in, 1, o, 2, err, cap) && o[0].count == DET_ANCHORS * 18 && o[1].count == DET_ANCHORS;
    int n = 0;
    if (ok) {
        PDet* d = malloc(sizeof(PDet) * DET_ANCHORS);
        int nd = 0;
        const float *reg = o[0].data, *cls = o[1].data;
        for (int i = 0; d && i < DET_ANCHORS; i++) {
            float s = cls[i];
            s = s < -100 ? -100 : (s > 100 ? 100 : s);
            s = 1.0f / (1.0f + expf(-s));
            if (s < 0.5f) continue;
            const float* r = reg + (size_t)i * 18;
            float ax = g_anchors[i][0], ay = g_anchors[i][1];
            float xc = r[0] / DET_SIZE + ax, yc = r[1] / DET_SIZE + ay, w = r[2] / DET_SIZE, h = r[3] / DET_SIZE;
            PDet* e = &d[nd++];
            e->box[0] = xc - w * 0.5f, e->box[1] = yc - h * 0.5f, e->box[2] = xc + w * 0.5f, e->box[3] = yc + h * 0.5f;
            for (int k = 0; k < 7; k++) e->kp[k][0] = r[4 + 2 * k] / DET_SIZE + ax, e->kp[k][1] = r[5 + 2 * k] / DET_SIZE + ay;
            e->score = s;
        }
        if (d) qsort(d, (size_t)nd, sizeof *d, cmp_pdet);
        // weighted non-max suppression (IoU > 0.3 merged, weighted by score)
        bool* used = d ? calloc((size_t)(nd ? nd : 1), 1) : NULL;
        for (int i = 0; used && i < nd && n < max; i++) {
            if (used[i]) continue;
            PDet acc = { 0 };
            float wsum = 0;
            for (int j = i; j < nd; j++) {
                if (used[j] || iou(d[i].box, d[j].box) <= 0.3f) continue;
                used[j] = true;
                float w = d[j].score;
                for (int k = 0; k < 4; k++) acc.box[k] += d[j].box[k] * w;
                for (int k = 0; k < 7; k++) acc.kp[k][0] += d[j].kp[k][0] * w, acc.kp[k][1] += d[j].kp[k][1] * w;
                wsum += w;
            }
            for (int k = 0; k < 4; k++) acc.box[k] /= wsum;
            for (int k = 0; k < 7; k++) acc.kp[k][0] /= wsum, acc.kp[k][1] /= wsum;
            // out of the letterbox, to pixels
#define UX(v) (((v) - pad_x) / (1.0f - 2.0f * pad_x) * (float)img->w)
#define UY(v) (((v) - pad_y) / (1.0f - 2.0f * pad_y) * (float)img->h)
            float x0 = UX(acc.box[0]), y0 = UY(acc.box[1]), x1 = UX(acc.box[2]), y1 = UY(acc.box[3]);
            float wx = UX(acc.kp[0][0]), wy = UY(acc.kp[0][1]), mx = UX(acc.kp[2][0]), my = UY(acc.kp[2][1]);
#undef UX
#undef UY
            // the rotation from the wrist (keypoint 0) to the middle finger's base (2), upright at 90 degrees
            float rot = norm_rad(PI_F * 0.5f - atan2f(-(my - wy), mx - wx));
            MocapHandRoi* r = &out[n++];
            r->cx = (x0 + x1) * 0.5f, r->cy = (y0 + y1) * 0.5f, r->w = x1 - x0, r->h = y1 - y0, r->rot = rot;
            rect_transform(&r->cx, &r->cy, &r->w, &r->h, rot, 2.6f, -0.5f);
            r->score = d[i].score, r->hand = -1;
        }
        free(used);
        free(d);
    }
    free(o[0].data), free(o[1].data);
    m->t[0] += tl_time_seconds() - t0;
    return ok ? n : -1;
}

// --- The landmarks -------------------------------------------------------------------------------------------------------

bool mocap_hand_landmarks(MocapHandNn* m, const MocapImage* imgs, const int* img_of, const MocapHandRoi* rois, int n,
                          MocapHand2D* out, char* err, size_t cap) {
    if (!m || !m->lm1) {
        if (err) snprintf(err, cap, "%s", TR("As redes das mãos não foram carregadas."));
        return false;
    }
    if (n <= 0) return true;
    float(*roi)[5] = malloc(sizeof(float[5]) * (size_t)n);
    if (!roi) return false;
    for (int i = 0; i < n; i++)
        roi[i][0] = rois[i].cx, roi[i][1] = rois[i].cy, roi[i][2] = rois[i].w, roi[i][3] = rois[i].h, roi[i][4] = rois[i].rot;
    bool ok = true;
    for (int first = 0, b = 0; first < n && ok; first += b) {
        int left = n - first;
        int size = m->dynamic ? (left < 32 ? left : 32) : (left > 1 && left * 2 >= BIG_BATCH ? BIG_BATCH : 1);
        b = left < size ? left : size;
        NnSession* sess = size == 1 || m->dynamic ? m->lm1 : m->lmb;
        if (!sess) sess = m->lmb = nn_open_fixed(m->lm_path, m->dev, 0, "N", BIG_BATCH, err, cap);
        double t0 = tl_time_seconds();
        Crop c = { imgs, img_of, (const float(*)[5])roi, buf_get(m, (size_t)size * LM_SIZE * LM_SIZE * 3), first, LM_SIZE,
                   false };
        if (!c.out || !sess) {
            ok = false;
            break;
        }
        tl_parallel_for(b * LM_SIZE, crop_row, &c);
        if (size > b) memset(c.out + (size_t)b * LM_SIZE * LM_SIZE * 3, 0, sizeof(float) * (size_t)(size - b) * LM_SIZE * LM_SIZE * 3);
        double t1 = tl_time_seconds();
        NnTensor in = { nn_input_name(sess, 0), c.out, { size, LM_SIZE, LM_SIZE, 3 }, 4, NN_F32 };
        // outputs: the 21 x 3 points (crop pixels), the presence and the handedness (sigmoids in the model), the 21 x 3
        // world points (meters)
        NnOutput o[4];
        for (int k = 0; k < 4; k++) o[k] = (NnOutput){ .name = nn_output_name(sess, k), .alloc = true };
        ok = nn_run(sess, &in, 1, o, 4, err, cap) && o[0].count == (size_t)size * 63 && o[1].count == (size_t)size &&
             o[2].count == (size_t)size && o[3].count == (size_t)size * 63;
        for (int i = 0; ok && i < b; i++) {
            MocapHand2D* h = &out[first + i];
            const MocapImage* im = &imgs[img_of ? img_of[first + i] : 0];
            const float* q = roi[first + i];
            const float *lm = (const float*)o[0].data + (size_t)i * 63, *wl = (const float*)o[3].data + (size_t)i * 63;
            h->roi = rois[first + i];
            h->presence = ((const float*)o[1].data)[i];
            h->right = ((const float*)o[2].data)[i];
            // MediaPipe's LandmarkProjection (in the frame's normalized coordinates), then pixels
            float W = (float)im->w, H = (float)im->h, rw = q[2] / W, rh = q[3] / H, cs = cosf(q[4]), sn = sinf(q[4]);
            for (int k = 0; k < MH_POINTS; k++) {
                float x = lm[k * 3] / LM_SIZE - 0.5f, y = lm[k * 3 + 1] / LM_SIZE - 0.5f;
                float nx = (cs * x - sn * y) * rw + q[0] / W, ny = (sn * x + cs * y) * rh + q[1] / H;
                h->lm[k][0] = nx * W, h->lm[k][1] = ny * H, h->lm[k][2] = lm[k * 3 + 2] / LM_SIZE * q[2];
                // the world points turned with the region (WorldLandmarkProjection)
                h->world[k][0] = cs * wl[k * 3] - sn * wl[k * 3 + 1];
                h->world[k][1] = sn * wl[k * 3] + cs * wl[k * 3 + 1];
                h->world[k][2] = wl[k * 3 + 2];
            }
        }
        for (int k = 0; k < 4; k++) free(o[k].data);
        m->t[1] += t1 - t0, m->t[2] += tl_time_seconds() - t1;
    }
    free(roi);
    return ok;
}

// --- Regions -------------------------------------------------------------------------------------------------------

// MediaPipe's HandLandmarksToRect on 21 points (pixels; use[k] false: left out), then x2 shifted 0.1 toward the
// fingers. False when the wrist or the knuckles are missing.
static bool roi_from_points(const float (*p)[2], const bool* use, float scale, MocapHandRoi* out) {
    static const int sub[12] = { 0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18 };
    if (!use[0] || !use[9] || !(use[5] || use[13])) return false;
    float x1, y1;
    if (use[5] && use[13]) x1 = (p[5][0] + p[13][0]) * 0.5f, y1 = (p[5][1] + p[13][1]) * 0.5f;
    else x1 = use[5] ? p[5][0] : p[13][0], y1 = use[5] ? p[5][1] : p[13][1];
    x1 = (x1 + p[9][0]) * 0.5f, y1 = (y1 + p[9][1]) * 0.5f;
    float rot = norm_rad(PI_F * 0.5f - atan2f(-(y1 - p[0][1]), x1 - p[0][0]));
    float x0 = 1e30f, xa = -1e30f, y0 = 1e30f, ya = -1e30f;
    for (int i = 0; i < 12; i++) {
        if (!use[sub[i]]) continue;
        x0 = fminf(x0, p[sub[i]][0]), xa = fmaxf(xa, p[sub[i]][0]);
        y0 = fminf(y0, p[sub[i]][1]), ya = fmaxf(ya, p[sub[i]][1]);
    }
    float acx = (x0 + xa) * 0.5f, acy = (y0 + ya) * 0.5f, rc = cosf(-rot), rs = sinf(-rot);
    float px0 = 1e30f, pxa = -1e30f, py0 = 1e30f, pya = -1e30f;
    for (int i = 0; i < 12; i++) {
        if (!use[sub[i]]) continue;
        float ox = p[sub[i]][0] - acx, oy = p[sub[i]][1] - acy;
        float qx = ox * rc - oy * rs, qy = ox * rs + oy * rc;
        px0 = fminf(px0, qx), pxa = fmaxf(pxa, qx), py0 = fminf(py0, qy), pya = fmaxf(pya, qy);
    }
    float pcx = (px0 + pxa) * 0.5f, pcy = (py0 + pya) * 0.5f, c = cosf(rot), s = sinf(rot);
    out->cx = pcx * c - pcy * s + acx, out->cy = pcx * s + pcy * c + acy;
    out->w = pxa - px0, out->h = pya - py0, out->rot = rot;
    rect_transform(&out->cx, &out->cy, &out->w, &out->h, rot, scale, -0.1f);
    return out->w > 2.0f;
}

void mocap_hand_roi_from_landmarks(const MocapHand2D* h, MocapHandRoi* out) {
    float p[MH_POINTS][2];
    bool use[MH_POINTS];
    for (int k = 0; k < MH_POINTS; k++) p[k][0] = h->lm[k][0], p[k][1] = h->lm[k][1], use[k] = true;
    int hand = h->roi.hand;
    roi_from_points((const float(*)[2])p, use, 2.0f, out);
    out->score = h->presence, out->hand = hand;
}

bool mocap_hand_roi_from_body(const MocapBody2D* b, int hand, MocapHandRoi* out) {
    int first = hand == MH_LEFT ? 91 : 112;
    float p[MH_POINTS][2], conf = 0;
    bool use[MH_POINTS];
    int n = 0;
    for (int k = 0; k < MH_POINTS; k++) {
        p[k][0] = b->kp[first + k][0], p[k][1] = b->kp[first + k][1];
        use[k] = b->conf[first + k] >= 0.3f;
        if (use[k]) conf += b->conf[first + k], n++;
    }
    // the body's hand points are coarse: a wider crop than the tracking's x2
    if (n >= 8 && roi_from_points((const float(*)[2])p, use, 2.3f, out)) {
        out->score = conf / (float)n, out->hand = hand;
        return true;
    }
    // the forearm: the hand beyond the wrist, as long as about the forearm, turned along it
    int wr = hand == MH_LEFT ? 9 : 10, el = hand == MH_LEFT ? 7 : 8;
    if (b->conf[wr] < 0.3f || b->conf[el] < 0.3f) return false;
    float dx = b->kp[wr][0] - b->kp[el][0], dy = b->kp[wr][1] - b->kp[el][1], L = hypotf(dx, dy);
    if (L < 4.0f) return false;
    out->cx = b->kp[wr][0] + dx * 0.4f, out->cy = b->kp[wr][1] + dy * 0.4f;
    out->w = out->h = L * 1.6f;
    out->rot = norm_rad(PI_F * 0.5f - atan2f(-dy, dx));
    out->score = fminf(b->conf[wr], b->conf[el]) * 0.5f, out->hand = hand;
    return true;
}

void mocap_hand_view(const MocapHand2D* h, const MocapBody2D* b, int hand, const MhCam* cam, MhView* out) {
    memset(out, 0, sizeof *out);
    out->cam = cam;
    if (h && h->presence >= 0.5f) {
        for (int k = 0; k < MH_POINTS; k++) out->pt[k][0] = h->lm[k][0], out->pt[k][1] = h->lm[k][1], out->conf[k] = h->presence;
        return;
    }
    if (b) {
        int first = hand == MH_LEFT ? 91 : 112;
        for (int k = 0; k < MH_POINTS; k++) {
            out->pt[k][0] = b->kp[first + k][0], out->pt[k][1] = b->kp[first + k][1];
            out->conf[k] = b->conf[first + k] / 3.0f;
        }
    }
}
